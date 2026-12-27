#include "Trace.h"
#include <limits>
namespace cuboid::import {
std::vector<Segment> segments(const ObjectTrack& t, int64_t length) {
    std::vector<Segment> out;
    if (t.keys.empty()) { const ObjectState s; return {{0, 0, length, s, s, isOn(s)}}; }
    for (size_t i = 0; i < t.keys.size(); ++i) {
        const auto& k = t.keys[i];
        const int64_t start = i ? k.sample : 0; // the first state also covers the time before it
        const int64_t end = i + 1 < t.keys.size() ? t.keys[i + 1].sample : length;
        auto from = i ? at(out.back(), start) : k.state;
        out.push_back({start, i ? start + k.ramp : start, end, from, k.state, i ? !isOn(t.keys[i - 1].state) && isOn(k.state) : isOn(k.state)});
    }
    return out;
}
ObjectState at(const Segment& s, int64_t t) {
    if (t >= s.arrive) return s.to;
    const double f = std::clamp(double(t - s.start) / double(s.arrive - s.start), 0.0, 1.0);
    auto mix = [f](double a, double b) { return a + (b - a) * f; };
    auto r = s.to;
    r.pos = {mix(s.from.pos.x, s.to.pos.x), mix(s.from.pos.y, s.to.pos.y), mix(s.from.pos.z, s.to.pos.z)};
    r.size = mix(s.from.size, s.to.size); r.gainDb = mix(s.from.gainDb, s.to.gainDb);
    return r;
}
std::vector<Interval> intervalsOf(int object, const std::vector<Segment>& segs) {
    std::vector<Interval> v; bool on = false;
    for (auto& s : segs) {
        if (isOn(s.to)) {
            if (!on) {
                if (!v.empty() && v.back().end >= s.start) v.back().end = s.start; // the old tail ends here
                v.push_back({object, s.start, segs.back().end});
            }
            on = true;
        } else if (on) { // a renderer fades out over the ramp, so the audio goes on for that long
            v.back().end = std::min(s.arrive, segs.back().end); on = false;
        }
    }
    std::erase_if(v, [](auto& i) { return i.end <= i.start; });
    return v;
}
static bool same(double a, double b) { return std::abs(a - b) < 1e-12; }
void Lane::jump(int64_t at, double v) {
    if (p_.empty()) { p_.push_back({at, v}); return; }
    if (same(p_.back().value, v)) return;
    if (p_.back().sample >= at) { // a move ends right here: it now ends one sample earlier, still on its line
        const auto last = p_.back(); p_.pop_back();
        if (!p_.empty() && p_.back().sample < at - 1)
            p_.push_back({at - 1, p_.back().value + (last.value - p_.back().value) * double(at - 1 - p_.back().sample) / double(last.sample - p_.back().sample)});
        p_.push_back({at, v});
        return;
    }
    if (p_.back().sample < at - 1) p_.push_back({at - 1, p_.back().value});
    p_.push_back({at, v});
}
void Lane::line(int64_t a, double va, int64_t b, double vb) {
    jump(a, va);
    if (b <= a) { jump(a, vb); return; }
    if (same(va, vb)) return;
    if (p_.back().sample < a) p_.push_back({a, va});
    p_.push_back({b, vb});
}
std::vector<ImportPoint> Lane::take(double tolerance, std::initializer_list<double> exact) { auto r = thin(p_, tolerance, exact); p_.clear(); return r; }
std::vector<ImportPoint> thin(const std::vector<ImportPoint>& p, double tol, std::initializer_list<double> exact) {
    if (p.size() < 2) return p;
    std::vector<ImportPoint> out{p.front()};
    constexpr double inf = std::numeric_limits<double>::infinity();
    size_t anchor = 0; double lo = -inf, hi = inf; // slopes from the anchor that pass every point skipped so far
    auto pinned = [&](size_t i) {
        for (double e : exact) if (p[i].value == e) {
            const double a = p[i - 1].value - e, b = i + 1 < p.size() ? p[i + 1].value - e : 0;
            if ((a != 0 || b != 0) && a * b >= 0) return true; // but not where it only passes through
        }
        return false;
    };
    for (size_t i = 1; i < p.size(); ++i) {
        auto slope = [&](double v) { return (v - p[anchor].value) / double(p[i].sample - p[anchor].sample); };
        if (const double s = slope(p[i].value); s < lo || s > hi) { // not one line any more: the previous point stays
            anchor = i - 1; out.push_back(p[anchor]); lo = -inf; hi = inf;
        }
        lo = std::max(lo, slope(p[i].value - tol)); hi = std::min(hi, slope(p[i].value + tol));
        if (i + 1 == p.size() || pinned(i)) { out.push_back(p[i]); anchor = i; lo = -inf; hi = inf; }
    }
    if (std::all_of(out.begin(), out.end(), [&](auto& q) { return q.value == out[0].value; })) out.resize(1);
    else while (out.size() > 1 && out.back().value == out[out.size() - 2].value) out.pop_back(); // it stays there anyway
    return out;
}
double valueAt(const std::vector<ImportPoint>& p, double s) {
    if (p.empty()) return 0;
    const auto it = std::upper_bound(p.begin(), p.end(), s, [](double t, const ImportPoint& q) { return t < double(q.sample); });
    if (it == p.begin()) return p.front().value;
    if (it == p.end()) return p.back().value;
    const auto& a = it[-1]; const auto& b = *it;
    return a.value + (b.value - a.value) * (s - double(a.sample)) / double(b.sample - a.sample);
}
/// A straight line, cut where it passes `limit`, so that clamping afterwards leaves it on the line.
static void clampedLine(Lane& l, int64_t a, double va, int64_t b, double vb, double floor) {
    if ((va < floor) != (vb < floor) && b > a + 1) {
        const auto m = std::clamp(a + int64_t(std::llround(double(b - a) * (floor - va) / (vb - va))), a + 1, b);
        l.line(a, std::max(va, floor), m, floor);
        if (m < b) l.line(m, floor, b, std::max(vb, floor));
    } else l.line(a, std::max(va, floor), b, std::max(vb, floor));
}
void Lanes::add(const std::vector<Segment>& segs, int64_t from, int64_t to) {
    for (auto& s : segs) {
        const int64_t a = std::max(s.start, from), end = std::min(s.end, to);
        if (end <= a) continue;
        const int64_t b = std::clamp(s.arrive, a, end);
        const auto p = at(s, a), q = at(s, b);
        x.line(a, p.pos.x, b, q.pos.x); y.line(a, p.pos.y, b, q.pos.y); z.line(a, p.pos.z, b, q.pos.z);
        size.line(a, p.size, b, q.size);
        if (withGain) clampedLine(gain, a, p.gainDb, b, q.gainDb, -60);
        snap.jump(a, s.to.snap); binaural.jump(a, double(int(s.to.binaural)));
    }
}
void Lanes::finish(ImportTrack& t) {
    auto put = [&](SendParam id, Lane& l, double tol, std::initializer_list<double> exact) -> double {
        auto p = l.take(tol, exact);
        if (p.empty()) return 0;
        const double first = p.front().value;
        if (p.size() > 1) t.curves.push_back({id, std::move(p)});
        return first;
    };
    auto& s = t.state;
    s.pos.x = put(SendParam::X, x, kImportTolerance, {-1, 0, 1}); s.pos.y = put(SendParam::Y, y, kImportTolerance, {-1, 0, 1});
    s.pos.z = put(SendParam::Z, z, kImportTolerance, {0, 1}); s.size = put(SendParam::Size, size, kImportTolerance, {0, 1});
    s.gainDb = put(SendParam::Gain, gain, kImportTolerance * 50, {-60, 0});
    s.snap = put(SendParam::Snap, snap, 0, {}) > 0.5; s.binaural = BinauralMode(int(put(SendParam::Binaural, binaural, 0, {})));
}
void itemGain(ImportItem& item, const std::vector<Segment>& segs, int64_t from, int64_t to) {
    // The master moves in dB and an item envelope in linear gain, so a ramp becomes steps of at most 1/4 dB.
    Lane l;
    auto lin = [](double db) { return db <= -100 ? 0.0 : std::pow(10.0, db / 20); };
    for (auto& s : segs) {
        const int64_t a = std::max(s.start, from), end = std::min(s.end, to);
        if (end <= a) continue;
        // Switched off by `active`: the level stays for the fade-out, which is in the audio.
        const double target = s.to.gainDb, g0 = at(s, a).gainDb;
        const int64_t b = std::clamp(s.arrive, a, end);
        const double g1 = b >= s.arrive ? target : at(s, b).gainDb;
        const auto n = std::clamp<int64_t>(int64_t(std::ceil(std::abs(g1 - g0) * 4)), 1, std::max<int64_t>(1, b - a));
        for (int64_t i = 0; i < n; ++i)
            l.line(a - from + (b - a) * i / n, lin(g0 + (g1 - g0) * double(i) / double(n)), a - from + (b - a) * (i + 1) / n, lin(g0 + (g1 - g0) * double(i + 1) / double(n)));
    }
    auto p = l.take(1e-5, {0, 1});
    item.gain = p.empty() ? 1 : p.front().value;
    if (p.size() > 1) item.gainCurve = std::move(p);
}
}
