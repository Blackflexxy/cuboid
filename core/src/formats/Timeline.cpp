#include "Internal.h"
#include <algorithm>
#include <cmath>
namespace cuboid::fmt {
std::vector<Keyframe> storedKeys(const ObjectTrack& t, int64_t length, uint32_t sampleRate) {
    std::vector<Keyframe> out;
    const int64_t minStep = sampleRate / 100; // 10 ms; Dolby's own smoothing is several times longer
    ObjectState cur = t.keys.empty() ? ObjectState{} : t.keys.front().state;
    out.push_back({0, 0, cur});
    for (size_t i = 1; i < t.keys.size(); ++i) { // the first key also covers the time before it
        const auto& k = t.keys[i];
        const int64_t next = i + 1 < t.keys.size() ? t.keys[i + 1].sample : length;
        const int64_t span = std::min<int64_t>(k.ramp, next - k.sample);
        // Two keys are enough for stateAt() to interpolate, and it stays the only place that knows how.
        const ObjectTrack leg{{}, {{k.sample - 1, 0, cur}, k}};
        const auto end = stateAt(leg, k.sample + span);
        const double change = std::max({std::abs(end.pos.x - cur.pos.x) / 0.01, std::abs(end.pos.y - cur.pos.y) / 0.01,
                                        std::abs(end.pos.z - cur.pos.z) / 0.01, std::abs(end.size - cur.size) / 0.01,
                                        std::abs(std::max(end.gainDb, -100.0) - std::max(cur.gainDb, -100.0)) / 0.5});
        const auto steps = std::max<int64_t>(1, std::min<int64_t>(int64_t(std::ceil(change - 1e-6)), span / minStep));
        for (int64_t s = 0; s < steps; ++s) {
            const int64_t a = k.sample + span * s / steps, b = k.sample + span * (s + 1) / steps;
            out.push_back({a, int32_t(b - a), stateAt(leg, b)});
        }
        cur = end;
    }
    return out;
}
Vec3 speakerPosition(BedChannel c) noexcept {
    static constexpr Vec3 p[] = {{-1, 1, 0}, {1, 1, 0}, {0, 1, 0}, {-1, 1, -1}, {-1, 0, 0},
                                 {1, 0, 0}, {-1, -1, 0}, {1, -1, 0}, {-1, 0, 1}, {1, 0, 1}};
    return p[int(c)];
}
int addBedChannel(Scene& s, BedChannel c) {
    if (std::count(s.bed.begin(), s.bed.end(), c) == 0) { s.bed.push_back(c); return -1; }
    if (c == BedChannel::LFE) fail("more than one bed has an LFE channel, which cannot be kept");
    ObjectState st; st.pos = speakerPosition(c);
    s.objects.push_back({std::string("Bed ") + damfName(c), {{0, 0, st}}});
    return int(s.objects.size()) - 1;
}
}
