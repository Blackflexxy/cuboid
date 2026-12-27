#include "cuboid/Scene.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace cuboid {
const char* damfName(BedChannel c) noexcept {
    static constexpr const char* n[] = {"L", "R", "C", "LFE", "Lss", "Rss", "Lrs", "Rrs", "Lts", "Rts"};
    return n[int(c)];
}
Vec3 clampToRoom(Vec3 p) noexcept {
    return {std::clamp(p.x, -1.0, 1.0), std::clamp(p.y, -1.0, 1.0), std::clamp(p.z, 0.0, 1.0)};
}
ObjectState stateAt(const ObjectTrack& t, int64_t s) noexcept {
    if (t.keys.empty()) return {};
    ObjectState cur = t.keys.front().state;
    for (size_t i = 0; i < t.keys.size() && (i == 0 || t.keys[i].sample <= s); ++i) {
        const auto& k = t.keys[i];
        // A new keyframe may interrupt the previous ramp; it then starts from where that one got to.
        const int64_t until = i + 1 < t.keys.size() ? std::min(s, t.keys[i + 1].sample) : s;
        const double f = i == 0 || k.ramp <= 0 ? 1.0 : std::clamp(double(until - k.sample) / k.ramp, 0.0, 1.0);
        const auto from = cur;
        auto mix = [f](double a, double b) { return f >= 1 ? b : a + (b - a) * f; };
        cur = k.state;
        cur.pos = {mix(from.pos.x, k.state.pos.x), mix(from.pos.y, k.state.pos.y), mix(from.pos.z, k.state.pos.z)};
        cur.size = mix(from.size, k.state.size);
        cur.gainDb = mix(from.gainDb, k.state.gainDb);
    }
    return cur;
}
void validate(const Scene& s) {
    auto fail = [](const std::string& m) { throw std::runtime_error(m); };
    if (s.sampleRate != 48000 && s.sampleRate != 96000) fail("sample rate must be 48000 or 96000");
    if (s.lengthSamples <= 0) fail("scene is empty");
    if (int(s.objects.size()) > kMaxObjects) fail("more than 118 objects");
    if (s.channelCount() < 1 || int(s.bed.size()) > kMaxBedChannels) fail("bad channel count");
    for (size_t i = 0; i < s.bed.size(); ++i)
        if (std::count(s.bed.begin(), s.bed.end(), s.bed[i]) > 1) fail("duplicate bed channel");
    for (auto& o : s.objects) {
        int64_t last = -1;
        for (auto& k : o.keys) {
            if (k.sample <= last) fail(o.name + ": keyframes not ascending");
            if (k.sample >= s.lengthSamples) fail(o.name + ": keyframe past the end");
            const auto& p = k.state.pos;
            if (!std::isfinite(p.x + p.y + p.z) || clampToRoom(p) != p) fail(o.name + ": position outside the room");
            if (!(k.state.size >= 0 && k.state.size <= 1) || k.ramp < 0) fail(o.name + ": bad size or ramp");
            last = k.sample;
        }
    }
}
}
