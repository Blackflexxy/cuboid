#include "Binaural.h"
#include <algorithm>
#include <cmath>
#include <numbers>
namespace cuboid::render {
namespace {
constexpr double pi = std::numbers::pi, kHeadRadius = 0.0875, kSound = 343;
double length(const Vec3& v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
/// Cosine of the angle between a direction and an ear's axis (ear 0 left, 1 right).
double towards(const Vec3& v, int ear) noexcept { return (ear ? v.x : -v.x) / length(v); }
/// Arrival time at an ear on a rigid sphere, shifted so that the earliest possible is 0.
double arrival(double cosine) noexcept {
    const double t = cosine >= 0 ? -cosine : std::acos(std::clamp(cosine, -1.0, 1.0)) - pi / 2;
    return kHeadRadius / kSound * (1 + t);
}
/// High-frequency gain at an ear: about +6 dB facing it, about -20 dB behind the head.
double shadow(double cosine) noexcept {
    const double angle = std::acos(std::clamp(cosine, -1.0, 1.0));
    return 1.05 + 0.95 * std::cos(angle * 180 / 150);
}
/// Inaudible values would decay into denormals, and non-finite ones would stay in a filter for good.
float clean(float x) noexcept { const float a = std::abs(x); return a > 1e-20f && a < 1e15f ? x : 0.0f; }
constexpr int kSign[8] = {0b00000000, 0b01010101, 0b00110011, 0b01100110, 0b00001111, 0b01011010, 0b00111100, 0b01101001};
float hadamard(int row, int col) noexcept { return (kSign[row] >> col) & 1 ? -1.0f : 1.0f; }
}

void Binaural::prepare(double sr, int maxBlock) {
    block = maxBlock;
    voiceHist = int(std::ceil(arrival(-1) * sr)) + 4;
    const auto rbj = [sr](double hz, double q, double db, bool shelf) {
        const double A = std::pow(10, db / 40), w = 2 * pi * std::min(hz, 0.42 * sr) / sr, c = std::cos(w);
        const double al = std::sin(w) / (2 * q), k = 2 * std::sqrt(A) * al;
        double b0, b1, b2, a0, a1, a2;
        if (shelf) {
            b0 = A * (A + 1 + (A - 1) * c + k); b1 = -2 * A * (A - 1 + (A + 1) * c); b2 = A * (A + 1 + (A - 1) * c - k);
            a0 = A + 1 - (A - 1) * c + k; a1 = 2 * (A - 1 - (A + 1) * c); a2 = A + 1 - (A - 1) * c - k;
        } else {
            b0 = 1 + al * A; b1 = a1 = -2 * c; b2 = 1 - al * A; a0 = 1 + al / A; a2 = 1 - al / A;
        }
        Biquad q2;
        q2.b0 = float(b0 / a0); q2.b1 = float(b1 / a0); q2.b2 = float(b2 / a0); q2.a1 = float(a1 / a0); q2.a2 = float(a2 / a0);
        return q2;
    };
    for (size_t v = 0; v < voices.size(); ++v) {
        const Vec3 p = kVirtual[v];
        const double up = p.z / length(p), front = p.y / length(p);
        Voice& o = voices[v];
        o.pinna[0] = rbj(6500 + 4500 * up, 2.5, -9 + 7 * up, false);     // the notch climbs and fills with height
        o.pinna[1] = rbj(4500, 0.7, front < 0 ? 6 * front : 1 * front, true); // the ear flap shades the rear
        o.pinna[2] = rbj(8000, 1.2, 4 * up, false);                      // heard as "above"
        for (int e = 0; e < 2; ++e) {
            Ear& ear = o.ear[e];
            const double c = towards(p, e), d = arrival(c) * sr + 1; // +1: room for the interpolator
            ear.delay = int(d) - 1;
            const double f = d - ear.delay; // 1..2, cubic Lagrange over the four samples around it
            for (int i = 0; i < 4; ++i) {
                double g = 0.7071; // so that a centred source is as loud as in a plain stereo pan
                for (int j = 0; j < 4; ++j) if (j != i) g *= (f - j) / (i - j);
                ear.tap[i] = float(g);
            }
            // (alpha s + beta) / (s + beta), beta = 2c/a: flat below 600 Hz, shadow() well above.
            const double k = kSound / kHeadRadius / sr, a = shadow(c); // beta / (2 sr)
            ear.b0 = float((a + k) / (1 + k)); ear.b1 = float((k - a) / (1 + k)); ear.a1 = float((k - 1) / (1 + k));
        }
        o.buf.assign(size_t(voiceHist + block), 0.0f);
    }
    // First reflections of a 6 x 8 x 2.8 m room, one per wall, from image sources.
    double longest = 0, energy = 0;
    for (size_t c = 0; c < corners.size(); ++c) {
        const Vec3 s {kCorners[c].x * 2.2, kCorners[c].y * 2.8, kCorners[c].z * 1.3};
        const Vec3 image[6] = {{-6 - s.x, s.y, s.z}, {6 - s.x, s.y, s.z}, {s.x, -8 - s.y, s.z}, {s.x, 8 - s.y, s.z},
                               {s.x, s.y, -2.4 - s.z}, {s.x, s.y, 3.2 - s.z}};
        for (int i = 0; i < 6; ++i) {
            Tap& t = corners[c].tap[size_t(i)];
            for (int e = 0; e < 2; ++e) {
                const double w = towards(image[i], e), far = (length(image[i]) - length(s)) / kSound + arrival(w);
                t.delay[e] = int(std::lround(far * sr));
                t.gain[e] = float(length(s) / length(image[i]) * std::sqrt((1 + shadow(w)) / 2));
                longest = std::max(longest, far);
                energy += t.gain[e] * t.gain[e] / double(corners.size());
            }
        }
    }
    for (auto& c : corners) for (auto& t : c.tap) for (float& g : t.gain) g *= float(std::sqrt(0.5 / energy));
    wallPole = float(std::exp(-2 * pi * std::min(6000.0, 0.4 * sr) / sr));
    // Late reverberation. Its lines differ in length, so unlike the rest it is not a mirror image left to
    // right: a perfectly symmetric room would answer a centred source in mono, which sounds inside the head.
    preDelay = int(0.008 * sr);
    cornerHist = std::max(preDelay, int(std::ceil(longest * sr))) + 2;
    for (auto& c : corners) c.buf.assign(size_t(cornerHist + block), 0.0f);
    dampPole = float(std::exp(-2 * pi * std::min(4500.0, 0.4 * sr) / sr));
    constexpr double ms[8] = {17.3, 19.9, 23.1, 26.3, 29.7, 33.7, 38.3, 42.7};
    for (int i = 0; i < 8; ++i) {
        const int d = std::max(2, int(ms[i] * sr / 1000) | 1);
        lines[size_t(i)].buf.assign(size_t(d), 0.0f);
        lines[size_t(i)].gain = float(std::pow(10, -3 * ms[i] / 350)); // -60 dB after 0.35 s
    }
    // Measure the tail once so that early and late parts each carry half of the room's energy.
    lateGain = 1;
    reset();
    double sum = 0;
    corners[0].buf[size_t(cornerHist - preDelay)] = 1;
    for (int done = 0; done < int(0.4 * sr); ++done) {
        float l = 0, r = 0;
        late(&l, &r, 1);
        sum += double(l) * l + double(r) * r;
        corners[0].buf[size_t(cornerHist - preDelay)] = 0;
    }
    lateGain = float(std::sqrt(0.5 / std::max(1e-9, sum)));
    reset();
}

void Binaural::reset() noexcept {
    for (auto& v : voices) {
        std::fill(v.buf.begin(), v.buf.end(), 0.0f);
        for (auto& b : v.pinna) b.s1 = b.s2 = 0;
        for (auto& e : v.ear) e.x1 = e.y1 = 0;
    }
    for (auto& c : corners) { std::fill(c.buf.begin(), c.buf.end(), 0.0f); c.lp = 0; }
    for (auto& l : lines) { std::fill(l.buf.begin(), l.buf.end(), 0.0f); l.pos = 0; l.lp = 0; }
}

void Binaural::late(float* l, float* r, int n) noexcept {
    for (int i = 0; i < n; ++i) {
        float in[8], y[8], sum = 0, outL = 0, outR = 0;
        for (int c = 0; c < 8; ++c) in[c] = corners[size_t(c)].buf[size_t(cornerHist - preDelay + i)];
        for (int k = 0; k < 8; ++k) {
            Line& d = lines[size_t(k)];
            const float v = d.buf[size_t(d.pos)];
            d.lp = clean(v + (d.lp - v) * dampPole);
            y[k] = d.lp * d.gain;
            sum += y[k];
            outL += hadamard(1, k) * v;
            outR += hadamard(6, k) * v;
        }
        for (int k = 0; k < 8; ++k) {
            Line& d = lines[size_t(k)];
            float x = 0;
            for (int c = 0; c < 8; ++c) x += hadamard(k, c) * in[c];
            d.buf[size_t(d.pos)] = clean(y[k] - 0.25f * sum + 0.35355f * x);
            if (++d.pos == int(d.buf.size())) d.pos = 0;
        }
        l[i] += lateGain * outL;
        r[i] += lateGain * outR;
    }
}

void Binaural::process(const float* const* in, float* l, float* r, int n) noexcept {
    float* out[2] = {l, r};
    std::fill_n(l, n, 0.0f);
    std::fill_n(r, n, 0.0f);
    for (size_t v = 0; v < voices.size(); ++v) {
        Voice& o = voices[v];
        float* now = o.buf.data() + voiceHist;
        for (int i = 0; i < n; ++i) now[i] = clean(in[v][i]);
        for (auto& stage : o.pinna) {
            Biquad b = stage;
            for (int i = 0; i < n; ++i) now[i] = b.run(now[i]);
            b.s1 = clean(b.s1);
            b.s2 = clean(b.s2);
            stage = b;
        }
        for (int e = 0; e < 2; ++e) {
            Ear ear = o.ear[e];
            const float* p = now - ear.delay;
            for (int i = 0; i < n; ++i) {
                const float x = ear.tap[0] * p[i] + ear.tap[1] * p[i - 1] + ear.tap[2] * p[i - 2] + ear.tap[3] * p[i - 3];
                ear.y1 = ear.b0 * x + ear.b1 * ear.x1 - ear.a1 * ear.y1;
                ear.x1 = x;
                out[e][i] += ear.y1;
            }
            o.ear[e].x1 = clean(ear.x1);
            o.ear[e].y1 = clean(ear.y1);
        }
    }
    for (size_t c = 0; c < corners.size(); ++c) {
        Corner& o = corners[c];
        const float* send = in[voices.size() + c];
        float* now = o.buf.data() + cornerHist;
        for (int i = 0; i < n; ++i) { const float x = clean(send[i]); now[i] = o.lp = clean(x + (o.lp - x) * wallPole); }
        for (const Tap& t : o.tap)
            for (int e = 0; e < 2; ++e) {
                const float g = t.gain[e], *p = now - t.delay[e];
                float* d = out[e];
                for (int i = 0; i < n; ++i) d[i] += g * p[i];
            }
    }
    late(l, r, n);
    for (auto& v : voices) std::copy(v.buf.begin() + n, v.buf.begin() + n + voiceHist, v.buf.begin());
    for (auto& c : corners) std::copy(c.buf.begin() + n, c.buf.begin() + n + cornerHist, c.buf.begin());
}
}
