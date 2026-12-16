// A sampling profiler for the Switch build (switch/README.md), on when profile.txt is in sdmc:/switch/STAR.
//
// Every pthread is registered when it is created (star_switch.cpp's thread wrapper). A sampler thread pauses each in
// turn (svcSetThreadActivity), reads where it is (svcGetThreadContext3: pc, and lr for the caller) and lets it go,
// about 500 times a second. Samples are counted per function with prof_syms.txt (next to STAR.nro, made from the ELF
// at build time: "<hex address> <name>" sorted by address), and every 20 s the log gets, for each busy thread, the
// functions it was found in most, with their callers' functions.

#include <switch.h>

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

extern "C" char _start; // libnx's crt0 entry: the image's first byte, the ELF's address 0 (__start__ is absolute: not relocated)

namespace
{
    struct Symbol
    {
        uint64_t addr;
        std::string name;
    };

    struct ThreadStats
    {
        Handle handle = INVALID_HANDLE;
        std::string name;                                 // ThreadNaming (starProfNameThread)
        bool recordPcs = false;                           // the thread STAR_PROF_PCS names (default VUThread)
        bool inclusive = false;                           // the thread STAR_PROF_INCLUSIVE names: time with callees
        std::unordered_map<uint32_t, uint32_t> incl;      // symbol index -> samples it was on the stack (once a sample)
        std::unordered_map<uint64_t, uint32_t> pcs;       // image offset -> samples, for addr2line on the PC
        uint64_t samples = 0;
        uint32_t failures = 0;
        std::unordered_map<uint32_t, uint32_t> functions; // symbol index -> samples
        std::unordered_map<uint64_t, uint32_t> callers;   // (function << 32 | caller function) -> samples
        uint64_t blocked = 0;                             // samples waiting in the kernel
        uint64_t cpuStart = 0;                            // the kernel's tick count for the thread at the window start
        std::unordered_map<uint32_t, uint32_t> blockedIn; // the first frame above the waiting that is not a lock or wait
    };

    Mutex g_lock;
    std::vector<ThreadStats> g_threads; // under g_lock
    std::vector<Symbol> g_symbols;
    bool g_enabled = false;
    bool g_samplerStarted = false;
    std::atomic<bool> g_samplerStop{false};
    Thread g_sampler;

    constexpr uint32_t kUnknown = 0xFFFFFFFFu;

    uint32_t findSymbol(uint64_t pc)
    {
        const uint64_t off = pc - reinterpret_cast<uintptr_t>(&_start);
        auto it = std::upper_bound(g_symbols.begin(), g_symbols.end(), off,
                                   [](uint64_t v, const Symbol &s) { return v < s.addr; });
        if (it == g_symbols.begin())
            return kUnknown;
        return static_cast<uint32_t>((it - g_symbols.begin()) - 1);
    }

    const char *symbolName(uint32_t index)
    {
        return index < g_symbols.size() ? g_symbols[index].name.c_str() : "?";
    }

    // Locks, waits and the C library: a blocked sample is put down to the first frame above these.
    bool isLibraryHelper(uint32_t index)
    {
        if (index == kUnknown)
            return false;
        const char *n = symbolName(index);
        static const char *const kPrefixes[] = {"_malloc_r", "_free_r", "_memalign_r", "_realloc_r", "_calloc_r", "malloc",
                                                "free", "memalign", "memmove", "memcpy", "memset", "operator new",
                                                "operator delete", "aligned_alloc", "__malloc", "posix_memalign",
                                                "_aligned_malloc", "_aligned_free", "_mm_malloc", "Common::Aligned"};
        for (const char *p : kPrefixes)
            if (std::strncmp(n, p, std::strlen(p)) == 0)
                return true;
        return false;
    }

    bool isLowLevel(uint32_t index)
    {
        if (index == kUnknown)
            return true;
        const char *n = symbolName(index);
        static const char *const kPrefixes[] = {"svc", "mutex", "rmutex", "condvar", "pthread_", "__libc_", "__syscall_",
                                                "std::condition_variable", "std::mutex", "std::__", "std::unique_lock",
                                                "std::_V2::condition_variable_any", "__gthread", "_ZN", "abstimespec",
                                                "std::this_thread", "nanosleep", "usleep", "sleep", "threadWait",
                                                "waitSingle", "waitObjects", "eventWait", "semaphoreWait", "leventWait",
                                                "std::counting_semaphore", "std::binary_semaphore", "__aarch64", "sched_yield"};
        for (const char *p : kPrefixes)
            if (std::strncmp(n, p, std::strlen(p)) == 0)
                return true;
        return false;
    }

