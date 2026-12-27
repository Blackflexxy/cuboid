#include "cuboid/Render.h"
#include "Binaural.h"
#include "Panner.h"
#include <algorithm>
#include <array>
#include <cmath>
namespace cuboid {
namespace {
using namespace render;
// Heights sit half way out, as in a real room; a source further out plays from the nearest one alone,
// so a ceiling corner is exactly the corner height speaker. The LFE position is only for drawing.
constexpr Vec3 kLfe {-.5, 1, 0};
constexpr std::array<Vec3, 2> kStereo {{{-1, 1, 0}, {1, 1, 0}}};
constexpr std::array<Vec3, 6> k51 {{{-1, 1, 0}, {1, 1, 0}, {0, 1, 0}, kLfe, {-1, 0, 0}, {1, 0, 0}}};
constexpr std::array<Vec3, 8> k71 {{{-1, 1, 0}, {1, 1, 0}, {0, 1, 0}, kLfe, {-1, 0, 0}, {1, 0, 0}, {-1, -1, 0}, {1, -1, 0}}};
constexpr std::array<Vec3, 10> k514 {{{-1, 1, 0}, {1, 1, 0}, {0, 1, 0}, kLfe, {-1, 0, 0}, {1, 0, 0},
    {-.5, .5, 1}, {.5, .5, 1}, {-.5, -.5, 1}, {.5, -.5, 1}}};
constexpr std::array<Vec3, 12> k714 {{{-1, 1, 0}, {1, 1, 0}, {0, 1, 0}, kLfe, {-1, 0, 0}, {1, 0, 0}, {-1, -1, 0}, {1, -1, 0},
    {-.5, .5, 1}, {.5, .5, 1}, {-.5, -.5, 1}, {.5, -.5, 1}}};
constexpr double kWide = 2.0 / 3;
constexpr std::array<Vec3, 16> k916 {{{-1, 1, 0}, {1, 1, 0}, {0, 1, 0}, kLfe, {-1, 0, 0}, {1, 0, 0}, {-1, -1, 0}, {1, -1, 0},
    {-1, kWide, 0}, {1, kWide, 0}, {-.5, .5, 1}, {.5, .5, 1}, {-.5, 0, 1}, {.5, 0, 1}, {-.5, -.5, 1}, {.5, -.5, 1}}};
/// Where each bed channel plays; a fold to another layout is simply an object at that place.
constexpr Vec3 kBed[kMaxBedChannels] = {{-1, 1, 0}, {1, 1, 0}, {0, 1, 0}, kLfe, {-1, 0, 0}, {1, 0, 0}, {-1, -1, 0}, {1, -1, 0}, {-1, 0, 1}, {1, 0, 1}};

/// Layouts that lack speakers turn down what they fold: rear and height content, up to this many dB.
double foldTrimDb(Layout l) noexcept {
    switch (l) {
        case Layout::Stereo: return 4.5;
        case Layout::L5_1: return 3;
        case Layout::L7_1: case Layout::L5_1_4: return 1.5;
        default: return 0;
    }
}
constexpr int kBuses = Binaural::kInputs + 2; // the last two are the plain stereo pan
constexpr double kDeclick = 0.005;
using Gains = std::array<float, kBuses>;
double mix(double a, double b, double f) noexcept { return a == b ? a : a + (b - a) * f; }

class Impl final : public Renderer {
public:
    explicit Impl(Layout l) : layout(l), binaural(l == Layout::Binaural),
        panner(binaural ? std::span<const Vec3>(kVirtual) : speakerPositions(l), binaural || l == Layout::Stereo ? -1 : 3),
        room(kCorners), buses(binaural ? kBuses : channelCount(l)) {
        for (int c = 0; c < kMaxBedChannels; ++c) {
            auto& g = bedGain[size_t(c)];
            g.fill(0);
            if (BedChannel(c) != BedChannel::LFE) gainsAt({.pos = kBed[c]}, g);
            else if (binaural) g[kBuses - 2] = g[kBuses - 1] = 0.7071f;
            else if (layout != Layout::Stereo) g[3] = 1; // stereo drops it, as consumer folds do
        }
        prepare(48000, 512);
    }
    void prepare(double sampleRate, int maxBlock) override {
        rate = std::isfinite(sampleRate) && sampleRate >= 8000 ? sampleRate : 48000;
        block = std::max(1, maxBlock);
        declick = std::max(1, int(kDeclick * rate));
        if (binaural) {
            store.assign(size_t(kBuses) * size_t(block), 0.0f);
            dsp.prepare(rate, block);
        }
        reset();
    }
    void reset() noexcept override {
        for (auto& v : voice) v = {};
        if (binaural) dsp.reset();
    }
    void process(const BlockInput& in, float* const* out, int frames) noexcept override {
        for (int at = 0; at < frames; at += block) chunk(in, out, frames, at, std::min(block, frames - at));
    }
private:
    struct Voice { bool live = false; int fade = 0; Gains last {}, jump {}; };

