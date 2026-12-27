#include "Internal.h"
#include "cuboid/Path.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#ifndef _WIN32
#include <cerrno>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#ifdef __APPLE__
#include <crt_externs.h>
#else
extern char** environ;
#endif
#endif
namespace cuboid::dee {
bool Output::feed(const char* data, size_t size) {
    bool moved = false;
    for (size_t i = 0; i < size; ++i) {
        if (data[i] == '\r' || data[i] == '\n') { moved |= endLine(); continue; }
        line_ += data[i];
        // A progress line has no terminator until the next one replaces it.
        if (data[i] == '%' && line_[0] == '[') moved |= endLine();
    }
    return moved;
}

bool Output::endLine() {
    std::string l;
    l.swap(line_);
    int a = 0, b = 0;
    if (auto bar = l.find("] "); !l.empty() && l.back() == '%' && bar != l.npos && std::sscanf(l.c_str() + bar, "] %d %%", &a) == 1) {
        const double f = (step_ - 1 + std::clamp(a, 0, 100) / 100.0) / steps_;
        if (f <= fraction) return false;
        fraction = f;
        return true;
    }
    // Drop "[2026-12-27 19:35:39.200] ".
    if (l.size() > 26 && l[0] == '[' && l[24] == ']') l.erase(0, 26);
    if (l.find_first_not_of(" -") == l.npos) return false;
    if (std::sscanf(l.c_str(), "Exit code: %d", &a) == 1) { reportedExit = a; return false; }
    if (std::sscanf(l.c_str(), "Step %d/%d", &a, &b) == 2 && a >= 1 && a <= b) { step_ = a; steps_ = b; }
    constexpr const char* kShimError = "dee_shim ERROR: ";
    if (l.rfind(kShimError, 0) == 0) l = "ERROR: dee_shim: " + l.substr(std::strlen(kShimError));
    if (l.rfind("WARNING: ", 0) == 0) {
        l.erase(0, 9);
        if (warnings.size() < 10 && std::find(warnings.begin(), warnings.end(), l) == warnings.end()) warnings.push_back(l);
        return false;
    }
    if (l.rfind("ERROR: ", 0) == 0) {
        l.erase(0, 7);
        // Every error is printed again in the closing summary.
        if (errors_.size() < 20 && std::find(errors_.begin(), errors_.end(), l) == errors_.end()) errors_.push_back(l);
        return false;
    }
    if (l.rfind("Execution time:", 0) != 0) {
        tail_.push_back(l);
        if (tail_.size() > 5) tail_.erase(tail_.begin());
    }
    return false;
}

std::string Output::errors() const {
    std::string s;
    for (auto& l : errors_.empty() ? tail_ : errors_) s += "\n" + l;
    return s;
}

#ifndef _WIN32 // ProcessWin.cpp has the other one
namespace {
struct Fd {
    int fd = -1;
    ~Fd() { reset(); }
    void reset(int n = -1) { if (fd >= 0) ::close(fd); fd = n; }
};
[[noreturn]] void failErrno(const std::string& what, int e) { throw std::runtime_error(what + ": " + std::strerror(e)); }

void makePipe(Fd& r, Fd& w) {
    int p[2];
    if (::pipe(p) != 0) failErrno("pipe", errno);
    Fd a{p[0]}, b{p[1]};
    // Keep both ends off 0-2: a host without stdio could hand those out, and the child's own stdio goes there.
    r.reset(::fcntl(a.fd, F_DUPFD_CLOEXEC, 3));
    w.reset(::fcntl(b.fd, F_DUPFD_CLOEXEC, 3));
    if (r.fd < 0 || w.fd < 0) failErrno("pipe", errno);
    ::fcntl(r.fd, F_SETFL, O_NONBLOCK);
}

/// A child that leads its own process group. dee_shim runs DEE as its own child and does not pass a signal on,
/// so signals go to the group, and only an empty group counts as stopped.
struct Child {
    pid_t pid = -1, group = -1;
    int status = 0;
    bool known = false; ///< status is valid
    ~Child() { stop(); }
    /// True once the child itself is gone.
    bool reap() {
        if (pid <= 0) return true;
        const pid_t r = ::waitpid(pid, &status, WNOHANG);
        if (r == 0 || (r < 0 && errno == EINTR)) return false;
        known = r == pid; // else the host ignores SIGCHLD or reaped it
        pid = -1;
        return true;
    }
    void stop() {
        if (group <= 0) return;
        const auto gone = [this] { return reap() && ::kill(-group, 0) != 0; };
        if (!gone()) {
            ::kill(-group, SIGTERM);
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (!gone() && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        // Bounded, because in a container nobody may collect the grandchildren.
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!gone() && std::chrono::steady_clock::now() < until) {
            ::kill(-group, SIGKILL);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        group = -1;
    }
};

pid_t spawn(const std::filesystem::path& exe, const Args& args, int out) {
    std::vector<char*> argv{const_cast<char*>(exe.c_str())};
    for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t at;
    posix_spawn_file_actions_init(&fa);
    posix_spawnattr_init(&at);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, out, 1);
    posix_spawn_file_actions_adddup2(&fa, out, 2);
    // The host's blocked and ignored signals must not carry over, or SIGTERM might do nothing.
    sigset_t none, dfl;
    sigemptyset(&none);
    sigemptyset(&dfl);
    for (int s : {SIGTERM, SIGINT, SIGPIPE, SIGHUP, SIGCHLD}) sigaddset(&dfl, s);
    posix_spawnattr_setsigmask(&at, &none);
    posix_spawnattr_setsigdefault(&at, &dfl);
    short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETPGROUP; // group 0: its own
#ifdef __APPLE__
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT; // the host's own descriptors stay in the host
    char** env = *_NSGetEnviron();
#else
#if defined(__GLIBC__) && __GLIBC_PREREQ(2, 34)
    posix_spawn_file_actions_addclosefrom_np(&fa, 3);
#endif
    char** env = environ;
#endif
    posix_spawnattr_setpgroup(&at, 0);
    posix_spawnattr_setflags(&at, flags);
    pid_t pid = -1;
    const int e = ::posix_spawn(&pid, exe.c_str(), &fa, &at, argv.data(), env);
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&at);
    if (e == 0) return pid;
#ifdef __APPLE__
    if (e == EBADARCH) throw std::runtime_error("cannot run " + utf8(exe) + ": it is an Intel program and Rosetta is not installed");
#endif
    failErrno("cannot run " + utf8(exe), e);
}
}

Args runTool(const Command& command, const std::string& what, const std::function<void(double)>& progress, const std::atomic<bool>* cancel) {
    const auto checkCancel = [&] { if (cancel && cancel->load()) throw std::runtime_error(what + " cancelled"); };
    checkCancel();
    Fd r, w;
    makePipe(r, w);
    Child child;
    child.pid = child.group = spawn(command.exe, command.args, w.fd);
    w.reset();
    Output out;
    const auto drain = [&] { // true at end of file
        char buf[4096];
        for (;;) {
            const ssize_t n = ::read(r.fd, buf, sizeof buf);
            if (n > 0) { if (out.feed(buf, size_t(n)) && progress) progress(out.fraction); }
            else if (n == 0) return true;
            else if (errno != EINTR) return false;
        }
    };
    // Wait for the exit, not for end of file: another thread's fork may hold the write end open.
    for (bool eof = false;;) {
        checkCancel();
        if (eof) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        else {
            pollfd p{r.fd, POLLIN, 0};
            ::poll(&p, 1, 50);
        }
        const bool gone = child.reap(); // before draining, so nothing printed last is missed
        if (!eof) eof = drain();
        if (gone) break;
    }
    out.finish();
    checkCancel();
    if (child.known && WIFSIGNALED(child.status))
        throw std::runtime_error(what + " failed: killed by signal " + std::to_string(WTERMSIG(child.status)) + out.errors());
    const int code = child.known ? WEXITSTATUS(child.status) : out.reportedExit;
    if (code != 0) throw std::runtime_error(what + " failed (exit code " + std::to_string(code) + "):" + out.errors());
    if (progress && out.fraction < 1) progress(1);
    return out.warnings;
}
#endif
}
