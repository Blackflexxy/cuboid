#pragma once
// What the bus tests need from the system: child processes that talk back through a pipe, and a raw look at the region.
#include "../../core/src/bus/Region.h"
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <process.h>
#include <windows.h>
#undef near
#undef far
#else
#include <csignal>
#include <fcntl.h>
#include <pwd.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
extern char** environ;
#endif
using Env = std::vector<std::pair<std::string, std::string>>;
#ifdef _WIN32
inline int processId() { return _getpid(); }
struct Child {
    HANDLE process = nullptr, out = nullptr;
    Child(const std::string& role, const std::string& session, Env env = {}, const std::string& = {}) {
        HANDLE w = nullptr;
        REQUIRE(CreatePipe(&out, &w, nullptr, 0));
        SetHandleInformation(w, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        env.push_back({"BUS_ROLE", role});
        env.push_back({"BUS_SESSION", session});
        env.push_back({"BUS_PIPE", std::to_string(reinterpret_cast<uintptr_t>(w))});
        for (auto& [k, v] : env) SetEnvironmentVariableA(k.c_str(), v.c_str());
        char self[4096];
        GetModuleFileNameA(nullptr, self, sizeof self);
        std::string line = "\"" + std::string(self) + "\" child --allow-running-no-tests";
        STARTUPINFOA si{};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi{};
        const bool ok = CreateProcessA(self, line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi);
        for (auto& e : env) SetEnvironmentVariableA(e.first.c_str(), nullptr);
        CloseHandle(w);
        REQUIRE(ok);
        CloseHandle(pi.hThread);
        process = pi.hProcess;
    }
    std::string line() { std::string s; char c; DWORD n; while (ReadFile(out, &c, 1, &n, nullptr) && n == 1 && c != '\n') s += c; return s; }
    void wait() { if (process) { WaitForSingleObject(process, INFINITE); CloseHandle(process); } process = nullptr; }
    void kill() { if (process) TerminateProcess(process, 1); wait(); }
    ~Child() { kill(); CloseHandle(out); }
};
inline void say(const std::string& s) {
    const auto l = s + "\n";
    DWORD n;
    WriteFile(reinterpret_cast<HANDLE>(uintptr_t(std::strtoull(std::getenv("BUS_PIPE"), nullptr, 10))), l.data(), DWORD(l.size()), &n, nullptr);
}
inline void stayForever() { Sleep(INFINITE); }
inline bool leftovers(const std::string& session) {
    const HANDLE h = OpenFileMappingA(FILE_MAP_READ, FALSE, cuboid::bus::shmName(session).c_str());
    if (h) CloseHandle(h);
    return h != nullptr;
}
/// The first page of a new region, made without the bus code.
struct RawRegion {
    HANDLE h; cuboid::bus::Header* header;
    explicit RawRegion(const std::string& name) : h(CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 65536, name.c_str())),
        header(static_cast<cuboid::bus::Header*>(MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, cuboid::bus::kPage))) { REQUIRE(header); }
    /// Its owner is gone. On POSIX the name stays behind.
    void abandon() { if (header) { UnmapViewOfFile(header); CloseHandle(h); } header = nullptr; }
    void unlink() { abandon(); }
    ~RawRegion() { abandon(); }
};
#else
inline int processId() { return getpid(); }
struct Child {
    pid_t pid = -1;
    int out = -1;
    Child(const std::string& role, const std::string& session, Env env = {}, const std::string& profile = {}) {
        char self[4096] = {};
#ifdef __APPLE__
        uint32_t size = sizeof self;
        _NSGetExecutablePath(self, &size);
#else
        REQUIRE(readlink("/proc/self/exe", self, sizeof self - 1) > 0);
#endif
        std::vector<std::string> args{self, "child", "--allow-running-no-tests"};
        if (!profile.empty()) args.insert(args.begin(), {"/usr/bin/sandbox-exec", "-p", profile});
        env.push_back({"BUS_ROLE", role});
        env.push_back({"BUS_SESSION", session});
        std::vector<std::string> envs;
        for (auto** e = environ; *e; ++e) envs.push_back(*e);
        for (auto& [k, v] : env) { std::erase_if(envs, [&](auto& e) { return e.starts_with(k + "="); }); envs.push_back(k + "=" + v); }
        auto raw = [](std::vector<std::string>& v) { std::vector<char*> p; for (auto& s : v) p.push_back(s.data()); p.push_back(nullptr); return p; };
        int fds[2];
        REQUIRE(pipe(fds) == 0);
        for (int& fd : fds) { const int high = fcntl(fd, F_DUPFD_CLOEXEC, 10); close(fd); fd = high; }
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_adddup2(&fa, fds[1], 3);
        posix_spawnattr_t at;
        posix_spawnattr_init(&at);
#ifdef __APPLE__
        posix_spawnattr_setflags(&at, POSIX_SPAWN_CLOEXEC_DEFAULT);
        for (int fd : {0, 1, 2}) posix_spawn_file_actions_addinherit_np(&fa, fd);
#endif
        auto a = raw(args), e = raw(envs);
        REQUIRE(posix_spawn(&pid, a[0], &fa, &at, a.data(), e.data()) == 0);
        close(fds[1]);
        out = fds[0];
    }
    std::string line() { std::string s; char c; while (::read(out, &c, 1) == 1 && c != '\n') s += c; return s; }
    void wait() { if (pid > 0) waitpid(pid, nullptr, 0); pid = -1; }
    void kill() { if (pid > 0) ::kill(pid, SIGKILL); wait(); }
    ~Child() { kill(); close(out); }
};
inline void say(const std::string& s) { const auto l = s + "\n"; (void) !::write(3, l.data(), l.size()); }
inline void stayForever() { pause(); }
inline std::string filePath(const std::string& session) {
#ifdef __APPLE__
    const char* sub = "/Library/Caches";
#else
    const char* sub = "/.cache";
#endif
    return std::string(getpwuid(geteuid())->pw_dir) + sub + "/cuboid-" + std::to_string(geteuid()) + "/" + cuboid::bus::shmName(session).substr(8) + ".bus";
}
inline bool leftovers(const std::string& session) {
    const int fd = shm_open(cuboid::bus::shmName(session).c_str(), O_RDWR, 0);
    if (fd >= 0) close(fd);
    return fd >= 0 || access(filePath(session).c_str(), F_OK) == 0;
}
struct RawRegion {
    std::string name; cuboid::bus::Header* header = nullptr;
    explicit RawRegion(const std::string& n) : name(n) {
        const int fd = shm_open(name.c_str(), O_RDWR | O_CREAT, 0600);
        REQUIRE(fd >= 0);
        REQUIRE(ftruncate(fd, 65536) == 0);
        header = static_cast<cuboid::bus::Header*>(mmap(nullptr, cuboid::bus::kPage, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
        close(fd);
    }
    void abandon() { if (header) munmap(header, cuboid::bus::kPage); header = nullptr; }
    void unlink() { abandon(); shm_unlink(name.c_str()); }
    ~RawRegion() { abandon(); }
};
#endif
