// STAR's start-up on the Nintendo Switch (switch/README.md): libnx calls userAppInit() before main() and userAppExit()
// after it, so main.cpp runs as it does on the PC. Here:
//   - the program's folder is sdmc:/switch/STAR (main.cpp programDir), and the working folder too;
//   - the disc image: STAR_ISO, else the first .chd or .iso in that folder;
//   - the runtime's defaults for the Switch: no whole-image read into memory (PS2X_CD_WARM=0), the renderer
//     (PS2X_GS_RENDERER=null until PCSX2's GS runs on NVK), no spin before a vblank, pacing statistics in the log;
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

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;

void starProfRegisterThread(Handle handle); // prof_switch.cpp
void starProfStart();

namespace
{
    constexpr const char *kFolder = "sdmc:/switch/STAR";
    constexpr size_t kMinThreadStack = 16u * 1024u * 1024u;

    void defaultEnv(const char *name, const char *value) { setenv(name, value, 0); }

    void findDiscImage()
    {
        if (const char *iso = std::getenv("STAR_ISO"); iso && *iso)
            return;
        std::error_code error;
        for (const auto &entry : fs::directory_iterator(kFolder, error))
        {
            std::string ext = entry.path().extension().string();
            for (char &c : ext)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (entry.is_regular_file(error) && (ext == ".chd" || ext == ".iso"))
            {
                setenv("STAR_ISO", entry.path().string().c_str(), 1);
                return;
            }
        }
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

void userAppInit(void)
{
    socketInitializeDefault();
    std::error_code error;
    fs::create_directories(kFolder, error);
    chdir(kFolder);
    startNetLog();
    starProfStart();
    starProfRegisterThread(envGetMainThreadHandle());
    findDiscImage();
    defaultEnv("PS2X_CD_WARM", "0");
    defaultEnv("PS2X_GS_RENDERER", "null");
    // No spin before each vblank (the PC's way to a precise deadline): on three cores the yield loop costs the game
    // threads time. And, while the port is timed, the EE's sleeps per second in the log (its headroom).
    defaultEnv("PS2X_PACING_SPIN_US", "0");
    defaultEnv("PS2X_PACING_STATS", "1");
    std::printf("[switch] STAR on Horizon: folder %s, disc image %s\n", kFolder,
                std::getenv("STAR_ISO") ? std::getenv("STAR_ISO") : "(none: put a .chd or .iso next to STAR.nro)");
}

void userAppExit(void)
{
    std::fflush(nullptr);
    socketExit();
}

struct __pthread_t;
int __real___syscall_thread_create(struct __pthread_t **thread, void *(*func)(void *), void *arg, void *stack_addr,
                                   size_t stack_size);
int __wrap___syscall_thread_create(struct __pthread_t **thread, void *(*func)(void *), void *arg, void *stack_addr,
                                   size_t stack_size)
{
    if (!stack_addr && stack_size < kMinThreadStack)
        stack_size = kMinThreadStack;
    const int result = __real___syscall_thread_create(thread, func, arg, stack_addr, stack_size);
    if (result == 0 && thread && *thread)
        starProfRegisterThread(reinterpret_cast<Thread *>(*thread)->handle); // (libnx: Thread is __pthread_t's first member)
    return result;
}

} // extern "C"
