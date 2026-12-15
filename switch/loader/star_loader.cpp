// star-loader.nro: runs STAR builds sent over the network, one after another, without anyone at the Switch
// (switch/README.md, "Remote test runs"). Start it once from the homebrew menu in full-RAM mode (hold R on a game);
// it waits on TCP port 28771 for:
//
//   STARRUN <nro bytes> <symbol bytes> [arguments for STAR...]\n   then the .nro, then prof_syms.txt
//   (0 bytes: keep the file already there)
//
// It writes them to sdmc:/switch/STAR/STAR.nro and prof_syms.txt (the profiler's names for that build) and has the homebrew loader start it next (envSetNextLoad) with the
// arguments and "--return <this loader>", so that STAR, when it ends, starts this loader again. B quits.
//
//   STARFILE <bytes> <path under sdmc:/switch/>\n   then the file's bytes
//
// writes that file (folders made as needed; this loader's own .nro too: it takes effect at its next start), replies
// OK and goes on waiting: PCSX2's resources/, settings, new loaders, without anyone at the Switch.
//
//   STARGET <path under sdmc:/switch/>\n    replies "SIZE <bytes>\n" and the file's bytes (or "ERR\n")
//   STARLIST <folder under sdmc:/switch/>\n replies a line "<bytes> <name>" per entry ("-1 <name>" for a folder),
//                                          then "END\n"
//
// (2026-12-15: save states, recorded pictures and logs back from the Switch, for tests on the PC)

#include <switch.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <fcntl.h>
#include <unistd.h>

#include <sys/stat.h>
#include <dirent.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace
{
    constexpr int kPort = 28771;
    constexpr const char *kStar = "sdmc:/switch/STAR/STAR.nro";
    constexpr const char *kSyms = "sdmc:/switch/STAR/prof_syms.txt";

    bool readLine(int sock, std::string &line)
    {
        line.clear();
        char c = 0;
        while (line.size() < 4096)
        {
            if (recv(sock, &c, 1, 0) != 1)
                return false;
            if (c == '\n')
                return true;
            line.push_back(c);
        }
        return false;
    }

    // <bytes> bytes from the connection into <path> (through a .part file, so a broken transfer leaves the old one).
    bool receiveFile(int client, const char *path, unsigned long long bytes)
    {
        if (bytes == 0)
            return true;
        std::printf("receiving %s, %llu bytes...\n", path, bytes);
        consoleUpdate(nullptr);
        const std::string temp = std::string(path) + ".part";
        FILE *f = std::fopen(temp.c_str(), "wb");
        if (!f)
        {
            std::printf("cannot write %s\n", temp.c_str());
            return false;
        }
        static char buffer[256 * 1024];
        unsigned long long got = 0;
        while (got < bytes)
        {
            const size_t want = static_cast<size_t>(std::min<unsigned long long>(sizeof(buffer), bytes - got));
            const ssize_t n = recv(client, buffer, want, 0);
            if (n <= 0)
                break;
            std::fwrite(buffer, 1, static_cast<size_t>(n), f);
            got += static_cast<unsigned long long>(n);
        }
        std::fclose(f);
        if (got != bytes)
        {
            std::printf("connection lost after %llu bytes\n", got);
            std::remove(temp.c_str());
            return false;
        }
        std::remove(path);
        std::rename(temp.c_str(), path);
        return true;
    }

    // Every folder of <path> (a file's path) made.
    void makeFolders(const std::string &path)
    {
        for (size_t at = path.find('/', std::strlen("sdmc:/")); at != std::string::npos; at = path.find('/', at + 1))
            mkdir(path.substr(0, at).c_str(), 0777);
    }

    bool sendAll(int sock, const char *data, size_t size)
    {
        while (size > 0)
        {
            const ssize_t n = send(sock, data, size, 0);
            if (n <= 0)
                return false;
            data += n;
            size -= static_cast<size_t>(n);
        }
        return true;
    }

    // A path under sdmc:/switch/ from a request's rest (no absolute paths, no "..").
    bool underSwitch(std::string relative, std::string &path)
    {
        while (!relative.empty() && relative.front() == ' ')
            relative.erase(relative.begin());
        while (!relative.empty() && (relative.back() == '\r' || relative.back() == ' '))
            relative.pop_back();
        if (relative.empty() || relative.front() == '/' || relative.find("..") != std::string::npos)
            return false;
        path = "sdmc:/switch/" + relative;
        return true;
    }

    void sendFile(int client, const std::string &path)
    {
        FILE *f = std::fopen(path.c_str(), "rb");
        struct stat st{};
        if (!f || stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode))
        {
            if (f)
                std::fclose(f);
            sendAll(client, "ERR\n", 4);
            std::printf("cannot read %s\n", path.c_str());
            return;
        }
        const std::string head = "SIZE " + std::to_string(static_cast<unsigned long long>(st.st_size)) + "\n";
        sendAll(client, head.data(), head.size());
        std::printf("sending %s, %llu bytes...\n", path.c_str(), static_cast<unsigned long long>(st.st_size));
        consoleUpdate(nullptr);
        static char buffer[256 * 1024];
        size_t n = 0;
        while ((n = std::fread(buffer, 1, sizeof(buffer), f)) > 0)
            if (!sendAll(client, buffer, n))
                break;
        std::fclose(f);
    }

    void sendList(int client, const std::string &folder)
    {
        std::string out;
        if (DIR *dir = opendir(folder.c_str()))
        {
            while (const dirent *entry = readdir(dir))
            {
                const std::string name = entry->d_name;
                if (name == "." || name == "..")
                    continue;
                struct stat st{};
                const bool ok = stat((folder + "/" + name).c_str(), &st) == 0;
                const long long size = ok && S_ISDIR(st.st_mode) ? -1 : ok ? static_cast<long long>(st.st_size) : -2;
                out += std::to_string(size) + " " + name + "\n";
            }
            closedir(dir);
        }
        out += "END\n";
        sendAll(client, out.data(), out.size());
    }

    // One request: true = STAR is set to start next (leave the loader).
    bool serve(int client, const char *self)
    {
        std::string line;
        if (!readLine(client, line))
            return false;
        if (line.rfind("STARGET ", 0) == 0 || line.rfind("STARLIST ", 0) == 0)
        {
            const bool list = line.rfind("STARLIST ", 0) == 0;
            std::string path;
            if (!underSwitch(line.substr(list ? 9 : 8), path))
                sendAll(client, "ERR\n", 4);
            else if (list)
                sendList(client, path);
            else
                sendFile(client, path);
            consoleUpdate(nullptr);
            return false;
        }
        if (line.rfind("STARFILE ", 0) == 0)
        {
            char *rest = nullptr;
            const unsigned long long bytes = std::strtoull(line.c_str() + 9, &rest, 10);
            std::string relative = rest ? rest : "";
            while (!relative.empty() && relative.front() == ' ')
                relative.erase(relative.begin());
            if (relative.empty() || relative.front() == '/' || relative.find("..") != std::string::npos)
            {
                std::printf("bad file path\n");
                return false;
            }
            const std::string path = "sdmc:/switch/" + relative;
            makeFolders(path);
            if (bytes == 0)
            {
                FILE *f = std::fopen(path.c_str(), "wb"); // (an empty file)
                if (f)
                    std::fclose(f);
            }
            if (receiveFile(client, path.c_str(), bytes))
                send(client, "OK\n", 3, 0);
            consoleUpdate(nullptr);
            return false;
        }
        if (line.rfind("STARRUN ", 0) != 0)
        {
            std::printf("bad request\n");
            return false;
        }
        char *rest = nullptr;
        const unsigned long long nroBytes = std::strtoull(line.c_str() + 8, &rest, 10);
        const unsigned long long symBytes = std::strtoull(rest, &rest, 10);
        std::string args = rest ? rest : "";
        while (!args.empty() && args.front() == ' ')
            args.erase(args.begin());
        if (!receiveFile(client, kStar, nroBytes) || !receiveFile(client, kSyms, symBytes))
            return false;
        const std::string argv = std::string(kStar) + (args.empty() ? "" : " " + args) + " --return " + self;
        if (R_FAILED(envSetNextLoad(kStar, argv.c_str())))
        {
            std::printf("envSetNextLoad failed\n");
            return false;
        }
        send(client, "OK\n", 3, 0);
        std::printf("starting: %s\n", argv.c_str());
        consoleUpdate(nullptr);
        return true;
    }
}

