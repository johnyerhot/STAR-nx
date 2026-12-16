// STAR's start-up on the Nintendo Switch (switch/README.md): libnx calls userAppInit() before main() (and before the
// C++ constructors: nothing here may start a thread that uses the program's globals) and userAppExit() after it, so
// main.cpp runs as it does on the PC. Here:
//   - the program's folder is sdmc:/switch/STAR (main.cpp programDir), and the working folder too;
//   - the disc image: STAR_ISO, else the first .chd or .iso in that folder;
//   - the runtime's defaults for the Switch: no whole-image read into memory (PS2X_CD_WARM=0), the renderer
//     PCSX2's GS (PS2X_GS_RENDERER=pcsx2, on NVK), no spin before a vblank, pacing statistics in the log;
//   - netlog.txt in that folder ("<PC address>:<port>", e.g. 192.168.0.10:9000): stdout and stderr go to that TCP
//     listener instead of logs/play_last.log on the SD card (star/play_log.cpp leaves them alone, STAR_NETLOG);
//   - every thread created without a stack of its own gets 16 MB, as STAR.exe's main thread on Windows
//     (/STACK:16777216): guest call chains run on the host stack, and libnx's default is 128 KB. The game thread is a
//     std::thread (ps2_runtime.cpp), which cannot be given a stack size, so pthread creation is wrapped
//     (-Wl,--wrap=__syscall_thread_create, src/CMakeLists.txt);
//   - profile.txt in that folder: the sampling profiler (prof_switch.cpp) reports to the log every 20 s.

#include <switch.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;

#include "runtime/ps2_save_state.h"

#include <thread>
#include <vector>

void starProfRegisterThread(Handle handle); // prof_switch.cpp
void starProfStart(bool force);
void starProfStop();
void starProfReport(const char *title);
void starProfNameThread(Handle handle, const char *name);
extern "C" void raylibNxRequestClose(bool fastExit); // raylib_nx.cpp
extern "C" void raylibNxBenchWalk(int walk); // 0 still, 1 forward and back, 2 slowly back, 3 strafe, 4 turn
extern "C" void raylibNxBenchCircle(bool down);

extern "C" int __system_argc; // libnx: what main() gets
extern "C" char **__system_argv;

namespace
{
    constexpr const char *kFolder = "sdmc:/switch/STAR";
    constexpr size_t kMinThreadStack = 16u * 1024u * 1024u;

    // Remote test runs (star-loader.nro, switch/README.md): arguments for this file, taken out before main() sees them.
    //   --bench <s>    load the quick save state, settle, measure <s> seconds, report, quit
    //   --load-at <s>  when the state is loaded (default 20 s after the start: the title menu is up); -1: never (the
    //                  run from the boot: the logos and the opening movie)
    //   --walk         walk forward and back (left stick) while measuring
    //   --back         walk slowly back the whole time (half the stick; away from an enemy in front)
    //   --strafe       the left stick left 2 s, right 2 s
    //   --press <s>    press Circle (300 ms) <s> seconds after the start; several allowed (from the boot: past the
    //                  "no memory card" notice, ~5-10 s in, into the intro movie)
    //   --return <nro> start that .nro when STAR ends (the loader)
    //   --env N=V      an environment setting for this run (before the Switch defaults below, so it wins)
    int g_benchSeconds = 0;
    int g_benchLoadAt = 20;
    int g_benchWalk = 0;
    std::vector<int> g_benchPresses;
    std::string g_returnTo;