    void loadSymbols()
    {
        FILE *f = std::fopen("sdmc:/switch/STAR/prof_syms.txt", "r");
        if (!f)
        {
            std::printf("[prof] no prof_syms.txt next to STAR.nro: functions are shown as addresses\n");
            return;
        }
        char line[1024];
        while (std::fgets(line, sizeof(line), f))
        {
            char *end = nullptr;
            const uint64_t addr = std::strtoull(line, &end, 16);
            if (!end || *end != ' ')
                continue;
            std::string name(end + 1);
            while (!name.empty() && (name.back() == '\n' || name.back() == '\r'))
                name.pop_back();
            g_symbols.push_back(Symbol{addr, std::move(name)});
        }
        std::fclose(f);
        std::sort(g_symbols.begin(), g_symbols.end(), [](const Symbol &a, const Symbol &b) { return a.addr < b.addr; });
        std::printf("[prof] %zu symbols\n", g_symbols.size());
    }

    uint64_t threadCpuTicks(Handle handle)
    {
        uint64_t ticks = 0;
        if (handle == INVALID_HANDLE || R_FAILED(svcGetInfo(&ticks, InfoType_ThreadTickCount, handle, UINT64_MAX)))
            return 0;
        return ticks;
    }

    void report(double seconds, const char *title = nullptr)
    {
        mutexLock(&g_lock);
        if (title)
            std::printf("[prof] ---- %s: %.0f s of samples ----\n", title, seconds);
        else
            std::printf("[prof] ---- %.0f s of samples ----\n", seconds);
        for (size_t t = 0; t < g_threads.size(); ++t)
        {
            ThreadStats &ts = g_threads[t];
            if (ts.samples + ts.blocked < 200)
                continue;
            std::vector<std::pair<uint32_t, uint32_t>> top(ts.functions.begin(), ts.functions.end());
            std::sort(top.begin(), top.end(), [](auto &a, auto &b) { return a.second > b.second; });
            // "running" counts a thread that is ready but has no core; cpu is the time it really ran (the kernel's count)
            const uint64_t cpuNow = threadCpuTicks(ts.handle);
            const double cpuPct = cpuNow >= ts.cpuStart && seconds > 0.0
                                      ? 100.0 * armTicksToNs(cpuNow - ts.cpuStart) / (seconds * 1e9) : -1.0;
            std::printf("[prof] thread %zu %s: %" PRIu64 " samples running, %" PRIu64 " waiting, cpu %.1f%%\n", t,
                        ts.name.empty() ? "-" : ts.name.c_str(), ts.samples, ts.blocked, cpuPct);
            {
                std::vector<std::pair<uint32_t, uint32_t>> waits(ts.blockedIn.begin(), ts.blockedIn.end());
                std::sort(waits.begin(), waits.end(), [](auto &a, auto &b) { return a.second > b.second; });
                for (size_t i = 0; i < waits.size() && i < 6; ++i)
                    if (ts.blocked && 100.0 * waits[i].second / ts.blocked >= 3.0)
                        std::printf("[prof]   waits %4.1f%% in %s\n", 100.0 * waits[i].second / ts.blocked,
                                    symbolName(waits[i].first));
            }
            for (size_t i = 0; i < top.size() && i < 30; ++i)
            {
                const double pct = 100.0 * top[i].second / static_cast<double>(ts.samples);
                if (pct < 0.4)
                    break;
                // the function's two most frequent callers
                uint32_t best[2] = {kUnknown, kUnknown}, bestCount[2] = {0, 0};
                for (const auto &[key, count] : ts.callers)
                    if (static_cast<uint32_t>(key >> 32) == top[i].first)
                    {
                        const uint32_t caller = static_cast<uint32_t>(key);
                        if (count > bestCount[0])
                        {
                            best[1] = best[0], bestCount[1] = bestCount[0];
                            best[0] = caller, bestCount[0] = count;
                        }
                        else if (count > bestCount[1])
                            best[1] = caller, bestCount[1] = count;
                    }
                std::printf("[prof]   %5.1f%% %s  <- %s (%u), %s (%u)\n", pct, symbolName(top[i].first),
                            symbolName(best[0]), bestCount[0], symbolName(best[1]), bestCount[1]);
            }
            if (ts.inclusive && !ts.incl.empty())
            {
                // time including callees (each function once a sample, anywhere on the frame-pointer chain)
                std::vector<std::pair<uint32_t, uint32_t>> incl(ts.incl.begin(), ts.incl.end());
                std::sort(incl.begin(), incl.end(), [](auto &a, auto &b) { return a.second > b.second; });
                for (size_t i = 0; i < incl.size() && i < 250; ++i)
                    std::printf("[prof-incl] %5.1f%% %s\n", 100.0 * incl[i].second / static_cast<double>(ts.samples), symbolName(incl[i].first));
                ts.incl.clear();
            }
            if (!ts.pcs.empty())
            {
                // the 400 most sampled instructions, for tools: addr2line -e STAR -f -i on the offsets
                std::vector<std::pair<uint64_t, uint32_t>> pcs(ts.pcs.begin(), ts.pcs.end());
                std::sort(pcs.begin(), pcs.end(), [](auto &a, auto &b) { return a.second > b.second; });
                for (size_t i = 0; i < pcs.size() && i < 400; ++i)
                    std::printf("[prof-pc] %zu %#" PRIx64 " %u\n", t, pcs[i].first, pcs[i].second);
                ts.pcs.clear();
            }
            ts.samples = 0;
            ts.cpuStart = threadCpuTicks(ts.handle);
            ts.functions.clear();
            ts.callers.clear();
            ts.blocked = 0;
            ts.blockedIn.clear();
        }
        mutexUnlock(&g_lock);
    }

