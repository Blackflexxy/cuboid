#include "cuboid/Render.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <random>
using namespace cuboid;

static std::atomic<int> allocations {0};
static std::atomic<bool> counting {false};
void* operator new(size_t n) {
    if (counting) ++allocations;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

namespace {
constexpr Layout kSpeakers[] = {Layout::Stereo, Layout::L5_1, Layout::L7_1, Layout::L5_1_4, Layout::L7_1_4, Layout::L9_1_6};
constexpr Layout kAll[] = {Layout::Binaural, Layout::Stereo, Layout::L5_1, Layout::L7_1, Layout::L5_1_4, Layout::L7_1_4, Layout::L9_1_6};
using Audio = std::vector<std::vector<float>>;

std::vector<float> noise(int n, unsigned seed = 1) {
    std::mt19937 r(seed);
    std::uniform_real_distribution<float> d(-.5f, .5f);
    std::vector<float> v(static_cast<size_t>(n));
    for (auto& x : v) x = d(r);
    return v;
}
ObjectState at(double x, double y, double z, double size = 0) { return {.pos = {x, y, z}, .size = size}; }
ObjectState mode(ObjectState s, BinauralMode m) { s.binaural = m; return s; }

/// Renders one object along a path, given its state at each frame, in blocks of the given sizes in turn.
template <class F> Audio render(Layout l, const std::vector<float>& in, F state, std::vector<int> blocks = {512}, double rate = 48000) {
    auto r = makeRenderer(l);
    int most = 0;
    for (int b : blocks) most = std::max(most, b);
    r->prepare(rate, most);
    const int total = int(in.size());
    Audio out(size_t(channelCount(l)), std::vector<float>(in.size(), 9.0f));
    for (int pos = 0, k = 0; pos < total; ++k) {
        const int n = std::min(blocks[size_t(k) % blocks.size()], total - pos);
        std::vector<float*> ch;
        for (auto& c : out) ch.push_back(c.data() + pos);
        const BlockObject o {in.data() + pos, state(pos), state(pos + n)};
        r->process({.objects = {&o, 1}}, ch.data(), n);
        pos += n;
    }
    return out;
}
std::vector<double> gains(Layout l, const ObjectState& s) {
    std::vector<double> g;
    for (auto& c : render(l, {1.0f}, [&](int) { return s; }, {1})) g.push_back(c[0]);
    return g;
}
double power(const std::vector<double>& g) { double p = 0; for (double v : g) p += v * v; return p; }
double energy(const std::vector<float>& v, size_t from = 0, size_t to = size_t(-1)) {
    double e = 0;
    for (size_t i = from; i < std::min(to, v.size()); ++i) e += double(v[i]) * v[i];
    return e;
}
int find(Layout l, Vec3 p) {
    const auto s = speakerPositions(l);
    for (size_t i = 0; i < s.size(); ++i) if (s[i] == p) return int(i);
    return -1;
}
double worst(const Audio& a, const Audio& b) {
    double d = 0;
    for (size_t c = 0; c < a.size(); ++c) for (size_t i = 0; i < a[c].size(); ++i) d = std::max(d, double(std::abs(a[c][i] - b[c][i])));
    return d;
}
double dB(double p) { return 10 * std::log10(p); }
}

TEST_CASE("layouts") {
    const int n[] = {2, 2, 6, 8, 10, 12, 16};
    for (int i = 0; i < 7; ++i) CHECK(channelCount(kAll[i]) == n[i]);
    for (Layout l : kSpeakers) CHECK(int(speakerPositions(l).size()) == channelCount(l));
}

TEST_CASE("a cube corner plays from its corner speaker alone") {
    for (Layout l : kSpeakers) for (double x : {-1., 1.}) for (double y : {-1., 1.}) for (double z : {0., 1.}) {
        const bool tops = find(l, {-.5, .5, 1}) >= 0, rears = find(l, {-1, -1, 0}) >= 0;
        const Vec3 want = z == 1 && tops ? Vec3{x / 2, y / 2, 1}
            : l == Layout::Stereo ? Vec3{x, 1, 0} : Vec3{x, y == 1 ? 1. : rears ? -1. : 0., 0};
        const int ch = find(l, want);
        REQUIRE(ch >= 0);
        const auto g = gains(l, at(x, y, z));
        CAPTURE(int(l), x, y, z);
        for (int c = 0; c < int(g.size()); ++c)
            if (c != ch) CHECK(g[size_t(c)] == 0); else CHECK(g[size_t(c)] > .59);
        if (l == Layout::L7_1_4 || l == Layout::L9_1_6 || (y == 1 && z == 0)) CHECK(g[size_t(ch)] == 1);
        CHECK(gains(l, [&] { auto s = at(x, y, z); s.snap = true; return s; }()) == g);
    }
}

TEST_CASE("every speaker plays alone at its own position") {
    for (Layout l : kSpeakers) for (int c = 0; c < channelCount(l); ++c) {
        if (l != Layout::Stereo && c == 3) continue;
        const auto g = gains(l, {.pos = speakerPositions(l)[size_t(c)]});
        CHECK(dB(g[size_t(c)] * g[size_t(c)] / power(g)) == Catch::Approx(0).margin(1e-5));
    }
}

TEST_CASE("the inside of the room spreads over the speakers around it") {
    const auto g = gains(Layout::L7_1_4, at(0, 0, 1));
    for (int c = 8; c < 12; ++c) CHECK(g[size_t(c)] == Catch::Approx(.5));
    const auto m = gains(Layout::L7_1_4, at(.1, .1, .5));
    CHECK(std::count_if(m.begin(), m.end(), [](double v) { return v > .01; }) == 8);
    // Points a sphere would confuse stay apart.
    CHECK(gains(Layout::L7_1_4, at(-1, 1, 0)) != gains(Layout::L7_1_4, at(-.7, .7, 0)));
}

TEST_CASE("power is constant and gains are continuous along moves") {
    std::mt19937 r(3);
    std::uniform_real_distribution<double> d(-1, 1);
    for (Layout l : kSpeakers) {
        const bool folds = l != Layout::L7_1_4 && l != Layout::L9_1_6;
        double most = 0, off = 0;
        for (int path = 0; path < 40; ++path) {
            const Vec3 a {d(r), d(r), std::abs(d(r))}, b {d(r), d(r), std::abs(d(r))};
            const double s0 = path % 2 ? 0 : std::abs(d(r)), s1 = path % 2 ? 0 : std::abs(d(r));
            std::vector<double> last;
            for (int i = 0; i <= 1000; ++i) {
                const double f = i / 1000., size = s0 + (s1 - s0) * f;
                const auto g = gains(l, at(a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f, size));
                const double level = dB(power(g)) + (folds ? 0 : 1.2 * size);
                if (folds) { CHECK(level < 1e-4); CHECK(level > -4.6); } else off = std::max(off, std::abs(level));
                for (size_t c = 0; c < last.size(); ++c) most = std::max(most, std::abs(g[c] - last[c]));
                last = g;
            }
        }
        CHECK(off < 1e-4);
        CHECK(most < .06); // sqrt of a spreading share is steep where a speaker fades in, but never jumps
    }
    // Growing from a point to a tiny size does not jump either.
    const auto p = gains(Layout::L7_1_4, at(.2, .3, .4)), q = gains(Layout::L7_1_4, at(.2, .3, .4, 1e-4));
    for (size_t c = 0; c < p.size(); ++c) CHECK(p[c] == Catch::Approx(q[c]).margin(1e-3));
}

TEST_CASE("gain, mute, snap and size") {
    auto s = at(-1, 1, 0);
    s.gainDb = -6;
    CHECK(gains(Layout::L7_1_4, s)[0] == Catch::Approx(.501187));
    s.gainDb = -100;
    CHECK(power(gains(Layout::L7_1_4, s)) == 0);
    s = at(-1, 1, 0);
    s.active = false;
    CHECK(power(gains(Layout::L7_1_4, s)) == 0);
    s = at(-.7, .8, .2);
    s.snap = true;
    CHECK(gains(Layout::L7_1_4, s)[0] == 1);
    const auto wide = gains(Layout::L7_1_4, at(-1, 1, 0, 1));
    for (size_t c = 0; c < wide.size(); ++c) if (c == 3) CHECK(wide[c] == 0); else CHECK(wide[c] > .1);
}

TEST_CASE("bed channels go to their speakers and fold elsewhere") {
    const float one = 1;
    for (Layout l : kAll) for (int b = 0; b < kMaxBedChannels; ++b) {
        auto r = makeRenderer(l);
        r->prepare(48000, 1);
        std::vector<float> out(size_t(channelCount(l)));
        std::vector<float*> ch;
        for (auto& o : out) ch.push_back(&o);
        BlockInput in;
        in.bed[b] = &one;
        r->process(in, ch.data(), 1);
        if (l == Layout::Binaural) continue;
        CAPTURE(int(l), b);
        double p = 0;
        for (float v : out) p += double(v) * v;
        if (l == Layout::Stereo && b == 3) { CHECK(p == 0); continue; }
        CHECK(dB(p) > -4.51);
        CHECK(dB(p) < .001);
        if (l != Layout::Stereo) CHECK((out[3] > 0) == (b == 3)); // the LFE takes nothing else
        if (l == Layout::L7_1_4 && b < 8) CHECK(out[size_t(b)] == 1);
        if (l == Layout::L7_1_4 && b == 8) CHECK(out[8] == Catch::Approx(out[10]));
        if (l == Layout::L9_1_6 && b >= 8) CHECK(out[size_t(b + 4)] == 1);
    }
}

TEST_CASE("no clicks: moves, jumps, snaps, mutes and mode changes") {
    // A steady 100 Hz tone cannot step by more than 0.0131 per sample; a click would.
    std::vector<float> tone(48000);
    for (size_t i = 0; i < tone.size(); ++i) tone[i] = float(std::cos(2 * M_PI * 100 * double(i) / 48000));
    const auto path = [](int kind) {
        return [kind](int s) {
            const int k = s / 4800;
            auto o = at(0, 0, 0);
            const double t = s / 48000.;
            if (kind == 0) o = at(std::sin(20 * t), std::cos(17 * t), .5 + .5 * std::sin(9 * t), .5 + .5 * std::sin(5 * t));
            if (kind == 1) o = at(k % 2 ? 1 : -1, k % 3 ? 1 : -1, k % 2);
            if (kind == 2) { o = at(2 * t - 1, .3, t); o.snap = true; }
            if (kind == 3) o.active = k % 2;
            if (kind == 4) o.binaural = BinauralMode(k % 5);
            if (kind == 5) o.gainDb = k % 2 ? -100 : 0;
            return o;
        };
    };
    for (Layout l : kAll) for (int kind = 0; kind < 6; ++kind) for (int block : {64, 480}) {
        const auto out = render(l, tone, path(kind), {block});
        double step = 0;
        for (auto& c : out) for (size_t i = 2400; i < c.size(); ++i) step = std::max(step, double(std::abs(c[i] - c[i - 1])));
        CAPTURE(int(l), kind, block);
        CHECK(step < .04);
    }
}

TEST_CASE("block size does not matter") {
    const auto in = noise(12000);
    const auto still = [](int) { return at(.3, -.4, .6, .2); };
    const auto moving = [](int s) { return at(-1 + s / 6000., 1 - s / 7000., s / 12000., .1); };
    for (Layout l : kAll) {
        CAPTURE(int(l));
        const auto ref = render(l, in, still, {512});
        CHECK(worst(ref, render(l, in, still, {1})) < 1e-6);
        CHECK(worst(ref, render(l, in, still, {37, 512, 1, 480, 2048})) < 1e-6);
        CHECK(worst(render(l, in, moving, {512}), render(l, in, moving, {37, 512, 480, 2048})) < 2e-3);
        // More frames than prepare() was told are handled too.
        auto r = makeRenderer(l);
        r->prepare(48000, 100);
        Audio out(size_t(channelCount(l)), std::vector<float>(in.size()));
        std::vector<float*> ch;
        for (auto& c : out) ch.push_back(c.data());
        const BlockObject o {in.data(), still(0), still(0)};
        r->process({.objects = {&o, 1}}, ch.data(), int(in.size()));
        CHECK(worst(ref, out) < 1e-6);
        // reset() forgets everything.
        r->reset();
        Audio again = out;
        for (size_t c = 0; c < ch.size(); ++c) ch[c] = again[c].data();
        r->process({.objects = {&o, 1}}, ch.data(), int(in.size()));
        CHECK(worst(again, out) == 0);
    }
}

TEST_CASE("extreme input stays finite and does not linger") {
    constexpr double inf = std::numeric_limits<double>::infinity(), nan = std::numeric_limits<double>::quiet_NaN();
    std::vector<float> bad(512, 1e30f), good = noise(512);
    bad[7] = float(nan); bad[9] = float(inf); bad[11] = -float(inf); bad[13] = 1e-42f;
    for (Layout l : kAll) for (double rate : {8000., 44100., 48000., 96000., 192000., 0., nan}) {
        auto r = makeRenderer(l);
        r->prepare(rate, 512);
        Audio out(size_t(channelCount(l)), std::vector<float>(512));
        std::vector<float*> ch;
        for (auto& c : out) ch.push_back(c.data());
        bool finite = true;
        for (double v : {nan, inf, -inf, 1e300, -5.}) {
            const ObjectState s {.pos = {v, v, v}, .size = v, .gainDb = v}, t = at(1, 1, 1);
            const BlockObject o[] = {{bad.data(), s, t}, {bad.data(), t, s}, {bad.data(), s, s}, {bad.data(), t, t}, {nullptr, t, t}};
            BlockInput in {.objects = o};
            in.bed[0] = bad.data();
            for (int k = 0; k < 3; ++k) r->process(in, ch.data(), 512);
            for (auto& c : out) for (float x : c) finite &= std::isfinite(x);
        }
        // Silence, to let even absurd levels die away, then a normal signal must come through.
        for (int k = 0; k < int((rate > 0 ? rate : 48000) * 4 / 512); ++k) r->process({}, ch.data(), 512);
        const BlockObject o {good.data(), at(0, 1, 0), at(0, 1, 0)};
        r->process({.objects = {&o, 1}}, ch.data(), 512);
        double e = 0;
        for (auto& c : out) { e += energy(c); for (float x : c) finite &= std::isfinite(x); }
        CAPTURE(int(l), rate);
        CHECK(finite);
        CHECK(e > .1 * energy(good));
        CHECK(e < 3 * energy(good));
    }
}

TEST_CASE("binaural is symmetric") {
    std::vector<float> click(24000);
    click[0] = 1;
    for (auto m : {BinauralMode::Off, BinauralMode::Near, BinauralMode::Mid, BinauralMode::Far}) for (Vec3 p : {Vec3{-1, 1, 0}, {-.4, -.6, .7}, {-1, 0, 1}}) {
        const auto a = render(Layout::Binaural, click, [&](int) { return mode(at(p.x, p.y, p.z), m); });
        const auto b = render(Layout::Binaural, click, [&](int) { return mode(at(-p.x, p.y, p.z), m); });
        for (size_t i = 0; i < 1150; ++i) { // direct sound and reflections, exactly; the late tail starts at 25 ms
            REQUIRE(std::abs(a[0][i] - b[1][i]) < 1e-6);
            REQUIRE(std::abs(a[1][i] - b[0][i]) < 1e-6);
        }
        CHECK(dB(energy(a[0]) / energy(b[1])) == Catch::Approx(0).margin(.5));
        CHECK(dB((1e-9 + energy(a[1])) / (1e-9 + energy(b[0]))) == Catch::Approx(0).margin(.5));
        CHECK(energy(a[0]) > energy(a[1]));
    }
}

TEST_CASE("binaural cues") {
    std::vector<float> click(24000);
    click[0] = 1;
    const auto go = [&](double x, double y, double z, BinauralMode m = BinauralMode::Near) {
        return render(Layout::Binaural, click, [&](int) { return mode(at(x, y, z), m); });
    };
    // Hard left reaches the left ear about 0.66 ms sooner.
    const auto left = go(-1, 0, 0);
    const auto first = [](const std::vector<float>& v) { size_t i = 0; while (std::abs(v[i]) < .01f) ++i; return int(i); };
    CHECK(first(left[1]) - first(left[0]) >= 26);
    CHECK(first(left[1]) - first(left[0]) <= 36);
    // Front, back, up, and the ceiling corners all sound different.
    const auto differ = [](const Audio& a, const Audio& b) { return worst(a, b) > .02; };
    CHECK(differ(go(-1, 1, 0), go(-1, -1, 0)));
    CHECK(differ(go(-1, 1, 0), go(-1, 1, 1)));
    CHECK(differ(go(-1, 1, 1), go(-.5, .5, 1)));
    // More room, the same loudness.
    double room = 0, reference = 0;
    for (auto m : {BinauralMode::Near, BinauralMode::Mid, BinauralMode::Far}) {
        const auto o = go(0, 1, 0, m);
        const double wet = energy(o[0], 100) + energy(o[1], 100), all = energy(o[0]) + energy(o[1]);
        CHECK(wet / all > 1.5 * room);
        room = wet / all;
        if (reference == 0) reference = all;
        CHECK(std::abs(dB(all / reference)) < 1.5);
        std::printf("binaural mode %d: room %.1f dB below the whole, level %.2f dB\n", int(m), -dB(room), dB(all));
    }
    const auto off = go(0, 1, 0, BinauralMode::Off);
    CHECK(off[0][0] == Catch::Approx(.70711));
    CHECK(energy(off[0], 1) == 0);
    CHECK(go(-1, 1, 0, BinauralMode::Off)[1][0] == 0);
}

TEST_CASE("process does not allocate, and is fast enough") {
    constexpr int kFrames = 512, kBlocks = 400;
    const auto in = noise(kFrames);
    for (Layout l : kAll) for (double size : {0., .3}) {
        auto r = makeRenderer(l);
        r->prepare(48000, kFrames);
        Audio out(size_t(channelCount(l)), std::vector<float>(kFrames));
        std::vector<float*> ch;
        for (auto& c : out) ch.push_back(c.data());
        std::vector<BlockObject> objects(kMaxObjects);
        BlockInput input {.objects = objects};
        for (auto& b : input.bed) b = in.data();
        const auto state = [&](int i, int k) {
            const double t = k * .01 + i;
            return at(std::sin(3 * t), std::cos(2 * t + i), .5 + .5 * std::sin(t), size);
        };
        double seconds = 0, slowest = 0;
        for (int k = 0; k < kBlocks; ++k) {
            for (int i = 0; i < kMaxObjects; ++i) objects[size_t(i)] = {in.data(), state(i, k), state(i, k + 1)};
            const auto t0 = std::chrono::steady_clock::now();
            allocations = 0;
            counting = true;
            r->process(input, ch.data(), kFrames);
            counting = false;
            const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            REQUIRE(allocations == 0);
            seconds += t;
            slowest = std::max(slowest, t);
        }
        const double real = kFrames / 48000.;
        std::printf("layout %d, size %.1f: %.2f%% of real time, slowest block %.2f%%\n", int(l), size, 100 * seconds / kBlocks / real, 100 * slowest / real);
#ifdef NDEBUG
        CHECK(seconds / kBlocks < .5 * real);
#endif
    }
}
