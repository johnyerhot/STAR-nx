#pragma once

#include "runtime/gs/gs_backend.h"
#include "runtime/gs/gs_backend_state.h"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

class GSThreadedBackend final : public GSRasterBackend, public GSBackendStateAccess
{
public:
    explicit GSThreadedBackend(std::unique_ptr<GSRasterBackend> inner);
    ~GSThreadedBackend() override;

    static std::unique_ptr<GSRasterBackend> MakeDefault();
    static void SetEnabledByDefault(bool enabled);
    static void SetGpuByDefault(bool enabled);

    void Initialize(uint8_t *vram, uint32_t vramSize) override;
    void Reset() override;

    void Submit(const GSPrimitiveBatch &batch) override;
    void LoadClut(const GSTex0Reg &tex0, const GSTexClutReg &texclut) override;

    void BeginTransfer(const GSTransferCommand &command) override;
    void UploadImage(const uint8_t *data, uint32_t sizeBytes) override;

    void Flush() override;
    void TextureFlush() override;
    void Sync(GSSyncReason reason) override;
    PresentationFrame Present(const GSPresentationRequest &request) override;

    bool ClearFramebuffer(const GSContext &context, uint32_t rgba) override;
    uint32_t ConsumeLocalToHostBytes(uint8_t *dst, uint32_t maxBytes) override;

    uint32_t ReadVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const override;
    void WriteVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value) override;
    void SnapshotVram(std::vector<uint8_t> &out) const override;
    GSTransferSnapshot GetTransferSnapshot() const override;

    bool WantsRawGif() const override { return m_rawGif; }
    void RawGif(const uint8_t *data, uint32_t sizeBytes) override;
    void ReleaseLent(std::vector<uint8_t> *buffer); // ps2xGsLendEnd: queued after the references into it
    void VSync(const GSVSyncRegs &regs) override;
    void GsReset() override;

    bool ExportState(GSBackendState &out) override;
    bool ImportState(const GSBackendState &state) override;

    GSRasterBackend &Inner() { return *m_inner; }

private:
    enum class Op : uint8_t
    {
        Mxcsr,
        Submit,
        LoadClut,
        BeginTransfer,
        Upload,
        TextureFlush,
        WriteVram,
        Sync,
        Present,
        DrawState,
        Vertices,
        Call,
        RawGif,
        VSync,
        GsReset,
        Pad, // nothing: puts the next record's payload on a 16-byte boundary
        RawGifRef, // RawGif whose bytes stay where they are: {pointer, length} into a buffer the GIF thread lent
        FreeLent,  // the lent buffer (a heap std::vector<uint8_t>*) is no longer read: back to the pool
    };

    void Enqueue(Op op, const void *payload, uint32_t size);
    void PublishLocked();
    void Drain() const;
    void RunOnWorker(const std::function<void()> &function) const;
    void WorkerLoop();
    void Execute(const std::vector<uint8_t> &chunk, GSPrimitiveBatch &draw);

    std::unique_ptr<GSRasterBackend> m_inner;
    bool m_rawGif = false; // m_inner->WantsRawGif(), read without going to the worker
    int64_t m_presentWaitUs = -1; // GS thread: microseconds until the inner backend's next present (PresentPoll)

    mutable std::mutex m_producerMutex;
    std::vector<uint8_t> m_open;
    size_t m_openLent = 0u; // bytes m_open's RawGifRef records point at (they count toward a publish)
    uint32_t m_lastMxcsr = UINT32_MAX;
    GSDrawState m_lastDrawState{};
    bool m_drawStateValid = false;
    bool m_compactQueue = true;
    size_t m_queueChunkLimit = 8u;

    mutable std::mutex m_queueMutex;
    mutable std::condition_variable m_workCv;
    mutable std::condition_variable m_doneCv;
    std::deque<std::vector<uint8_t>> m_pending;
    std::deque<int64_t> m_pendingSince; // when each pending chunk was queued (steady clock, ns)
    bool RoomInQueueLocked() const;     // m_queueMutex held
    std::vector<std::vector<uint8_t>> m_spare;
    uint64_t m_published = 0u;
    uint64_t m_completed = 0u;
    bool m_stop = false;

    mutable std::mutex m_execMutex;
    std::thread m_worker;
};
