#include "star/play_log.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <system_error>
#include <thread>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define NOGDI
#define NOUSER
#include <windows.h>
#include <io.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace star
{
    namespace fs = std::filesystem;

    std::string logName(const fs::path &path)
    {
        const std::u8string name = path.filename().u8string();
        return name.empty() ? std::string("(none)") : std::string(name.begin(), name.end());
    }

    namespace
    {
        // A log can never grow without end: past this size nothing more is written in this run.
        constexpr long long kLogLimit = 20ll * 1024 * 1024;

#if defined(_WIN32)
        bool outputTaken()
        {
            // a file or a pipe (a test, "STAR.exe > log"), or a console to print to: left as it is
            const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
            if (!out || out == INVALID_HANDLE_VALUE)
                return false;
            const DWORD type = GetFileType(out);
            return type == FILE_TYPE_DISK || type == FILE_TYPE_PIPE || type == FILE_TYPE_CHAR;
        }
#else
        bool outputTaken()
        {
            // a terminal, a file or a pipe (a test, "./STAR > log", start-star.sh): left as it is. Started from a
            // desktop or file manager, stdout is /dev/null or the session's journal socket: the log takes it.
            if (isatty(STDOUT_FILENO))
                return true;
#if defined(__SWITCH__)
            if (std::getenv("STAR_NETLOG")) // the Switch's network log (switch/star_switch.cpp)
                return true;
#endif
            struct stat info{};
            if (fstat(STDOUT_FILENO, &info) != 0)
                return false;
            return S_ISREG(info.st_mode) || S_ISFIFO(info.st_mode);
        }
#endif
    }

    bool startPlayLog(const fs::path &exeDir)
    {
        if (outputTaken())
            return false;
        std::error_code error;
        fs::current_path(exeDir, error);
        const fs::path logs = exeDir / "logs";
        fs::create_directories(logs, error);
        // the runs before: play_previous_1 is the newest
        const fs::path last = logs / "play_last.log";
        for (int n = 2; n >= 0; --n)
        {
            const fs::path from = n == 0 ? last : logs / ("play_previous_" + std::to_string(n) + ".log");
            const fs::path to = logs / ("play_previous_" + std::to_string(n + 1) + ".log");
            if (fs::exists(from, error))
            {
                fs::remove(to, error);
                fs::rename(from, to, error);
            }
        }
        // Both streams append to the one file (appends do not overwrite each other), unbuffered: a crash loses nothing.
#if defined(_WIN32)
        // (_wfreopen, not _wfreopen_s: the _s kind takes the file for itself, the second open then fails, and the
        // program died on the closed stream at once; found by starting it as a player does)
        if (!_wfreopen(last.c_str(), L"a", stdout))
            return false;
        const bool errorsToo = _wfreopen(last.c_str(), L"a", stderr) != nullptr;
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        if (errorsToo)
            std::setvbuf(stderr, nullptr, _IONBF, 0);
        // for code that writes through the process's handles (libraries loaded later take them from here)
        if (const int fd = _fileno(stdout); fd >= 0)
            SetStdHandle(STD_OUTPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(fd)));
        if (const int fd = _fileno(stderr); errorsToo && fd >= 0)
            SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(fd)));
#else
        // freopen reuses descriptors 1 and 2, so libraries that write to them directly land in the log as well
        if (!std::freopen(last.c_str(), "a", stdout))
            return false;
        const bool errorsToo = std::freopen(last.c_str(), "a", stderr) != nullptr;
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        if (errorsToo)
            std::setvbuf(stderr, nullptr, _IONBF, 0);
#endif
        std::thread([last]
        {
            for (;;)
            {
                std::this_thread::sleep_for(std::chrono::seconds(5));
                std::error_code sizeError;
                const auto size = fs::file_size(last, sizeError);
                if (!sizeError && static_cast<long long>(size) > kLogLimit)
                {
                    std::fprintf(stderr, "[STAR] the log has reached %lld MB: nothing more is written in this run%c",
                                 kLogLimit / (1024 * 1024), 10);
#if defined(_WIN32)
                    FILE *none = nullptr;
                    freopen_s(&none, "NUL", "w", stdout);
                    freopen_s(&none, "NUL", "w", stderr);
#else
                    (void)std::freopen("/dev/null", "w", stdout);
                    (void)std::freopen("/dev/null", "w", stderr);
#endif
                    return;
                }
            }
        }).detach();
        return true;
    }
}