    void takeOwnArguments()
    {
        std::vector<char *> kept;
        for (int i = 0; i < __system_argc; ++i)
        {
            const std::string arg = __system_argv[i] ? __system_argv[i] : "";
            const bool hasValue = i + 1 < __system_argc;
            if (arg == "--bench" && hasValue)
                g_benchSeconds = std::atoi(__system_argv[++i]);
            else if (arg == "--load-at" && hasValue)
                g_benchLoadAt = std::atoi(__system_argv[++i]);
            else if (arg == "--walk")
                g_benchWalk = 1;
            else if (arg == "--back")
                g_benchWalk = 2;
            else if (arg == "--strafe")
                g_benchWalk = 3;
            else if (arg == "--turn")
                g_benchWalk = 4;
            else if (arg == "--lag")
                g_benchWalk = 5;
            else if (arg == "--lag-right")
                g_benchWalk = 6;
            else if (arg == "--lag-left")
                g_benchWalk = 7;
            else if (arg == "--press" && hasValue)
                g_benchPresses.push_back(std::atoi(__system_argv[++i]));
            else if (arg == "--return" && hasValue)
                g_returnTo = __system_argv[++i];
            else if (arg == "--env" && hasValue)
            {
                const std::string setting = __system_argv[++i];
                if (const size_t eq = setting.find('='); eq != std::string::npos && eq > 0)
                    setenv(setting.substr(0, eq).c_str(), setting.substr(eq + 1).c_str(), 1);
            }
            else
                kept.push_back(__system_argv[i]);
        }
        const int before = __system_argc;
        for (size_t i = 0; i < kept.size(); ++i)
            __system_argv[i] = kept[i];
        __system_argc = static_cast<int>(kept.size());
        if (__system_argc < before)
            __system_argv[__system_argc] = nullptr; // (a slot that held one of ours)
    }

    // Every thread there is besides the main one (the thread wrapper below), for starSwitchFastExit.
    Mutex g_threadsLock;
    // (copies: a joined thread's Thread is freed; its handle and stack mapping are gone then, and the calls below fail)
    struct ThreadRecord
    {
        Handle handle;
        void *stackMem;
        void *stackMirror;
    };
    ThreadRecord g_threads[256];
    int g_threadCount = 0;