    uint64_t g_windowStart = 0;
    bool g_periodic = true; // the 20 s reports (off in a bench run: it asks for its own)

    void samplerMain(void *)
    {
        const Handle self = threadGetCurHandle();
        uint64_t &windowStart = g_windowStart;
        windowStart = armGetSystemTick();
        while (!g_samplerStop.load(std::memory_order_relaxed))
        {
            svcSleepThread(2'000'000); // 2 ms
            mutexLock(&g_lock);
            for (ThreadStats &ts : g_threads)
            {
                if (ts.handle == INVALID_HANDLE || ts.handle == self || ts.failures > 50)
                    continue;
                if (R_FAILED(svcSetThreadActivity(ts.handle, ThreadActivity_Paused)))
                {
                    ++ts.failures;
                    continue;
                }
                ThreadContext ctx{};
                const Result rc = svcGetThreadContext3(&ctx, ts.handle);
                svcSetThreadActivity(ts.handle, ThreadActivity_Runnable);
                if (R_FAILED(rc))
                {
                    ++ts.failures;
                    continue;
                }
                ts.failures = 0;
                // a thread waiting in the kernel is not using the CPU: counted apart, with what it waits in (the frame
                // pointer chain: the runtime and STAR's code are built with frame pointers on the Switch)
                const uint32_t fn = findSymbol(ctx.pc.x);
                const uint32_t caller = findSymbol(ctx.lr);
                if (fn != kUnknown && std::strncmp(symbolName(fn), "svc", 3) == 0)
                {
                    ++ts.blocked;
                    uint32_t where = caller;
                    uint64_t fp = ctx.fp;
                    for (int depth = 0; depth < 12 && isLowLevel(where); ++depth)
                    {
                        if (fp == 0 || (fp & 0xF) || fp < ctx.sp || fp - ctx.sp > (16u << 20))
                            break;
                        const uint64_t *frame = reinterpret_cast<const uint64_t *>(fp);
                        where = findSymbol(frame[1]);
                        fp = frame[0];
                    }
                    ++ts.blockedIn[where];
                    continue;
                }
                ++ts.samples;
                if (ts.recordPcs)
                    ++ts.pcs[ctx.pc.x - reinterpret_cast<uintptr_t>(&_start)];
                ++ts.functions[fn];
                // In the C library's allocator and copies (no frame of their own that names a caller worth knowing:
                // "_malloc_r <- _malloc_r"), the caller is the first frame up the frame-pointer chain outside them.
                uint32_t named = caller;
                if (isLibraryHelper(fn))
                {
                    uint64_t fp = ctx.fp;
                    for (int depth = 0; depth < 8 && (named == fn || isLibraryHelper(named) || isLowLevel(named)); ++depth)
                    {
                        if (fp == 0 || (fp & 0xF) || fp < ctx.sp || fp - ctx.sp > (16u << 20))
                            break;
                        const uint64_t *frame = reinterpret_cast<const uint64_t *>(fp);
                        named = findSymbol(frame[1]);
                        fp = frame[0];
                    }
                }
                ++ts.callers[(static_cast<uint64_t>(fn) << 32) | named];
                if (ts.inclusive)
                {
                    uint32_t seen[96];
                    int count = 0;
                    auto add = [&](uint32_t f) {
                        if (f == kUnknown)
                            return;
                        for (int i = 0; i < count; ++i)
                            if (seen[i] == f)
                                return;
                        if (count < 96)
                            seen[count++] = f;
                    };
                    add(fn);
                    add(caller); // (a leaf without a frame of its own: lr names the caller)
                    uint64_t fp = ctx.fp;
                    for (int depth = 0; depth < 90; ++depth)
                    {
                        if (fp == 0 || (fp & 0xF) || fp < ctx.sp || fp - ctx.sp > (16u << 20))
                            break;
                        const uint64_t *frame = reinterpret_cast<const uint64_t *>(fp);
                        add(findSymbol(frame[1]));
                        fp = frame[0];
                    }
                    for (int i = 0; i < count; ++i)
                        ++ts.incl[seen[i]];
                }
            }
            mutexUnlock(&g_lock);
            const double seconds = armTicksToNs(armGetSystemTick() - windowStart) / 1e9;
            if (g_periodic && seconds >= 20.0)
            {
                report(seconds);
                windowStart = armGetSystemTick();
            }
        }
    }
} // namespace

