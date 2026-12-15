#include "iop_memcard.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <system_error>

namespace ps2x::iop::detail
{
    namespace
    {
        constexpr uint8_t kDeviceMemoryCard = 0x81u;
        constexpr uint8_t kAck = 0x2Bu;

        constexpr uint8_t kProbe = 0x11u;
        constexpr uint8_t kWriteDeleteEnd = 0x12u;
        constexpr uint8_t kSetEraseSector = 0x21u;
        constexpr uint8_t kSetWriteSector = 0x22u;
        constexpr uint8_t kSetReadSector = 0x23u;
        constexpr uint8_t kGetSpecs = 0x26u;
        constexpr uint8_t kSetTerminator = 0x27u;
        constexpr uint8_t kGetTerminator = 0x28u;
        constexpr uint8_t kWriteData = 0x42u;
        constexpr uint8_t kReadData = 0x43u;
        constexpr uint8_t kReadWriteEnd = 0x81u;
        constexpr uint8_t kEraseBlock = 0x82u;
        constexpr uint8_t kBoot = 0xBFu;
        constexpr uint8_t kAuthXor = 0xF0u;
        constexpr uint8_t kAuthReset = 0xF3u;
        constexpr uint8_t kAuthF7 = 0xF7u;
    }

    VirtualMemoryCard::~VirtualMemoryCard()
    {
        stopWriter();
    }

    void VirtualMemoryCard::attach(std::filesystem::path path, bool createIfMissing)
    {
        stopWriter();
        if (m_file.is_open())
            m_file.close();
        m_image.clear();
        m_dirty.clear();
        m_path = std::move(path);
        m_create = createIfMissing;
        m_opened = false;
        m_available = false;
    }

    void VirtualMemoryCard::reset()
    {
        m_terminator = kTerminatorReady;
        m_transferAddress = 0u;
    }

    bool VirtualMemoryCard::present()
    {
        if (!m_opened)
        {
            m_available = open();
            // Log only (sweep L7): an existing card file that cannot be used looked like an empty slot with no word.
            std::error_code error;
            if (!m_available && !m_path.empty() && std::filesystem::exists(m_path, error))
                std::fprintf(stderr, "[SIO2] ERROR: memory card %s exists but cannot be used (size %llu, need %llu, or locked): slot empty\n",
                             m_path.string().c_str(),
                             static_cast<unsigned long long>(std::filesystem::file_size(m_path, error)),
                             static_cast<unsigned long long>(kImageSize));
        }
        return m_available;
    }

    bool VirtualMemoryCard::open()
    {
        m_opened = true;
        if (m_path.empty())
            return false;
        std::error_code error;
        const bool exists = std::filesystem::exists(m_path, error);
        if (!exists)
        {
            if (!m_create)
                return false;
            if (m_path.has_parent_path())
                std::filesystem::create_directories(m_path.parent_path(), error);
            std::ofstream created(m_path, std::ios::binary | std::ios::trunc);
            const std::vector<uint8_t> blank(uint64_t{kRawPageSize} * kPagesPerBlock * 64u, uint8_t{0xFFu});
            for (uint64_t written = 0; written < kImageSize; written += blank.size())
                created.write(reinterpret_cast<const char *>(blank.data()), static_cast<std::streamsize>(blank.size()));
            if (!created)
            {
                std::fprintf(stderr, "[SIO2] ERROR: cannot create the memory card %s (%s)\n", m_path.string().c_str(), std::strerror(errno));
                return false;
            }
            std::fprintf(stderr, "[SIO2] memory card %s created (blank, unformatted)\n", m_path.string().c_str());
        }
        else if (std::filesystem::file_size(m_path, error) != kImageSize)
        {
            return false;
        }
        m_file.open(m_path, std::ios::binary | std::ios::in | std::ios::out);
        if (!m_file.is_open())
        {
            std::fprintf(stderr, "[SIO2] ERROR: cannot open the memory card %s (%s)\n", m_path.string().c_str(), std::strerror(errno));
            return false;
        }
        m_image.assign(kImageSize, uint8_t{0xFFu});
        m_file.seekg(0);
        m_file.read(reinterpret_cast<char *>(m_image.data()), static_cast<std::streamsize>(kImageSize));
        if (!m_file)
        {
            std::fprintf(stderr, "[SIO2] ERROR: cannot read the memory card %s (%s)\n", m_path.string().c_str(), std::strerror(errno));
            m_file.close();
            m_image.clear();
            return false;
        }
        m_dirty.assign(kPageCount, uint8_t{0u});
        m_anyDirty = false;
        m_stop = false;
        m_writer = std::thread([this] { writerLoop(); });
        return true;
    }