    void sleepSeconds(int s) { svcSleepThread(static_cast<int64_t>(s) * 1'000'000'000LL); }

    void benchMain()
    {
        std::printf("[bench] %d s, the state loaded at %d s, settling 8 s%s\n", g_benchSeconds, g_benchLoadAt,
                    g_benchWalk >= 5 ? ", input lag turns" : g_benchWalk == 4 ? ", turning" : g_benchWalk == 2 ? ", walking slowly back" : g_benchWalk ? ", walking" : "");
        if (!g_benchPresses.empty())
            std::thread([] {
                std::vector<int> at = g_benchPresses;
                std::sort(at.begin(), at.end());
                int now = 0;
                for (int s : at)
                {
                    if (s > now)
                        sleepSeconds(s - now);
                    now = std::max(now, s);
                    std::printf("[bench] pressing Circle at %d s\n", s);
                    raylibNxBenchCircle(true);
                    svcSleepThread(300'000'000LL);
                    raylibNxBenchCircle(false);
                }
            }).detach();
        if (g_benchLoadAt >= 0)
        {
            sleepSeconds(g_benchLoadAt);
            std::printf("[bench] loading the quick save state\n");
            ps2x::savestate::requestQuickLoad();
        }
        sleepSeconds(8);
        starProfReport("settling (discarded)");
        raylibNxBenchWalk(g_benchWalk);
        std::printf("[bench] measuring start\n");
        sleepSeconds(g_benchSeconds);
        std::printf("[bench] measuring end\n");
        raylibNxBenchWalk(0);
        starProfReport("bench");
        if (!g_returnTo.empty())
            envSetNextLoad(g_returnTo.c_str(), g_returnTo.c_str());
        std::printf("[bench] done: closing%s\n", g_returnTo.empty() ? "" : ", back to the loader");
        std::fflush(nullptr);
        raylibNxRequestClose(true); // the main thread exits at once (starSwitchFastExit)
        sleepSeconds(20);
        std::printf("[bench] the game did not close in 20 s: exit\n");
        std::fflush(nullptr);
        std::exit(0);
    }

    void defaultEnv(const char *name, const char *value) { setenv(name, value, 0); }

    void findDiscImage()
    {
        if (const char *iso = std::getenv("STAR_ISO"); iso && *iso)
            return;
        // An .iso before a .chd (the CHD's reads hitch: each hunk is decompressed on the game thread).
        std::error_code error;
        std::string chd;
        for (const auto &entry : fs::directory_iterator(kFolder, error))
        {
            std::string ext = entry.path().extension().string();
            for (char &c : ext)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (!entry.is_regular_file(error))
                continue;
            if (ext == ".iso")
            {
                setenv("STAR_ISO", entry.path().string().c_str(), 1);
                return;
            }
            if (ext == ".chd" && chd.empty())
                chd = entry.path().string();
        }
        if (!chd.empty())
            setenv("STAR_ISO", chd.c_str(), 1);
    }

    void startNetLog()
    {
        FILE *f = std::fopen("sdmc:/switch/STAR/netlog.txt", "r");
        if (!f)
            return;
        char line[128] = {};
        const bool read = std::fgets(line, sizeof(line), f) != nullptr;
        std::fclose(f);
        char *colon = read ? std::strchr(line, ':') : nullptr;
        if (!colon)
            return;
        *colon = '\0';
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<uint16_t>(std::atoi(colon + 1)));
        if (inet_pton(AF_INET, line, &addr.sin_addr) != 1)
            return;
        const int sock = socket(AF_INET, SOCK_STREAM, 0);
        if (sock < 0)
            return;
        if (connect(sock, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0)
        {
            close(sock);
            return;
        }
        std::fflush(stdout);
        std::fflush(stderr);
        dup2(sock, STDOUT_FILENO);
        dup2(sock, STDERR_FILENO);
        close(sock);
        std::setvbuf(stdout, nullptr, _IOLBF, 0);
        std::setvbuf(stderr, nullptr, _IONBF, 0);
        setenv("STAR_NETLOG", "1", 1);
        std::printf("[switch] log over the network to %s:%d\n", line, std::atoi(colon + 1));
    }
} // namespace

extern "C" {

// The heap, as libnx's own __libnx_initheap sets it up, but starting above any part the system still holds. The
// homebrew loader runs the next .nro in this same process, and a STAR that ended with the fast exit leaves the GPU
// service holding nv's 8 MB transfer memory in the heap (kernel view: borrowed, no access): the next STAR's malloc
// handed out that block and faulted while NVK started (the occasional crash on runs after a bench). Below the last
// such block the heap is not used (a few hundred MB of 3 GB, and only after a bench run).
extern "C" {
extern char *fake_heap_start, *fake_heap_end;
extern size_t __nx_heap_size;
size_t g_heapSkipped = 0;
size_t g_heapRecached = 0; // (earlier runs' GPU buffers, uncached mark taken off: initheap)
// The blocks inside the heap that the system still held at the start (for the log: what an earlier run left).
struct HeldBlock
{
    u64 offset, size;
    u32 type, attr, perm;
};
HeldBlock g_heldBlocks[24];
int g_heldCount = 0;

void __libnx_initheap(void)
{
    void *addr = nullptr;
    size_t size = 0;
    if (envHasHeapOverride())
    {
        addr = envGetHeapOverrideAddr();
        size = envGetHeapOverrideSize();
    }
    else
    {
        if (__nx_heap_size == 0)
        {
            u64 available = 0, used = 0;
            svcGetInfo(&available, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
            svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
            if (available > used + 0x200000)
                size = (available - used - 0x200000) & ~size_t(0x1FFFFF);
            if (size == 0)
                size = 0x2000000 * 16;
        }
        else
            size = __nx_heap_size;
        if (R_FAILED(svcSetHeapSize(&addr, size)))
            diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_HeapAllocFailed));
    }
    const u64 begin = reinterpret_cast<u64>(addr), end = begin + size;
    u64 usable = begin;
    for (u64 at = begin; at < end;)
    {
        MemoryInfo info{};
        u32 page = 0;
        if (R_FAILED(svcQueryMemory(&info, &page, at)) || info.size == 0)
            break;
        // A GPU buffer an earlier run left behind is no longer the GPU's once that run closed nv (starSwitchFastExit),
        // but its pages are still marked uncached, which is this process's own mark: taken off, the block is heap again.
        if (info.perm == Perm_Rw && info.attr == MemAttr_IsUncached &&
            R_SUCCEEDED(svcSetMemoryAttribute(reinterpret_cast<void *>(info.addr), info.size, MemAttr_IsUncached, 0)))
        {
            armDCacheFlush(reinterpret_cast<void *>(info.addr), info.size); // (no line may be left from before the mark)
            g_heapRecached += info.size;
        }
        else if (info.perm != Perm_Rw || info.attr != 0)
        {
            usable = std::min<u64>(info.addr + info.size, end);
            if (g_heldCount < 24)
                g_heldBlocks[g_heldCount++] = {info.addr - begin, info.size, info.type, info.attr, info.perm};
        }
        at = info.addr + info.size;
    }
    if (end - usable < size / 2) // (never less than half of it)
        usable = begin;
    g_heapSkipped = usable - begin;
    fake_heap_start = reinterpret_cast<char *>(usable);
    fake_heap_end = reinterpret_cast<char *>(end);
}
}

void userAppInit(void)
{
    socketInitializeDefault();
    appletSetAutoSleepDisabled(true); // (no idle sleep in play or in a remote bench: sleep ends the run)
    // The GPU driver (libnx nv) for the whole run: Vulkan starts and stops more than once while the GS opens, and when
    // the last user stopped it, nv freed its 8 MB transfer memory while the GPU service still held it (the kernel's
    // view of the block: heap, borrowed, no access); the next start's malloc handed out the same block and faulted.
    // One reference held from here keeps that block lent out once, for good.
    std::error_code error;
    fs::create_directories(kFolder, error);
    chdir(kFolder);
    takeOwnArguments();
    startNetLog();
    nvInitialize(); // (after the log: a failure here is reported)
    if (g_heapRecached)
        std::printf("[switch] heap: %zu MB an earlier run left uncached made cached again\n", g_heapRecached >> 20);
    if (g_heapSkipped)
        std::printf("[switch] heap: the first %zu MB skipped (memory an earlier run left with the system)\n",
                    g_heapSkipped >> 20);
    for (int i = 0; i < g_heldCount; ++i)
        std::printf("[switch] heap: held at +%llu KB, %llu KB, type %#x attr %#x perm %#x\n",
                    static_cast<unsigned long long>(g_heldBlocks[i].offset >> 10),
                    static_cast<unsigned long long>(g_heldBlocks[i].size >> 10), g_heldBlocks[i].type, g_heldBlocks[i].attr,
                    g_heldBlocks[i].perm);
    starProfStart(g_benchSeconds > 0);
    starProfRegisterThread(envGetMainThreadHandle());
    findDiscImage();
    defaultEnv("PS2X_CD_WARM", "0");
    defaultEnv("PS2X_GS_RENDERER", "pcsx2");
    // Mesa's shader disk cache: the second start (the cache there) crashed in malloc while NVK opened it; PCSX2
    // keeps its own pipeline cache
    defaultEnv("MESA_SHADER_CACHE_DISABLE", "true");
    // No spin before each vblank (the PC's way to a precise deadline): on three cores the yield loop costs the game
    // threads time. And, while the port is timed, the EE's sleeps per second in the log (its headroom).
    defaultEnv("PS2X_PACING_SPIN_US", "0");
    defaultEnv("PS2X_PACING_STATS", "1");
    // A late vblank may catch up 10 ms instead of 2 (EeScheduler): at stock clock one field in ~6 has a VU1 job longer
    // than a field and its vblank comes ~5 ms late; the frame's second field has the time to win that back (the game
    // runs at 30). With 2 ms the rest was lost: 28.7 -> 29.7 fps (Dec 13). With smooth motion (60) on, watch for images
    // shown twice and skipped (EeScheduler's comment); PS2X_MTVU_CATCHUP_MS=2 is the old way.
    // 16 (the clamp) since Dec 14: in the boat scene the field-1 vblank waits for a ~28 ms VU1 job and comes ~14 ms
    // late; with 10 the second field came 6.7 ms after it (38 ms frames), with 16 it keeps its deadline (33.3 ms):
    // boat bench 27.95 -> 29.8 fps. At 30 fps the late field only shows the old image again.
    defaultEnv("PS2X_MTVU_CATCHUP_MS", "16");
    // Shadow volume triangles grouped by context, one draw per group instead of one per face (ps2_async_vif.cpp,
    // Dec 16): hallway with eight creatures 2,500 -> ~365 draws a frame, GS thread 94% -> 43%, 13 -> 17 fps.
    // PS2X_GIF_VOLUME_BATCH=0 = as before.
    defaultEnv("PS2X_GIF_VOLUME_BATCH", "1");
    // The VU1 thread ahead of the others (priority 0x2C; libnx's default 0x3B, lower runs first), on any core: the
    // game waits for VU1's job at every vblank (sceGsSyncPath) and in the boat scene that job is the frame's limit;
    // with five busy threads on three cores it lost its core to the others now and then. Boat bench 25.9 -> 27.0 fps
    // (Dec 14). STAR_CORES set by hand replaces this.
    defaultEnv("STAR_CORES", "VUThread=-1:0x2C");
    // The movies' video decoded natively with libmpeg2 (star/native_mpeg.cpp): the intro movie went from 16 to 60 fields a
    // second (EE ~55% busy instead of 97%), whole movie and the change to the title screen fine (Dec 14).
    // STAR_NATIVE_MPEG=0: the game's own decoder on the emulated IPU.
    defaultEnv("STAR_NATIVE_MPEG", "1");
    std::printf("[switch] STAR on Horizon: folder %s, disc image %s\n", kFolder,
                std::getenv("STAR_ISO") ? std::getenv("STAR_ISO") : "(none: put a .chd or .iso next to STAR.nro)");
    // (the bench thread starts with the game's window, starSwitchWindowUp: this runs before the C++ constructors)
    if (!g_returnTo.empty())
        envSetNextLoad(g_returnTo.c_str(), g_returnTo.c_str()); // whatever way STAR ends, the loader comes back
}

// raylib_nx.cpp's InitWindow, inside main(): the program is fully up (userAppInit comes before the constructors).
void starSwitchWindowUp(void)
{
    static bool started = false;
    if (g_benchSeconds > 0 && !started)
    {
        started = true;
        std::thread(benchMain).detach();
    }
}

// A bench run's end, on the main thread (raylib_nx.cpp's WindowShouldClose): the program goes straight back to the
// homebrew loader. An ordinary exit destroys the globals while the runtime's threads (VU1, GS, IOP, audio, vblank)
// still run, and the loader runs the next .nro in this same process with them: the system closed the software at
// the end of every bench run. Here the profiler's sampler stops (it would let paused threads go), every other thread
// is paused for good, their stacks unmapped, and libnx's exit runs without the destructors (raylib_nx.cpp closes the
// audio thread first). The paused threads' kernel objects stay until the loader is quit: a few per run.
extern "C" void __libnx_exit(int rc) __attribute__((noreturn));
extern "C" void nouveau_horizon_runtime_shutdown(void (*step)(const char *what)); // the NVK SDK (libvulkan.a)
// nv's exit waits, with no limit, for the GPU service to give back nv's transfer memory (libnx _nvCleanup). At the fast
// exit that wait is capped at 1.5 s: a block not given back is skipped by the next run's heap (initheap), a hang is not.
static volatile bool g_exitNvNoWait = false;
static volatile int g_exitNvTmem = 0; // (1 given back, 2 not given back in time)
extern "C" Result __real_tmemWaitForPermission(TransferMemory *t, Permission perm);
extern "C" Result __wrap_tmemWaitForPermission(TransferMemory *t, Permission perm)
{
    if (!g_exitNvNoWait)
        return __real_tmemWaitForPermission(t, perm);
    for (int i = 0; i < 150; ++i)
    {
        MemoryInfo info{};
        u32 page = 0;
        if (R_FAILED(svcQueryMemory(&info, &page, reinterpret_cast<u64>(t->src_addr))) || (info.perm & perm) == perm)
        {
            g_exitNvTmem = 1;
            return 0;
        }
        svcSleepThread(10'000'000);
    }
    g_exitNvTmem = 2;
    return 0;
}

// The other wait in nv's exit: libnx's serviceClose sends the service a close request and waits for its answer, and a
// GPU service still busy with this process's work did not answer (the exit stopped there once, 2026-12-15). From the
// exit's closing thread close requests are not sent: the handle is closed right after, which tells the service all
// the same, without a wait.
static volatile Handle g_exitCloserThread = INVALID_HANDLE;
// And the last: tmemClose hands nv's 8 MB back to malloc, whose lock a paused thread may hold (the exit stopped there
// too). From the closing thread only the handle is closed; the memory goes with the process's heap.
extern "C" Result __real_tmemClose(TransferMemory *t);
extern "C" Result __wrap_tmemClose(TransferMemory *t)
{
    if (g_exitNvNoWait && g_exitCloserThread == threadGetCurHandle())
        return tmemCloseHandle(t);
    return __real_tmemClose(t);
}
extern "C" Result __real_svcSendSyncRequest(Handle session);
extern "C" Result __wrap_svcSendSyncRequest(Handle session)
{
    if (g_exitNvNoWait && g_exitCloserThread == threadGetCurHandle() && *static_cast<const u16 *>(armGetTls()) == 2)
        return 0; // (2: the close request's type, in the message's first half-word)
    return __real_svcSendSyncRequest(session);
}

void starSwitchFastExit(void)
{
    starProfStop();
    std::fflush(nullptr); // (nothing that may take a lock after the pause: another thread may have held it)
    const Handle self = threadGetCurHandle();
    mutexLock(&g_threadsLock);
    for (int i = 0; i < g_threadCount; ++i)
        if (g_threads[i].handle != self)
            svcSetThreadActivity(g_threads[i].handle, ThreadActivity_Paused);
    // Each libnx thread's stack is heap memory mapped to a second address, and the mapping locks those heap pages.
    // The loader gets the same heap back and loads the next .nro into it: with the stacks still mapped, the system
    // closed the software at the end of the run. The paused threads never run again, so their stacks go.
    for (int i = 0; i < g_threadCount; ++i)
    {
        const ThreadRecord &t = g_threads[i];
        if (t.handle == self || !t.stackMirror)
            continue;
        MemoryInfo info{};
        u32 page = 0;
        if (R_SUCCEEDED(svcQueryMemory(&info, &page, reinterpret_cast<u64>(t.stackMirror))) &&
            info.addr == reinterpret_cast<u64>(t.stackMirror))
            svcUnmapMemory(t.stackMirror, t.stackMem, info.size);
    }
    // The GPU driver lets go of this run's buffers, so the loader's next run gets the heap back (2026-12-15: before,
    // every buffer stayed with the GPU service, 635 MB more each run, and the fourth run after a loader reset crashed).
    // NVK's nouveau_horizon_runtime_shutdown first (address spaces, buffer maps and handles, the gpu/map/fence
    // sessions; no locks, the other threads are paused), then the display and nv itself below. What is left after
    // that is the buffers' uncached mark, this process's own, which the next run's initheap takes off.
    // STAR_EXIT_GPU=0: none of it (as before).
    static const bool releaseGpu = [] { const char *v = std::getenv("STAR_EXIT_GPU"); return !(v && *v == '0'); }();
    if (releaseGpu)
    {
        nouveau_horizon_runtime_shutdown([](const char *what) {
            std::printf("[switch] exit: GPU %s\n", what);
            std::fflush(stdout);
        });
        // That leaves the GPU service holding this process's client, every buffer of it, for as long as the compositor
        // holds one of the swapchain's images (still queued on the window) or nv's sessions are open. So: the window's
        // buffers go back first, then nvExit closes both of libnx's nv sessions (the second is a clone libnx keeps to
        // itself). nv counts its users and closes on the last nvExit: userAppInit holds one, the GPU driver another
        // (its shutdown leaves its own to us), so it is called until closed; calls past the last do nothing. nvExit
        // then waits for the service to give back nv's transfer memory, with no limit: capped at the exit
        // (g_exitNvNoWait, __wrap_tmemWaitForPermission). All of it on a thread of its own (a stack of its own:
        // malloc's lock may be held by a paused thread), left paused after 4 s; the exit goes on either way.
        g_exitNvNoWait = true;
        // The window's lock may be held by a paused thread (the GS thread inside a present: the release waited on it
        // for good, and so did __libnx_exit after it). Paused threads never run again, so whatever they hold is free.
        __atomic_store_n(&nwindowGetDefault()->mutex, 0u, __ATOMIC_RELEASE);
        alignas(0x1000) static char nvExitStack[0x10000];
        static Thread nvExitThread;
        static volatile int nvExitStage = 0;
        static Result displayResult = 0;
        if (R_SUCCEEDED(threadCreate(&nvExitThread, [](void *) {
                g_exitCloserThread = threadGetCurHandle();
                nvExitStage = 1;
                displayResult = nwindowReleaseBuffers(nwindowGetDefault());
                nvExitStage = 2;
                for (int i = 0; i < 4; ++i)
                {
                    nvExit();
                    nvExitStage = 3 + i;
                }
            }, nullptr, nvExitStack, sizeof(nvExitStack), 0x2C, -2)) &&
            R_SUCCEEDED(threadStart(&nvExitThread)))
        {
            std::printf("[switch] exit: closing thread started\n");
            std::fflush(stdout);
            // (each stage as it passes: a log that stops shows where)
            bool done = false;
            for (int waited = 0, shown = 0; !done && waited < 16; ++waited)
            {
                done = R_SUCCEEDED(waitSingleHandle(nvExitThread.handle, 250'000'000ull));
                for (const int stage = nvExitStage; shown < stage; ++shown)
                {
                    std::printf("[switch] exit: stage %d passed\n", shown + 1);
                    std::fflush(stdout);
                }
            }
            std::printf("[switch] exit: display %s (%#x), GPU sessions %s%s\n", nvExitStage >= 2 ? "released" : "STUCK",
                        displayResult, done ? "closed" : "still closing after 4 s (left paused)",
                        g_exitNvTmem == 2 ? ", nv transfer memory not given back" : g_exitNvTmem == 1 ? ", nv transfer memory given back" : ", nv not closed yet");
            std::fflush(stdout);
            if (done)
                threadClose(&nvExitThread);
            else
            {
                svcSetThreadActivity(nvExitThread.handle, ThreadActivity_Paused);
                svcUnmapMemory(nvExitThread.stack_mirror, nvExitThread.stack_mem, nvExitThread.stack_sz);
            }
        }
    }
    __libnx_exit(0);
}

// ThreadNaming::SetCurrentThreadName (runtime/ps2xRuntime/include/ThreadNaming.h) and the IOP worker, on the thread
// that names itself: the profiler shows the name, and STAR_CORES places the thread, e.g.
//   STAR_CORES=GameThread=0,VUThread=1:40,IOPThread=2    (name=core[:priority]; core -1 = any of the three)
// Unlisted threads stay as libnx creates them (any of cores 0-2, priority 0x3B; lower numbers run first).
void starSwitchThreadNamed(const char *name)
{
    const Handle self = threadGetCurHandle();
    starProfNameThread(self, name);
    const char *spec = std::getenv("STAR_CORES");
    if (!spec)
        return;
    const std::string all = spec;
    const std::string key = std::string(name) + "=";
    for (size_t at = 0; at < all.size();)
    {
        size_t end = all.find(',', at);
        if (end == std::string::npos)
            end = all.size();
        const std::string item = all.substr(at, end - at);
        at = end + 1;
        if (item.rfind(key, 0) != 0)
            continue;
        const int core = std::atoi(item.c_str() + key.size());
        const size_t colon = item.find(':');
        Result rc = core >= 0 && core <= 2 ? svcSetThreadCoreMask(self, core, 1u << core) : svcSetThreadCoreMask(self, -1, 7u);
        if (colon != std::string::npos && R_SUCCEEDED(rc))
            rc = svcSetThreadPriority(self, static_cast<u32>(std::strtol(item.c_str() + colon + 1, nullptr, 0)));
        std::printf("[switch] thread %s: core %d%s%s\n", name, core, colon != std::string::npos ? ", priority " : "",
                    colon != std::string::npos ? item.c_str() + colon + 1 : "");
        if (R_FAILED(rc))
            std::printf("[switch] (could not place it: %#x)\n", rc);
        return;
    }
}

void userAppExit(void)
{
    starProfStop();
    std::fflush(nullptr);
    socketExit();
}

struct __pthread_t;

// libnx has no thread detach (newlib.c: "Unsupported"), so pthread_detach fails and std::thread::detach() throws:
// std::terminate, and the system closes the software (the first remote bench runs; the runtime detaches threads too:
// the vblank thread, the disc image reader, the pnach loader). Detached means only that nobody joins the thread; its
// stack and handle stay until the program ends, which for the few long-lived threads STAR detaches costs nothing.
int __syscall_thread_detach(struct __pthread_t *)
{
    return 0;
}

int __real___syscall_thread_create(struct __pthread_t **thread, void *(*func)(void *), void *arg, void *stack_addr,
                                   size_t stack_size);
int __wrap___syscall_thread_create(struct __pthread_t **thread, void *(*func)(void *), void *arg, void *stack_addr,
                                   size_t stack_size)
{
    if (!stack_addr && stack_size < kMinThreadStack)
        stack_size = kMinThreadStack;
    const int result = __real___syscall_thread_create(thread, func, arg, stack_addr, stack_size);
    if (result == 0 && thread && *thread)
    {
        Thread *t = reinterpret_cast<Thread *>(*thread); // (libnx: Thread is __pthread_t's first member)
        starProfRegisterThread(t->handle);
        mutexLock(&g_threadsLock);
        if (g_threadCount < 256)
            g_threads[g_threadCount++] = {t->handle, t->stack_mem, t->stack_mirror};
        mutexUnlock(&g_threadsLock);
    }
    return result;
}

} // extern "C"