void starProfRegisterThread(Handle handle)
{
    if (!g_enabled)
        return;
    mutexLock(&g_lock);
    for (const ThreadStats &ts : g_threads)
        if (ts.handle == handle)
        {
            mutexUnlock(&g_lock);
            return;
        }
    ThreadStats ts;
    ts.handle = handle;
    g_threads.push_back(std::move(ts));
    mutexUnlock(&g_lock);
}

void starProfNameThread(Handle handle, const char *name)
{
    if (!g_enabled)
        return;
    mutexLock(&g_lock);
    // (a new thread names itself before its creator registers it: the name comes first then, the registration finds it)
    const char *pcThread = std::getenv("STAR_PROF_PCS");
    const bool recordPcs = std::strcmp(name, pcThread ? pcThread : "VUThread") == 0;
    const char *inclThread = std::getenv("STAR_PROF_INCLUSIVE");
    const bool inclusive = inclThread && std::strcmp(name, inclThread) == 0;
    bool found = false;
    for (ThreadStats &ts : g_threads)
        if (ts.handle == handle)
        {
            ts.name = name;
            ts.recordPcs = recordPcs;
            ts.inclusive = inclusive;
            found = true;
        }
    if (!found)
    {
        ThreadStats ts;
        ts.handle = handle;
        ts.name = name;
        ts.recordPcs = recordPcs;
        ts.inclusive = inclusive;
        g_threads.push_back(std::move(ts));
    }
    mutexUnlock(&g_lock);
}

void starProfReport(const char *title)
{
    if (!g_enabled)
        return;
    report(armTicksToNs(armGetSystemTick() - g_windowStart) / 1e9, title);
    g_windowStart = armGetSystemTick();
}

void starProfStart(bool force)
{
    FILE *f = std::fopen("sdmc:/switch/STAR/profile.txt", "r");
    if (!f && !force)
        return;
    if (f)
        std::fclose(f);
    g_enabled = true;
    g_periodic = !force;
    loadSymbols();
    std::printf("[prof] on: every thread sampled every 2 ms, a report every 20 s (image at %p)\n",
                static_cast<void *>(&_start));
    // Core 2 at a high priority, so a sample is taken when it is due.
    if (R_FAILED(threadCreate(&g_sampler, samplerMain, nullptr, nullptr, 0x10000, 0x20, 2)) ||
        R_FAILED(threadStart(&g_sampler)))
        std::printf("[prof] the sampler thread did not start\n");
    else
        g_samplerStarted = true;
}

