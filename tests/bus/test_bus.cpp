// Other processes are this same executable, started with the hidden test case "child" and a script
// in the environment; they talk back through a pipe.
#include "../../core/src/bus/Region.h"
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <functional>
#include <iostream>
#include <map>
#include <mach-o/dyld.h>
#include <pwd.h>
#include <spawn.h>
#include <sstream>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
using namespace cuboid;
using namespace std::chrono_literals;
extern char** environ;
namespace {
std::string freshSession() {
    static int n = 0;
    return "test-" + std::to_string(getpid()) + "-" + std::to_string(++n);
}
/// Exactly representable, different for each slot, pass and sample.
float sample(int slot, int pass, int64_t t) { return float((t & 0xffff) + 65536 * (slot & 127) ) + float(pass) * 0.0625f; }
ObjectState stateAtT(double t) { ObjectState s; s.pos = {t / 1e6, -t / 1e6, 0.5}; s.size = 0.25; s.gainDb = -t / 1e5; s.binaural = BinauralMode::Mid; return s; }
void send(BusWriter& w, int64_t t, int n, int pass = 0, bool playing = true, int id = -1) {
    std::vector<float> a(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) a[size_t(i)] = sample(id < 0 ? w.slot() : id, pass, t + i);
    w.publish(playing ? t : 12345, playing, a.data(), n, stateAtT(double(t)), stateAtT(double(t + n)));
}
struct Got { BusRead result; std::vector<float> audio; ObjectState begin, end; };
Got get(BusReader& r, int slot, int64_t t, int n, bool playing = true, std::chrono::microseconds wait = {}) {
    Got g{{}, std::vector<float>(size_t(n), 99.f), {}, {}};
    g.result = r.read(slot, t, playing, g.audio.data(), n, g.begin, g.end, wait);
    return g;
}
bool matches(const Got& g, int slot, int64_t t, int pass = 0) {
    if (g.result != BusRead::Ok) return false;
    for (size_t i = 0; i < g.audio.size(); ++i) if (g.audio[i] != sample(slot, pass, t + int64_t(i))) return false;
    auto near = [](const ObjectState& s, double at) { const auto e = stateAtT(at); return std::abs(s.pos.x - e.pos.x) < 1e-9 && std::abs(s.pos.y - e.pos.y) < 1e-9 && std::abs(s.gainDb - e.gainDb) < 1e-9 && s.binaural == e.binaural; };
    return near(g.begin, double(t)) && near(g.end, double(t + int64_t(g.audio.size())));
}
bool silent(const Got& g) {
    for (float f : g.audio) if (f != 0) return false;
    return g.result == BusRead::Missing;
}
struct Child {
    pid_t pid = -1;
    int out = -1;
    Child(const std::string& role, const std::string& session, std::vector<std::pair<std::string, std::string>> env = {}, const std::string& profile = {}) {
        char self[4096];
        uint32_t size = sizeof self;
        _NSGetExecutablePath(self, &size);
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
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_adddup2(&fa, fds[1], 3);
        posix_spawnattr_t at;
        posix_spawnattr_init(&at);
        posix_spawnattr_setflags(&at, POSIX_SPAWN_CLOEXEC_DEFAULT);
        for (int fd : {0, 1, 2}) posix_spawn_file_actions_addinherit_np(&fa, fd);
        auto a = raw(args), e = raw(envs);
        REQUIRE(posix_spawn(&pid, a[0], &fa, &at, a.data(), e.data()) == 0);
        close(fds[1]);
        out = fds[0];
    }
    std::string line() { std::string s; char c; while (::read(out, &c, 1) == 1 && c != '\n') s += c; return s; }
    int wait() { int st = 0; if (pid > 0) waitpid(pid, &st, 0); pid = -1; return WIFEXITED(st) ? WEXITSTATUS(st) : -WTERMSIG(st); }
    ~Child() { if (pid > 0) { kill(pid, SIGKILL); wait(); } close(out); }
};
void say(const std::string& s) { const auto l = s + "\n"; (void) !::write(3, l.data(), l.size()); }
int env(const char* name, int otherwise) { auto* v = getenv(name); return v ? atoi(v) : otherwise; }

void childMain(const std::string& role, const std::string& session) {
    std::string error;
    const int count = env("BUS_COUNT", 1), block = env("BUS_BLOCK", 64), total = env("BUS_TOTAL", 48000), loop = env("BUS_LOOP", 0), lead = env("BUS_LEAD", 0);
    if (role == "reader") {
        auto r = openBus(session, &error);
        if (!r) { say("error " + error); return; }
        say("ready");
        const auto until = std::chrono::steady_clock::now() + 10s;
        while (!r->isLive(0) && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(1ms);
        bool good = true;
        for (int64_t t = 0; t < total; t += block) good &= matches(get(*r, 0, t, block, true, 5s), 0, t);
        say(good ? "good" : "bad");
        return;
    }
    // A writer: `count` sources, then stay until killed or told to go.
    std::vector<std::unique_ptr<BusWriter>> w;
    for (int i = 0; i < count; ++i) {
        w.push_back(joinBus(session, {"src " + std::to_string(i), uint64_t(i + 1), -1, 7}, &error));
        if (!w.back()) { say("error " + error); return; }
    }
    say("slot " + std::to_string(w[0]->slot()));
    if (role == "slow") std::this_thread::sleep_for(300ms);
    const auto start = std::chrono::steady_clock::now();
    for (int64_t done = 0; done < total; done += block) {
        const int64_t t = loop ? done % loop : done;
        for (auto& x : w) send(*x, t, block, loop ? int(done / loop) : 0);
        // `lead` samples ahead of a reader running in real time at BUS_SPEED times 48 kHz
        if (lead && done > lead) std::this_thread::sleep_until(start + std::chrono::microseconds((done - lead) * 1000000 / (48000 * env("BUS_SPEED", 1))));
    }
    say("sent");
    if (role == "hang") for (int64_t t = total;; t += block) for (auto& x : w) send(*x, t, block);
    if (role == "stay" || role == "slow") pause();
}
std::string shmName(const std::string& session) {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : std::to_string(geteuid()) + "/" + session) h = (h ^ c) * 1099511628211ull;
    char s[40];
    snprintf(s, sizeof s, "/cuboid-%016llx", (unsigned long long) h);
    return s;
}
std::string filePath(const std::string& session) { return std::string(getpwuid(geteuid())->pw_dir) + "/Library/Caches/cuboid-" + std::to_string(geteuid()) + "/" + shmName(session).substr(8) + ".bus"; }
bool leftovers(const std::string& session) {
    const int fd = shm_open(shmName(session).c_str(), O_RDWR, 0);
    if (fd >= 0) close(fd);
    return fd >= 0 || access(filePath(session).c_str(), F_OK) == 0;
}
}
TEST_CASE("child", "[.child]") {
    if (auto* role = getenv("BUS_ROLE")) childMain(role, getenv("BUS_SESSION"));
}