    void gainsAt(const ObjectState& s, Gains& g) const noexcept {
        g.fill(0);
        // `!(x > y)` also catches NaN.
        if (!s.active || !(s.gainDb > -100)) return;
        const float level = s.gainDb == 0 ? 1.0f : float(std::pow(10.0, std::min(s.gainDb, 40.0) / 20));
        float trim = level;
        if (!binaural) {
            panner.gains(s.pos, s.size, s.snap, g.data());
            if (const double db = foldTrimDb(layout); db > 0) {
                const Vec3 p = clampToRoom(s.pos);
                const double f = std::min(1.0, (1 - p.y) / 1.2 + std::max(0.0, (p.z - 0.2) / 0.8));
                // A spread source loses the trim by size 0.3, and the panner's own trim for size with it.
                const double size = s.snap || !(s.size > 0) ? 0 : std::min(s.size, 1.0);
                const double cut = -db * f * std::max(0.0, 1 - size / 0.3) + 1.2 * size;
                if (cut != 0) trim *= float(std::pow(10.0, cut / 20));
            }
            for (int i = 0; i < buses; ++i) g[size_t(i)] *= trim;
            return;
        }
        if (s.binaural == BinauralMode::Off) {
            const double x = std::isfinite(s.pos.x) ? std::clamp(s.pos.x, -1.0, 1.0) : 0, a = (x + 1) * 0.78539816339744831;
            g[kBuses - 2] = x >= 1 ? 0 : level * float(std::cos(a));
            g[kBuses - 1] = level * float(std::sin(a));
            return;
        }
        float direct = 0.94f, send = 0.35f; // Mid, also for Undefined
        if (s.binaural == BinauralMode::Near) { direct = 0.99f; send = 0.13f; }
        if (s.binaural == BinauralMode::Far) { direct = 0.76f; send = 0.65f; }
        panner.gains(s.pos, s.size, s.snap, g.data());
        room.gains(s.pos, s.size, false, g.data() + kVirtual.size());
        for (size_t i = 0; i < kVirtual.size(); ++i) g[i] *= level * direct;
        for (size_t i = kVirtual.size(); i < size_t(Binaural::kInputs); ++i) g[i] *= level * send;
    }

    /// Adds audio[0, n) with gains going from a towards b, reached at n.
    void ramp(float* const* bus, int at, const float* audio, int n, const Gains& a, const Gains& b) const noexcept {
        for (int c = 0; c < buses; ++c) {
            const float g = a[size_t(c)], d = (b[size_t(c)] - g) / float(n);
            float* o = bus[c] + at;
            if (d != 0) for (int i = 0; i < n; ++i) o[i] += audio[i] * (g + d * float(i));
            else if (g != 0) for (int i = 0; i < n; ++i) o[i] += audio[i] * g;
        }
    }

    /// Like ramp(), but if `a` is not where this object's gains were left (a jump, snap, mute or mode
    /// change), the difference fades out over a few ms instead of clicking.
    void segment(Voice& v, float* const* bus, int at, const float* audio, int n, const Gains& a, const Gains& b) const noexcept {
        if (v.live) {
            float worst = 0;
            for (int c = 0; c < buses; ++c) worst = std::max(worst, std::abs(v.last[size_t(c)] - a[size_t(c)]));
            if (worst > 1e-3f) {
                const float left = float(v.fade) / float(declick);
                for (int c = 0; c < buses; ++c) v.jump[size_t(c)] = v.last[size_t(c)] + v.jump[size_t(c)] * left - a[size_t(c)];
                v.fade = declick;
            }
        }
        v.live = true;
        v.last = b;
        int done = 0;
        if (v.fade > 0) {
            done = std::min(n, v.fade);
            const float from = float(v.fade) / float(declick), to = float(v.fade - done) / float(declick), f = float(done) / float(n);
            Gains p, q;
            for (size_t c = 0; c < size_t(buses); ++c) {
                p[c] = a[c] + v.jump[c] * from;
                q[c] = a[c] + (b[c] - a[c]) * f + v.jump[c] * to;
            }
            ramp(bus, at, audio, done, p, q);
            v.fade -= done;
            if (done == n) return;
            Gains rest;
            for (size_t c = 0; c < size_t(buses); ++c) rest[c] = a[c] + (b[c] - a[c]) * f;
            ramp(bus, at + done, audio + done, n - done, rest, b);
            return;
        }
        ramp(bus, at, audio, n, a, b);
    }