    void VirtualMemoryCard::markDirty(uint64_t address, size_t size)
    {
        if (size == 0u)
            return;
        const uint64_t first = address / kRawPageSize, last = (address + size - 1u) / kRawPageSize;
        for (uint64_t page = first; page <= last && page < kPageCount; ++page)
            m_dirty[static_cast<size_t>(page)] = 1u;
        m_anyDirty = true;
        m_lastWrite = std::chrono::steady_clock::now();
    }

    void VirtualMemoryCard::writerLoop()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        for (;;)
        {
            if (m_anyDirty)
            {
                const auto due = m_lastWrite + kWriteDelay;
                if (!m_stop && std::chrono::steady_clock::now() < due)
                {
                    m_wake.wait_until(lock, due);
                    continue;
                }
                writeDirty(lock);
                continue;
            }
            if (m_stop)
                return;
            m_wake.wait(lock);
        }
    }

    // The changed pages, as runs, copied under the lock and written to the card file outside it (with one flush).
    void VirtualMemoryCard::writeDirty(std::unique_lock<std::mutex> &lock)
    {
        std::vector<std::pair<uint64_t, std::vector<uint8_t>>> runs;
        size_t bytes = 0u;
        for (uint32_t page = 0; page < kPageCount;)
        {
            if (!m_dirty[page])
            {
                ++page;
                continue;
            }
            const uint32_t first = page;
            while (page < kPageCount && m_dirty[page])
                m_dirty[page++] = 0u;
            const uint64_t begin = uint64_t{kRawPageSize} * first, end = uint64_t{kRawPageSize} * page;
            runs.emplace_back(begin, std::vector<uint8_t>(m_image.begin() + static_cast<std::ptrdiff_t>(begin),
                                                          m_image.begin() + static_cast<std::ptrdiff_t>(end)));
            bytes += static_cast<size_t>(end - begin);
        }
        m_anyDirty = false;
        lock.unlock();
        const auto start = std::chrono::steady_clock::now();
        for (const auto &[address, data] : runs)
        {
            m_file.clear();
            m_file.seekp(static_cast<std::streamoff>(address));
            m_file.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
        }
        m_file.flush();
        const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        // Log only (sweep L7): the game still got its ACKs, but a failed host write is not silent.
        if (!m_file && m_ioErrors < 8u)
        {
            ++m_ioErrors;
            std::fprintf(stderr, "[SIO2] ERROR: memory card %s: host write of %zu bytes failed\n", m_path.string().c_str(), bytes);
        }
        else
            std::fprintf(stderr, "[SIO2] memory card %s: %zu KB written to the card file (%lld ms)\n", m_path.filename().string().c_str(),
                         bytes / 1024u, ms);
        lock.lock();
    }

    void VirtualMemoryCard::stopWriter()
    {
        if (!m_writer.joinable())
            return;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop = true;
        }
        m_wake.notify_all();
        m_writer.join(); // writes what is still changed first
        m_stop = false;
    }

    void VirtualMemoryCard::read(uint64_t address, uint8_t *destination, size_t size)
    {
        std::fill_n(destination, size, uint8_t{0xFFu});
        if (address >= kImageSize)
            return;
        const size_t available = static_cast<size_t>(std::min<uint64_t>(size, kImageSize - address));
        std::copy_n(m_image.data() + address, available, destination); // (only this thread writes m_image)
    }

    void VirtualMemoryCard::write(uint64_t address, const uint8_t *source, size_t size)
    {
        if (address >= kImageSize)
            return;
        const size_t available = static_cast<size_t>(std::min<uint64_t>(size, kImageSize - address));
        bool wasDirty;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            std::copy_n(source, available, m_image.data() + address);
            wasDirty = m_anyDirty;
            markDirty(address, available);
        }
        if (!wasDirty) // (a writer already waiting for the card to go quiet looks at m_lastWrite again itself)
            m_wake.notify_one();
    }

    void VirtualMemoryCard::eraseBlock(uint64_t address)
    {
        const std::vector<uint8_t> blank(uint64_t{kRawPageSize} * kPagesPerBlock, uint8_t{0xFFu});
        write(address, blank.data(), blank.size());
    }

    size_t VirtualMemoryCard::transfer(const std::vector<uint8_t> &command, std::vector<uint8_t> &response)
    {
        if (command.size() < 2u || command[0] != kDeviceMemoryCard || !present())
            return 0u;
        if (m_absentProbes != 0u) // card pulled after a savestate load (see serialize): no response, like an empty slot
        {
            if (command[1] == kProbe && --m_absentProbes == 0u)
                std::fprintf(stderr, "[SIO2] memory card %s: back after a savestate load (MCMAN re-reads it)\n",
                             m_path.filename().string().c_str());
            return 0u;
        }

        size_t cursor = 2u;
        auto next = [&]() -> uint8_t
        { return cursor < command.size() ? command[cursor++] : uint8_t{0u}; };

        std::vector<uint8_t> out{0x00u, 0x00u};
        auto acknowledge = [&](size_t length)
        {
            while (out.size() + 2u < length)
                out.push_back(0x00u);
            out.push_back(kAck);
            out.push_back(m_terminator);
        };

        switch (command[1])
        {
        case kProbe:
        case kWriteDeleteEnd:
        case kReadWriteEnd:
            acknowledge(4u);
            break;
        case kSetEraseSector:
        case kSetWriteSector:
        case kSetReadSector:
        {
            std::array<uint8_t, 4> bytes{};
            for (uint8_t &byte : bytes)
                byte = next();
            (void)next();
            const uint32_t sector = bytes[0] | (bytes[1] << 8u) | (bytes[2] << 16u) | (static_cast<uint32_t>(bytes[3]) << 24u);
            m_transferAddress = uint64_t{kRawPageSize} * sector;
            acknowledge(9u);
            break;
        }
        case kGetSpecs:
        {
            const std::array<uint8_t, 8> specs{static_cast<uint8_t>(kPageSize), static_cast<uint8_t>(kPageSize >> 8u),
                                               static_cast<uint8_t>(kPagesPerBlock), static_cast<uint8_t>(kPagesPerBlock >> 8u),
                                               static_cast<uint8_t>(kPageCount), static_cast<uint8_t>(kPageCount >> 8u),
                                               static_cast<uint8_t>(kPageCount >> 16u), static_cast<uint8_t>(kPageCount >> 24u)};
            uint8_t checksum = 0u;
            out.push_back(kAck);
            for (const uint8_t byte : specs)
            {
                out.push_back(byte);
                checksum ^= byte;
            }
            out.push_back(checksum);
            out.push_back(m_terminator);
            break;
        }
        case kSetTerminator:
            m_terminator = next();
            out.push_back(0x00u);
            out.push_back(kAck);
            out.push_back(m_terminator);
            break;
        case kGetTerminator:
            out.push_back(kAck);
            out.push_back(m_terminator);
            out.push_back(m_terminator);
            break;
        case kWriteData:
        {
            const uint8_t length = next();
            std::vector<uint8_t> data(length);
            uint8_t checksum = 0u;
            for (uint8_t &byte : data)
            {
                byte = next();
                checksum ^= byte;
            }
            write(m_transferAddress, data.data(), data.size());
            m_transferAddress += length;
            out.push_back(0x00u);
            out.push_back(kAck);
            out.insert(out.end(), length, uint8_t{0x00u});
            out.push_back(checksum);
            out.push_back(m_terminator);
            break;
        }
        case kReadData:
        {
            const uint8_t length = next();
            std::vector<uint8_t> data(length);
            read(m_transferAddress, data.data(), data.size());
            m_transferAddress += length;
            uint8_t checksum = 0u;
            for (const uint8_t byte : data)
                checksum ^= byte;
            out.push_back(0x00u);
            out.push_back(kAck);
            out.insert(out.end(), data.begin(), data.end());
            out.push_back(checksum);
            out.push_back(m_terminator);
            break;
        }
        case kEraseBlock:
            eraseBlock(m_transferAddress);
            acknowledge(4u);
            break;
        case kBoot:
        case kAuthF7:
            acknowledge(5u);
            break;
        case kAuthReset:
            m_terminator = kTerminatorReady;
            acknowledge(5u);
            break;
        case kAuthXor:
        {
            const uint8_t mode = next();
            switch (mode)
            {
            case 0x01u:
            case 0x02u:
            case 0x04u:
            case 0x0Fu:
            case 0x11u:
            case 0x13u:
            {
                uint8_t checksum = 0u;
                for (int i = 0; i < 8; ++i)
                    checksum ^= next();
                out.push_back(0x00u);
                out.push_back(kAck);
                out.insert(out.end(), 8u, uint8_t{0x00u});
                out.push_back(checksum);
                out.push_back(m_terminator);
                break;
            }
            case 0x06u:
            case 0x07u:
            case 0x0Bu:
                acknowledge(14u);
                break;
            default:
                acknowledge(5u);
                break;
            }
            break;
        }
        default:
            return 0u;
        }

        std::copy_n(out.begin(), std::min(out.size(), response.size()), response.begin());
        return out.size();
    }
}
