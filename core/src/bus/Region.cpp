#include "Region.h"
#ifndef _WIN32
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <pwd.h>
#include <random>
#include <sys/mman.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/sysctl.h>
#endif
namespace cuboid::bus {
namespace {
constexpr uint64_t kGone = ~0ull;
uint64_t fnv(const std::string& s) {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
    return h;
}
/// 24-bit tag of the start time; 0 = unknown (a sandbox may refuse), 1 << 24 = exited.
uint64_t startTag(pid_t pid) noexcept {
#ifdef __APPLE__
    kinfo_proc p{};
    size_t len = sizeof p;
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
    if (sysctl(mib, 4, &p, &len, nullptr, 0) != 0 || len < sizeof p || p.kp_proc.p_pid != pid) return 0;
    if (p.kp_proc.p_stat == SZOMB) return 1u << 24;
    uint64_t h = uint64_t(p.kp_proc.p_starttime.tv_sec) * 1000000u + uint64_t(p.kp_proc.p_starttime.tv_usec);
    h = (h * 0x9E3779B97F4A7C15ull) >> 40;
    return h ? h : 1;
#else
    (void) pid;
    return 0;
#endif
}
struct Fd {
    int fd = -1;
    ~Fd() { if (fd >= 0) ::close(fd); }
};
int openName(Backend b, const std::string& name, bool create) {
    const int flags = O_RDWR | (create ? O_CREAT : 0);
    return b == Backend::Shm ? ::shm_open(name.c_str(), flags, 0600)
                             : ::open(name.c_str(), flags | O_NOFOLLOW | O_CLOEXEC, 0600);
}
bool anyLiveMember(Header& h) {
    bool live = false;
    for (auto& m : h.members) {
        auto id = m.load();
        if (!id) continue;
        if (isAlive(id)) live = true;
        else m.compare_exchange_strong(id, 0);
    }
    return live;
}
bool nameStillMeans(Backend b, const std::string& name, uint64_t uid) {
    Fd f{openName(b, name, false)};
    struct stat st{};
    if (f.fd < 0 || fstat(f.fd, &st) != 0 || st.st_size < off_t(kPage)) return false;
    void* p = mmap(nullptr, kPage, PROT_READ, MAP_SHARED, f.fd, 0);
    if (p == MAP_FAILED) return false;
    const bool same = static_cast<Header*>(p)->uid.load() == uid;
    munmap(p, kPage);
    return same;
}
/// Removes the name if nobody uses the region. Joiners register first and look at `closing` second,
/// we set `closing` first and look at the members second, so nobody is left on a nameless region.
void retireIfUnused(Backend b, const std::string& name, Header& h) {
    const auto me = selfId();
    for (int i = 0; i < 300; ++i) {
        auto c = h.closing.load();
        if (c == kGone) return;
        if ((c == 0 || !isAlive(c)) && h.closing.compare_exchange_strong(c, me)) {
            if (anyLiveMember(h)) { h.closing.store(0); return; }
            if (nameStillMeans(b, name, h.uid.load())) b == Backend::Shm ? ::shm_unlink(name.c_str()) : ::unlink(name.c_str());
            h.closing.store(kGone);
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
std::string sys(const char* what) { return std::string(what) + ": " + std::strerror(errno); }
/// The first directory we may write to. The real home, not $HOME, which a sandbox may redirect.
std::string fileDirectory(std::string& why) {
    std::string bases[2];
    char buf[4096];
    passwd pw{}, *res = nullptr;
    if (getpwuid_r(geteuid(), &pw, buf, sizeof buf, &res) == 0 && res && res->pw_dir) bases[0] = res->pw_dir;
    else if (auto* home = std::getenv("HOME")) bases[0] = home;
#ifdef __APPLE__
    if (!bases[0].empty()) bases[0] += "/Library/Caches";
    if (const auto n = confstr(_CS_DARWIN_USER_TEMP_DIR, buf, sizeof buf); n > 0 && n <= sizeof buf) bases[1] = buf;
#else
    bases[1] = "/tmp";
#endif
    for (auto& base : bases) {
        if (base.empty()) continue;
        const auto dir = base + "/cuboid-" + std::to_string(geteuid());
        struct stat st{};
        if (::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) { why = sys(dir.c_str()); continue; }
        if (::lstat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid()) { why = dir + " is not ours"; continue; }
        if (::access(dir.c_str(), R_OK | W_OK | X_OK) != 0) { why = sys(dir.c_str()); continue; }
        return dir;
    }
    if (why.empty()) why = "no usable directory";
    return {};
}
}
uint64_t selfId() noexcept {
    // Not cached: the pid changes after fork().
    const auto pid = ::getpid();
    return uint64_t(pid & 0xffffff) << 40 | (startTag(pid) & 0xffffff) << 16;
}
bool isAlive(uint64_t id) noexcept {
    const auto pid = pid_t(id >> 40);
    const uint64_t tag = id >> 16 & 0xffffff;
    if (pid <= 0) return false;
    if (::kill(pid, 0) != 0 && errno == ESRCH) return false;
    const auto now = startTag(pid);
    return now >> 24 ? false : !now || !tag || now == tag;
}
std::shared_ptr<Region> Region::open(Backend b, const std::string& name, std::string& why, bool& fatal) {
    fatal = false;
    for (int attempt = 0; attempt < 1000; ++attempt) {
        if (attempt) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        Fd f{openName(b, name, true)};
        if (f.fd < 0) { why = sys(b == Backend::Shm ? "shm_open" : "open"); return nullptr; }
        struct stat st{};
        if (fstat(f.fd, &st) != 0) { why = sys("fstat"); return nullptr; }
        if (st.st_uid != geteuid()) { why = "it belongs to another user"; return nullptr; }
        if (st.st_size == 0) {
            // macOS sizes a shm object once only: if someone else was first this fails, and that is fine.
            const int rc = ftruncate(f.fd, off_t(sizeof(Layout)));
            const auto e = errno;
            if (fstat(f.fd, &st) != 0 || st.st_size == 0) {
                errno = rc ? e : EIO;
                why = sys("ftruncate");
                if (errno == EINVAL && attempt < 100) continue; // the other one is still at it
                return nullptr;
            }
        }
        if (st.st_size < off_t(kPage)) { why = "existing region is too small"; fatal = true; return nullptr; }
        void* p = mmap(nullptr, kPage, PROT_READ | PROT_WRITE, MAP_SHARED, f.fd, 0);
        if (p == MAP_FAILED) { why = sys("mmap"); return nullptr; }
        auto& h = *static_cast<Header*>(p);
        uint64_t word = 0;
        if (h.magicVersion.compare_exchange_strong(word, kMagic | kVersion)) word = kMagic | kVersion;
        if (!h.uid.load()) {
            std::random_device rd;
            uint64_t none = 0;
            h.uid.compare_exchange_strong(none, (uint64_t(rd()) << 32 | rd()) | 1);
        }
        const bool wrong = word != (kMagic | kVersion) || st.st_size < off_t(sizeof(Layout));
        if (wrong && (word >> 32) == (kMagic >> 32) && anyLiveMember(h)) {
            why = "another Cuboid plugin with bus layout version " + std::to_string(word & 0xffffffff) + " is running, this one has version "
                + std::to_string(kVersion) + "; update all Cuboid plugins and reopen the project";
            fatal = true;
            munmap(p, kPage);
            return nullptr;
        }
        int member = -1;
        if (!wrong) {
            const auto me = selfId();
            for (int pass = 0; pass < 2 && member < 0; ++pass) {
                for (int i = 0; i < int(std::size(h.members)) && member < 0; ++i) {
                    uint64_t none = 0;
                    if (h.members[i].compare_exchange_strong(none, me)) member = i;
                }
                if (member < 0) anyLiveMember(h); // drops the dead
            }
            if (member < 0) { why = "too many processes in this session"; fatal = true; munmap(p, kPage); return nullptr; }
        }
        if (wrong || h.closing.load() != 0) { // left over by another version, or being removed right now
            if (member >= 0) h.members[member].store(0);
            if (wrong && (word >> 32) != (kMagic >> 32)) { why = "existing region is not a Cuboid bus"; fatal = true; munmap(p, kPage); return nullptr; }
            retireIfUnused(b, name, h);
            munmap(p, kPage);
            continue;
        }
        void* all = mmap(nullptr, sizeof(Layout), PROT_READ | PROT_WRITE, MAP_SHARED, f.fd, 0);
        if (all == MAP_FAILED) {
            why = sys("mmap");
            h.members[member].store(0);
            retireIfUnused(b, name, h);
            munmap(p, kPage);
            return nullptr;
        }
        munmap(p, kPage);
        std::shared_ptr<Region> r(new Region);
        r->backend_ = b;
        r->name_ = name;
        r->map_ = static_cast<Layout*>(all);
        r->member_ = member;
        return r;
    }
    why = "timed out while a previous session was closing";
    fatal = true;
    return nullptr;
}
Region::~Region() {
    if (!map_) return;
    header().members[member_].store(0);
    retireIfUnused(backend_, name_, header());
    munmap(map_, sizeof(Layout));
}
std::shared_ptr<Session> Session::open(const std::string& session, std::string* error) {
    static std::mutex mutex;
    static std::map<std::string, std::weak_ptr<Session>> open;
    std::lock_guard lock(mutex);
    std::erase_if(open, [](auto& e) { return e.second.expired(); });
    if (auto s = open[session].lock()) return s;
    char id[24]; // POSIX shm names are limited to 31 characters on macOS
    std::snprintf(id, sizeof id, "%016llx", static_cast<unsigned long long>(fnv(std::to_string(geteuid()) + "/" + session)));
    const auto* only = std::getenv("CUBOID_BUS_BACKEND"); // "shm" or "file", for tests and support
    auto s = std::make_shared<Session>();
    std::string why[2];
    bool fatal = false;
    if (!only || std::strcmp(only, "file") != 0) s->shm = Region::open(Backend::Shm, std::string("/cuboid-") + id, why[0], fatal);
    else why[0] = "disabled";
    if (!fatal) {
        if (only && std::strcmp(only, "shm") == 0) why[1] = "disabled";
        else if (const auto dir = fileDirectory(why[1]); !dir.empty()) s->file = Region::open(Backend::File, dir + "/" + id + ".bus", why[1], fatal);
    }
    if (fatal || (!s->shm && !s->file)) {
        if (error) *error = "Cannot open the Cuboid bus. Shared memory: " + (why[0].empty() ? "ok" : why[0]) + ". File: " + (why[1].empty() ? "not tried" : why[1]) + ".";
        return nullptr;
    }
    if (!s->shm) s->file->header().mirror.store(1);
    open[session] = s;
    return s;
}
}
#endif