    /// Frames [at, at + n) of a block of `frames`.
    void chunk(const BlockInput& in, float* const* out, int frames, int at, int n) noexcept {
        float* bus[kBuses];
        for (int c = 0; c < buses; ++c) {
            bus[c] = binaural ? store.data() + size_t(c) * size_t(block) : out[c] + at;
            std::fill_n(bus[c], n, 0.0f);
        }
        for (int c = 0; c < kMaxBedChannels; ++c)
            if (in.bed[c]) ramp(bus, 0, in.bed[c] + at, n, bedGain[size_t(c)], bedGain[size_t(c)]);

        const size_t count = std::min(in.objects.size(), voice.size());
        for (size_t o = 0; o < count; ++o) {
            const BlockObject& obj = in.objects[o];
            Voice& v = voice[o];
            if (!obj.audio) { v.live = false; v.fade = 0; continue; }
            const auto state = [&](int frame) {
                // Position, size and gain glide; the rest belongs to the start, as in stateAt().
                const double f = double(frame) / frames;
                ObjectState s = obj.begin;
                const ObjectState& e = obj.end;
                s.pos = {mix(s.pos.x, e.pos.x, f), mix(s.pos.y, e.pos.y, f), mix(s.pos.z, e.pos.z, f)};
                s.size = mix(s.size, e.size, f);
                s.gainDb = mix(s.gainDb, e.gainDb, f);
                return s;
            };
            // Gains bend along a path (a move from L to R passes C), so long moves are cut into short steps.
            const ObjectState &b = obj.begin, &e = obj.end;
            const double travel = (std::abs(e.pos.x - b.pos.x) + std::abs(e.pos.y - b.pos.y) + std::abs(e.pos.z - b.pos.z)
                + std::abs(e.size - b.size) + std::abs(e.gainDb - b.gainDb) / 20) * n / frames;
            // Crossing the room within a few ms is a jump, not a move, and a short block would make it click:
            // stay put, and let segment() fade from here when the next block starts somewhere else.
            const bool hold = b.snap || travel * declick > n;
            const int most = (n + 15) / 16;
            const int steps = travel == 0 ? 1 : travel < 0.05 * most ? int(travel / 0.05) + 1 : most;
            Gains from, to;
            gainsAt(state(at), from);
            for (int s = 0, begin = 0; s < steps; ++s) {
                const int end = int(int64_t(n) * (s + 1) / steps);
                if (travel == 0) to = from;
                else gainsAt(state(at + end), to);
                // A snapped object holds its speaker; segment() smooths the switch at the next step.
                segment(v, bus, begin, obj.audio + at + begin, end - begin, from, hold ? from : to);
                from = to;
                begin = end;
            }
        }
        for (size_t o = count; o < voice.size(); ++o) voice[o].live = false, voice[o].fade = 0;

        if (binaural) {
            float *l = out[0] + at, *r = out[1] + at;
            dsp.process(bus, l, r, n);
            for (int i = 0; i < n; ++i) { l[i] += bus[kBuses - 2][i]; r[i] += bus[kBuses - 1][i]; }
        }
        for (int c = 0; c < channelCount(layout); ++c) {
            float* o = out[c] + at;
            for (int i = 0; i < n; ++i) o[i] = std::abs(o[i]) < 1e30f ? o[i] : 0.0f; // also false for NaN
        }
    }

    const Layout layout;
    const bool binaural;
    const Panner panner, room;
    const int buses;
    double rate = 48000;
    int block = 0, declick = 1;
    std::array<Gains, kMaxBedChannels> bedGain;
    std::array<Voice, kMaxChannels> voice;
    std::vector<float> store;
    Binaural dsp;
};
}

int channelCount(Layout l) noexcept { return l == Layout::Binaural ? 2 : int(speakerPositions(l).size()); }
std::span<const Vec3> speakerPositions(Layout l) noexcept {
    switch (l) {
        case Layout::Binaural: case Layout::Stereo: return kStereo;
        case Layout::L5_1: return k51;
        case Layout::L7_1: return k71;
        case Layout::L5_1_4: return k514;
        case Layout::L7_1_4: return k714;
        case Layout::L9_1_6: return k916;
    }
    return {};
}
std::unique_ptr<Renderer> makeRenderer(Layout l) { return std::make_unique<Impl>(l); }
}