// userAppExit: no thread of ours may outlive the program (the homebrew loader runs the next .nro in this process).
void starProfStop()
{
    if (!g_samplerStarted)
        return;
    g_samplerStop.store(true);
    threadWaitForExit(&g_sampler);
    threadClose(&g_sampler);
    g_samplerStarted = false;
}

// ---------------------------------------------------------------- crashes
// libnx calls __libnx_exception_handler on its own stack when a thread faults (instead of the system closing the
// software with no word). It writes what happened to the log (the network log when netlog.txt is there): the fault,
// pc / lr / the fault address as offsets into the ELF (switch/README.md: build-switch/bin/STAR, addr2line or nm), with
// names when prof_syms.txt is loaded, and the code addresses found on the thread's stack (a rough call chain: the
// code is built without frame pointers). Then the program ends as libnx would.
extern "C" {
alignas(16) u8 __nx_exception_stack[0x8000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
u32 __nx_exception_ignoredebug = 1;

void __libnx_exception_handler(ThreadExceptionDump *ctx)
{
    const uintptr_t base = reinterpret_cast<uintptr_t>(&_start);
    const auto where = [&](uint64_t a) -> const char *
    {
        const uint32_t i = a >= base ? findSymbol(a) : kUnknown;
        return i == kUnknown ? "?" : symbolName(i);
    };
    std::printf("\n[crash] thread %#x: exception %#x (esr %#x) at pc +%#" PRIx64 " %s\n", static_cast<unsigned>(threadGetCurHandle()),
                ctx->error_desc, ctx->esr, ctx->pc.x - base, where(ctx->pc.x));
    std::printf("[crash] lr +%#" PRIx64 " %s; fault address %#" PRIx64 "; sp %#" PRIx64 "; image at %#" PRIxPTR "\n",
                ctx->lr.x - base, where(ctx->lr.x), ctx->far.x, ctx->sp.x, base);
    for (int r = 0; r < 29; r += 4)
        std::printf("[crash] x%-2d %016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %016" PRIx64 "\n", r, ctx->cpu_gprs[r].x,
                    r + 1 < 29 ? ctx->cpu_gprs[r + 1].x : 0, r + 2 < 29 ? ctx->cpu_gprs[r + 2].x : 0,
                    r + 3 < 29 ? ctx->cpu_gprs[r + 3].x : 0);
    {
        // what the fault address is: heap (newlib's, between fake_heap_start and _end), and the kernel's view of the
        // page (state, attribute, permission: e.g. a heap block still lent out as a thread stack or transfer memory)
        extern char *fake_heap_start, *fake_heap_end;
        MemoryInfo info{};
        u32 page = 0;
        const Result rc = svcQueryMemory(&info, &page, ctx->far.x);
        std::printf("[crash] heap %p-%p; fault page: rc %#x, %#" PRIx64 "+%#" PRIx64 " type %#x attr %#x perm %#x\n",
                    static_cast<void *>(fake_heap_start), static_cast<void *>(fake_heap_end), rc, info.addr, info.size,
                    info.type, info.attr, info.perm);
    }
    // the end of STAR's code: the last symbol, or 64 MB
    const uintptr_t end = base + (g_symbols.empty() ? (64u << 20) : g_symbols.back().addr + 0x1000);
    const uint64_t *stack = reinterpret_cast<const uint64_t *>(ctx->sp.x & ~uint64_t(7));
    int shown = 0;
    for (int i = 0; i < 2048 && shown < 24; ++i)
    {
        MemoryInfo info{};
        u32 page = 0;
        if (i % 512 == 0 && (R_FAILED(svcQueryMemory(&info, &page, reinterpret_cast<u64>(stack + i))) ||
                             !(info.perm & Perm_R)))
            break;
        const uint64_t v = stack[i];
        if (v > base && v < end)
        {
            std::printf("[crash]   stack +%#" PRIx64 " %s\n", v - base, where(v));
            ++shown;
        }
    }
    std::fflush(stdout);
    std::fflush(stderr);
    svcSleepThread(500'000'000); // the log's last lines out over the network
    svcBreak(BreakReason_Panic, 0, 0);
}
}