TEST_CASE("128 slots, sample exact, any block sizes, from another process") {
    const auto session = freshSession();
    const auto [wb, rb] = GENERATE(std::pair{64, 1024}, std::pair{1024, 64}, std::pair{37, 511}, std::pair{4099, 113});
    auto r = openBus(session);
    REQUIRE(r);
    const int total = 40960;
    Child c("stay", session, {{"BUS_COUNT", "128"}, {"BUS_BLOCK", std::to_string(wb)}, {"BUS_TOTAL", std::to_string(total)}});
    REQUIRE(c.line() == "slot 0");
    REQUIRE(c.line() == "sent");
    bool good = true;
    for (int64_t t = 0; t + rb <= total; t += rb) for (int s = 0; s < 128; ++s) good &= matches(get(*r, s, t, rb), s, t);
    CHECK(good);
    REQUIRE(r->source(127));
    CHECK(r->source(127)->name == "src 127");
    CHECK(r->source(127)->instanceId == 128);
    CHECK(r->source(127)->colour == 7);
    std::string error;
    CHECK(!joinBus(session, {}, &error));
    CHECK(error.find("in use") != std::string::npos);
}
TEST_CASE("A writer one second ahead, running at the same time") {
    const auto session = freshSession();
    auto r = openBus(session);
    Child c("stay", session, {{"BUS_COUNT", "16"}, {"BUS_TOTAL", "480000"}, {"BUS_LEAD", "48000"}, {"BUS_SPEED", "4"}});
    REQUIRE(c.line() == "slot 0");
    std::this_thread::sleep_for(20ms); // let it get ahead
    const auto start = std::chrono::steady_clock::now();
    int bad = 0;
    for (int64_t t = 0; t < 470016; t += 256) {
        std::this_thread::sleep_until(start + std::chrono::microseconds(t * 1000000 / 192000));
        for (int s = 0; s < 16; ++s) bad += !matches(get(*r, s, t, 256), s, t);
    }
    CHECK(bad == 0);
}
TEST_CASE("Loops: every pass is the right one, even when the lead is longer than the loop") {
    auto w = joinBus(freshSession(), {});
    const auto session = freshSession();
    w = joinBus(session, {});
    auto r = openBus(session);
    const int loop = GENERATE(96000, 9600), lead = GENERATE(0, 48000), block = 480;
    int64_t written = 0;
    bool good = true;
    for (int64_t done = 0; done < 5 * loop; done += block) {
        for (; written <= done + lead; written += block) send(*w, written % loop, block, int(written / loop));
        good &= matches(get(*r, w->slot(), done % loop, block), w->slot(), done % loop, int(done / loop));
    }
    CHECK(good);
}
TEST_CASE("Seek, restart and a second render never return the earlier pass") {
    const auto session = freshSession();
    auto w = joinBus(session, {});
    auto r = openBus(session);
    const int s = w->slot();
    for (int64_t t = 0; t < 48000; t += 480) send(*w, t, 480, 1);
    for (int64_t t = 0; t < 24000; t += 480) REQUIRE(matches(get(*r, s, t, 480), s, t, 1));
    SECTION("the reader wraps first") {
        CHECK(silent(get(*r, s, 0, 480)));
        CHECK(silent(get(*r, s, 480, 480))); // still pass 1 only
        for (int64_t t = 0; t < 4800; t += 480) send(*w, t, 480, 2);
        CHECK(matches(get(*r, s, 960, 480), s, 960, 2));
    }
    SECTION("the writer seeks first") {
        for (int64_t t = 9600; t < 48000; t += 480) send(*w, t, 480, 2);
        CHECK(matches(get(*r, s, 9600, 480), s, 9600, 2));
        CHECK(matches(get(*r, s, 10080, 480), s, 10080, 2));
    }
    SECTION("stop and go on from the same place") {
        CHECK(silent(get(*r, s, 0, 480, false)));
        CHECK(silent(get(*r, s, 24000, 480))); // rendered ahead before the stop
        for (int64_t t = 24000; t < 26400; t += 480) send(*w, t, 480, 2);
        CHECK(matches(get(*r, s, 24480, 480), s, 24480, 2));
    }
    SECTION("a gap in the writer, and a range over several blocks") {
        send(*w, 60000, 100, 1);
        send(*w, 60100, 3, 1);
        send(*w, 60103, 1000, 1);
        send(*w, 70000, 480, 1);
        CHECK(matches(get(*r, s, 60050, 900), s, 60050, 1));
        CHECK(silent(get(*r, s, 61000, 480)));
        CHECK(matches(get(*r, s, 70000, 480), s, 70000, 1));
    }
    SECTION("overwritten audio is missing, not wrong") {
        for (int64_t t = 48000; t < 24000 + int64_t(bus::kRing) + 48000; t += 480) send(*w, t, 480, 1);
        CHECK(silent(get(*r, s, 24000, 480)));
        CHECK(matches(get(*r, s, 96000, 480), s, 96000, 1));
    }
    SECTION("negative positions") {
        send(*w, -1000, 480, 3);
        CHECK(matches(get(*r, s, -900, 300), s, -900, 3));
    }
}
TEST_CASE("Stopped transport passes live audio with little delay") {
    const auto session = freshSession();
    auto w = joinBus(session, {});
    auto r = openBus(session);
    const auto [wb, rb] = GENERATE(std::pair{64, 64}, std::pair{64, 1024}, std::pair{1024, 64}, std::pair{100, 64});
    send(*w, 0, 4800);
    REQUIRE(matches(get(*r, 0, 0, 480), 0, 0));
    int64_t in = 0, out = 0, from = -1;
    int missing = 0;
    for (; out < 100 * 1024; out += rb) {
        for (; in < out + rb; in += wb) send(*w, in, wb, 0, false);
        const auto g = get(*r, 0, 0, rb, false);
        if (g.result != BusRead::Ok) { ++missing; from = -1; continue; }
        const int64_t t0 = int64_t(g.audio[0]);
        if (from >= 0) CHECK(t0 == (from & 0xffff));
        CHECK(((in - rb - t0) & 0xffff) <= 4 * std::max(wb, rb));
        from = t0 + rb;
    }
    CHECK(missing <= 1);
    send(*w, 0, 480, 5);
    CHECK(matches(get(*r, 0, 0, 480), 0, 0, 5));
}
TEST_CASE("Waiting for a late writer") {
    const auto session = freshSession();
    auto r = openBus(session);
    Child c("slow", session, {{"BUS_TOTAL", "9600"}});
    REQUIRE(c.line() == "slot 0");
    CHECK(silent(get(*r, 0, 0, 512)));
    CHECK(matches(get(*r, 0, 0, 512, true, 5s), 0, 0));
    const auto start = std::chrono::steady_clock::now();
    CHECK(silent(get(*r, 0, 500000, 512, true, 50ms)));
    CHECK(std::chrono::steady_clock::now() - start < 1s);
}
TEST_CASE("A killed writer frees its slot") {
    const auto session = freshSession();
    auto r = openBus(session);
    {
        Child c("hang", session, {{"BUS_COUNT", "3"}, {"BUS_TOTAL", "64000"}});
        REQUIRE(c.line() == "slot 0");
        REQUIRE(c.line() == "sent");
        CHECK(r->source(2));
        kill(c.pid, SIGKILL);
        c.wait();
        const auto start = std::chrono::steady_clock::now();
        CHECK(silent(get(*r, 0, 1ll << 40, 64, true, 10s)));
        CHECK(std::chrono::steady_clock::now() - start < 2s);
    }
    CHECK(!r->source(2));
    CHECK(!r->isLive(2));
    auto w = joinBus(session, {"new"});
    CHECK(w->slot() == 0);
    CHECK(r->source(0)->name == "new");
    CHECK(silent(get(*r, 0, 6400, 64))); // nothing from the dead one
    send(*w, 6400, 64, 9);
    CHECK(matches(get(*r, 0, 6400, 64), 0, 6400, 9));
    w.reset();
    r.reset();
    CHECK(!leftovers(session));
}
TEST_CASE("A recycled pid does not keep a slot") {
    const auto session = freshSession();
    auto r = openBus(session);
    { auto w = joinBus(session, {}); }
    std::string why; bool fatal;
    auto region = bus::Region::open(bus::Backend::Shm, shmName(session), why, fatal);
    REQUIRE(region);
    region->slot(0).owner = bus::selfId() ^ (0x5555ull << 16); // our pid, somebody else's start time
    CHECK(r->isLive(0));
    CHECK(!r->source(0));
    CHECK(joinBus(session, {})->slot() == 0);
}
TEST_CASE("Any order, several sessions, no leftovers") {
    const auto a = freshSession(), b = freshSession();
    {
        auto w = joinBus(a, {"early"});
        auto other = joinBus(b, {"other"});
        send(*w, 0, 480);
        auto r = openBus(a);
        CHECK(matches(get(*r, 0, 0, 480), 0, 0));
        send(*w, 480, 480);
        r = openBus(a);
        CHECK(matches(get(*r, 0, 480, 480), 0, 480));
        CHECK(openBus(b)->source(0)->name == "other");
        w->setInfo({std::string(300, 'x') + "end", 5, 3, 1});
        CHECK(r->source(0)->bedChannel == 3);
        CHECK(r->source(0)->name.size() == 136);
        struct stat st{};
        const int fd = shm_open(shmName(a).c_str(), O_RDWR, 0);
        REQUIRE(fd >= 0);
        fstat(fd, &st);
        close(fd);
        CHECK((st.st_mode & 0777) == 0600);
        REQUIRE(stat(filePath(a).c_str(), &st) == 0);
        CHECK((st.st_mode & 0777) == 0600);
        CHECK(st.st_blocks * 512 < 4 << 20); // sparse
        CHECK(!r->source(-1));
        CHECK(!r->isLive(128));
        CHECK(silent(get(*r, 500, 0, 64)));
    }
    CHECK(!leftovers(a));
    CHECK(!leftovers(b));
}
TEST_CASE("Opening and closing at the same time never splits the session") {
    const auto session = freshSession();
    std::atomic<int> bad{0};
    std::mutex m;
    std::string reasons;
    std::vector<std::thread> threads;
    for (int k = 0; k < 4; ++k) threads.emplace_back([&] {
        for (int i = 0; i < 100; ++i) {
            // Region directly: Session would share one per process
            std::string why; bool fatal;
            auto x = bus::Region::open(bus::Backend::Shm, shmName(session), why, fatal);
            auto y = bus::Region::open(bus::Backend::Shm, shmName(session), why, fatal);
            if (!x || !y) { ++bad; std::lock_guard lock(m); reasons += why + "; "; }
            else if (x->header().uid != y->header().uid) { ++bad; std::lock_guard lock(m); reasons += "split; "; }
        }
    });
    for (auto& t : threads) t.join();
    INFO(reasons);
    CHECK(bad == 0);
    CHECK(!leftovers(session));
}
TEST_CASE("Another layout version") {
    const auto session = freshSession();
    const auto name = shmName(session);
    const int fd = shm_open(name.c_str(), O_RDWR | O_CREAT, 0600);
    REQUIRE(fd >= 0);
    REQUIRE(ftruncate(fd, 65536) == 0);
    auto* h = static_cast<bus::Header*>(mmap(nullptr, bus::kPage, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
    close(fd);
    h->magicVersion = bus::kMagic | 99;
    std::string error;
    SECTION("in use: refused") {
        h->members[5] = bus::selfId();
        CHECK(!openBus(session, &error));
        CHECK(error.find("version 99") != std::string::npos);
        h->members[5] = 0;
    }
    SECTION("not ours at all: refused") {
        h->magicVersion = 0x1234567812345678;
        CHECK(!openBus(session, &error));
        CHECK(error.find("not a Cuboid") != std::string::npos);
        shm_unlink(name.c_str());
    }
    CHECK(openBus(session, &error)); // abandoned, or gone: replaced
    munmap(h, bus::kPage);
    CHECK(!leftovers(session));
}
TEST_CASE("Garbage in shared memory does not crash the reader") {
    const auto session = freshSession();
    auto w = joinBus(session, {});
    auto r = openBus(session);
    std::string why; bool fatal;
    auto region = bus::Region::open(bus::Backend::Shm, shmName(session), why, fatal);
    auto& s = region->slot(0);
    uint64_t x = 88172645463325252ull;
    auto rnd = [&] { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return x % 3 ? x % 5000 : x; };
    for (int i = 0; i < 20000; ++i) {
        for (int k = 0; k < 32; ++k) s.records[rnd() % bus::kRecords].w[rnd() % 15] = rnd();
        s.headRecord = rnd(); s.reservePos = rnd(); s.info[2] = rnd();
        get(*r, 0, int64_t(rnd()), 1 + int(rnd() % 2000), i % 5 != 0);
        if (i % 100 == 0) r->source(0);
    }
    SUCCEED();
}
TEST_CASE("Threads in one process", "[threads]") { // for ThreadSanitizer
    const auto session = freshSession();
    auto r = openBus(session);
    std::atomic<bool> stop{false};
    std::vector<std::thread> threads;
    for (int k = 0; k < 4; ++k) threads.emplace_back([&, k] {
        auto w = joinBus(session, {"t"});
        for (int64_t t = 0; !stop; t += 64) { send(*w, t % 600000, 64, int(t / 600000 % 8)); if (t % 6400 == 0) w->setInfo({"t" + std::to_string(t), uint64_t(k)}); }
    });
    int ok = 0, wrong = 0;
    const auto until = std::chrono::steady_clock::now() + 2s;
    int64_t at[4]{};
    while (std::chrono::steady_clock::now() < until)
        for (int s = 0; s < 4; ++s) {
            r->source(s);
            // The writers run flat out, so this mostly races with overwriting: what is returned must still be whole.
            const auto g = get(*r, s, at[s], 700);
            at[s] = (at[s] + 700) % 600000;
            if (g.result != BusRead::Ok) continue;
            ++ok;
            const float pass = g.audio[0] - sample(s, 0, at[s] ? at[s] - 700 : 0);
            (void) pass;
            for (size_t i = 1; i < g.audio.size(); ++i) {
                const float d = g.audio[i] - g.audio[i - 1];
                if (d != 1.f && d != -65535.f) { ++wrong; break; }
            }
        }
    stop = true;
    for (auto& t : threads) t.join();
    CHECK(wrong == 0);
    CHECK(ok > 0);
}
TEST_CASE("Restricted processes", "[sandbox]") {
    const std::string noShm = "(version 1)(allow default)(deny ipc-posix-shm*)", noFile = "(version 1)(allow default)(deny file-write* (subpath \"/Users\") (subpath \"/private/var/folders\"))",
                      others = "(version 1)(allow default)(deny process-info* (target others))(deny signal (target others))(deny sysctl-read (sysctl-name-prefix \"kern.proc\"))";
    { Child probe("none", "x", {{"BUS_TOTAL", "0"}}, noShm); const auto l = probe.line(); probe.line(); probe.wait(); if (l.rfind("slot", 0) != 0) SKIP("sandbox-exec is not usable here"); }
    const auto session = freshSession();
    SECTION("sender without shm, or without files, reaches a free composer") {
        auto r = openBus(session);
        for (auto& profile : {noShm, noFile, others}) {
            Child c("stay", session, {{"BUS_TOTAL", "9600"}}, profile);
            INFO(profile);
            REQUIRE(c.line() == "slot 0");
            REQUIRE(c.line() == "sent");
            CHECK(matches(get(*r, 0, 640, 640), 0, 640));
            CHECK(r->source(0));
            kill(c.pid, SIGKILL);
            c.wait();
            CHECK(!r->source(0));
        }
    }
    SECTION("composer without shm hears a sender that joined earlier with it") {
        auto w = joinBus(session, {});
        Child c("reader", session, {{"BUS_TOTAL", "9600"}, {"BUS_BLOCK", "480"}}, noShm);
        REQUIRE(c.line() == "ready");
        for (int64_t t = 0; t < 9600; t += 480) send(*w, t, 480);
        CHECK(c.line() == "good");
    }
    SECTION("a process that may not look at others neither steals slots nor misses a dead owner") {
        auto w = joinBus(session, {});
        { Child dead("hang", session, {{"BUS_TOTAL", "64"}}); CHECK(dead.line() == "slot 1"); }
        Child c("stay", session, {}, others);
        CHECK(c.line() == "slot 1");
    }
    SECTION("nothing allowed: a reason") {
        Child c("stay", session, {}, noShm + "(deny file-write*)");
        const auto l = c.line();
        INFO(l);
        CHECK(l.find("Shared memory: shm_open: Operation not permitted. File: ") != std::string::npos);
    }
    CHECK(true);
}
TEST_CASE("Apple's Audio Unit host sandbox", "[sandbox]") {
    const char* path = "/System/Library/Sandbox/Profiles/com.apple.audio.AUHostingService.sb";
    if (access(path, R_OK) != 0) SKIP("no profile");
    const auto session = freshSession();
    auto r = openBus(session);
    const std::string home = getpwuid(geteuid())->pw_dir;
    char tmp[1024], cache[1024];
    confstr(_CS_DARWIN_USER_TEMP_DIR, tmp, sizeof tmp);
    confstr(_CS_DARWIN_USER_CACHE_DIR, cache, sizeof cache);
    const auto define = [](const std::string& k, const std::string& v) { return "(define " + k + " \"" + v + "\")"; };
    (void) define;
    // The real rules, with the parameters written in.
    std::string profile;
    { std::unique_ptr<FILE, int (*)(FILE*)> f(fopen(path, "r"), fclose); char b[4096]; while (auto n = fread(b, 1, sizeof b, f.get())) profile.append(b, n); }
    auto put = [&](const std::string& from, const std::string& to) { for (size_t p; (p = profile.find(from)) != std::string::npos;) profile.replace(p, from.size(), to); };
    put("(param \"HOME\")", "\"" + home + "\"");
    put("(param \"TMPDIR\")", "\"/private" + std::string(tmp, strlen(tmp) - 1) + "\"");
    put("(param \"DARWIN_CACHE_DIR\")", "\"/private" + std::string(cache, strlen(cache) - 1) + "\"");
    profile += "\n(allow file-read* process-exec*)";
    for (auto* backend : {"", "shm", "file"}) {
        Child c("stay", session, {{"CUBOID_BUS_BACKEND", backend}, {"BUS_TOTAL", "9600"}}, profile);
        INFO(backend);
        const auto l = c.line();
        INFO(l);
        CHECK(l == "slot 0");
        if (l != "slot 0") continue;
        c.line();
        CHECK(matches(get(*r, 0, 640, 640), 0, 640));
        kill(c.pid, SIGKILL);
        c.wait();
        r->source(0);
    }
}
TEST_CASE("Cost for 128 slots at 64 frames", "[.benchmark]") {
    const auto session = freshSession();
    std::vector<std::unique_ptr<BusWriter>> w;
    for (int i = 0; i < 128; ++i) w.push_back(joinBus(session, {}));
    auto r = openBus(session);
    for (int i = 0; i < 128; ++i) r->source(i);
    std::vector<float> a(64, 0.5f), o(64);
    ObjectState s, e;
    auto run = [&](const char* what, auto&& f) {
        std::vector<double> us;
        for (int64_t k = 0; k < 20000; ++k) {
            const auto t0 = std::chrono::steady_clock::now();
            f(k);
            us.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count());
        }
        std::sort(us.begin(), us.end());
        std::cout << what << ": median " << us[10000] << " us, 99.9% " << us[19980] << " us, max " << us.back() << " us per block of 128 slots\n";
    };
    const int64_t lead = 750;
    for (int64_t k = 0; k < lead; ++k) for (auto& x : w) x->publish(k * 64, true, a.data(), 64, s, e);
    std::vector<double> pub, rd;
    int missing = 0;
    for (int64_t k = 0; k < 20000; ++k) {
        const auto t0 = std::chrono::steady_clock::now();
        for (auto& x : w) x->publish((k + lead) * 64, true, a.data(), 64, s, e);
        const auto t1 = std::chrono::steady_clock::now();
        for (int i = 0; i < 128; ++i) missing += r->read(i, k * 64, true, o.data(), 64, s, e) != BusRead::Ok;
        const auto t2 = std::chrono::steady_clock::now();
        pub.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
        rd.push_back(std::chrono::duration<double, std::micro>(t2 - t1).count());
    }
    for (auto* v : {&pub, &rd}) {
        std::sort(v->begin(), v->end());
        std::cout << (v == &pub ? "publish" : "read") << ", 1 s ahead: median " << (*v)[10000] << " us, 99.9% " << (*v)[19980] << " us, max " << v->back() << " us per block of 128 slots\n";
    }
    CHECK(missing == 0);
    run("read, missing", [&](int64_t k) { for (int i = 0; i < 128; ++i) r->read(i, -1000000 - k * 640, true, o.data(), 64, s, e); });
}