int main(int argc, char **argv)
{
    consoleInit(nullptr);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    socketInitializeDefault();
    appletSetAutoSleepDisabled(true); // (runs unattended: no idle sleep while it waits; the power button still works)

    // (sent as a build itself, to update an older loader, it runs from STAR's path: STAR returns to the installed one)
    const char *self = argc > 0 && argv[0] && std::strcmp(argv[0], kStar) != 0 ? argv[0] : "sdmc:/switch/star-loader.nro";
    u32 ip = gethostid();
    std::printf("STAR loader: waiting for a build on %u.%u.%u.%u:%d\n", ip & 0xFF, (ip >> 8) & 0xFF, (ip >> 16) & 0xFF,
                ip >> 24, kPort);
    if (!envHasNextLoad())
        std::printf("(started without the homebrew loader: it cannot start STAR)\n");
    AppletType type = appletGetAppletType();
    if (type != AppletType_Application && type != AppletType_SystemApplication)
        std::printf("NOT in full-RAM mode: start it holding R on a game\n");
    std::printf("B = quit\n\n");

    const int server = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(kPort);
    addr.sin_addr.s_addr = INADDR_ANY;
    const int yes = 1;
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    if (bind(server, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || listen(server, 1) != 0)
        std::printf("cannot listen on port %d\n", kPort);
    fcntl(server, F_SETFL, O_NONBLOCK);

    bool leave = false;
    while (appletMainLoop() && !leave)
    {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_B)
            break;
        sockaddr_in from{};
        socklen_t len = sizeof(from);
        const int client = accept(server, reinterpret_cast<sockaddr *>(&from), &len);
        if (client >= 0)
        {
            int flags = fcntl(client, F_GETFL, 0);
            fcntl(client, F_SETFL, flags & ~O_NONBLOCK);
            std::printf("connection from %s\n", inet_ntoa(from.sin_addr));
            leave = serve(client, self);
            close(client);
        }
        consoleUpdate(nullptr);
        svcSleepThread(50'000'000);
    }
    close(server);
    socketExit();
    consoleExit(nullptr);
    return 0;
}
