// Ported from atmos-rpp's voices.rs. An encoder that clusters objects moves a sound from one object to another:
// the new one switches on in the old one's exact state, the audio crossfades, the old one switches off shortly after.
#include "Trace.h"
#include <map>
namespace cuboid::import {
namespace {
constexpr double kWindow = 0.15; // seconds in which the old object has to switch off
struct Candidate { int to; std::vector<int> from; int64_t since; ObjectState state; };
double distance(const Vec3& a, const Vec3& b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); }
ObjectState stateAtSample(const std::vector<Segment>& s, int64_t t) {
    auto it = std::upper_bound(s.begin(), s.end(), t, [](int64_t v, const Segment& q) { return v < q.start; });
    return at(it == s.begin() ? *it : it[-1], t);
}
}
VoicePlan planVoices(const std::vector<std::vector<Segment>>& objects, uint32_t sampleRate) {
    VoicePlan plan;
    const int n = int(objects.size());
    const auto window = int64_t(std::llround(kWindow * sampleRate));
    std::map<int64_t, std::vector<std::pair<int, const ObjectState*>>> events;
    std::vector<std::vector<int>> mine{size_t(n)}; // intervals of each object, in time order
    for (int o = 0; o < n; ++o) {
        for (auto& s : objects[size_t(o)]) events[s.start].push_back({o, &s.to});
        for (auto& i : intervalsOf(o, objects[size_t(o)])) { mine[size_t(o)].push_back(int(plan.intervals.size())); plan.intervals.push_back(i); }
    }
    auto& iv = plan.intervals;
    // The interval of `o` that has begun last at `t`, or -1.
    auto current = [&](int o, int64_t t) { int r = -1; for (int i : mine[size_t(o)]) if (iv[size_t(i)].start <= t) r = i; else break; return r; };
    std::vector<const ObjectState*> now(size_t(n), nullptr);
    std::vector<Candidate> candidates;
    auto on = [&](int o) { return now[size_t(o)] && isOn(*now[size_t(o)]); };
    for (auto& [t, changes] : events) {
        std::vector<char> was(size_t(n), 0);
        for (int o = 0; o < n; ++o) was[size_t(o)] = on(o);
        for (auto& [o, s] : changes) now[size_t(o)] = s;
        for (size_t k = 0; k < candidates.size();) {
            auto& c = candidates[k];
            int confirmed = -1;
            if (on(c.to) && *now[size_t(c.to)] == c.state && t <= c.since + window) {
                for (int a : c.from) if (!on(a)) { confirmed = a; break; }
                if (confirmed < 0) std::erase_if(c.from, [&](int a) { return !(*now[size_t(a)] == c.state); });
            } else c.from.clear();
            if (confirmed >= 0) {
                const int a = current(confirmed, t), b = current(c.to, t);
                if (a >= 0 && b >= 0 && iv[size_t(a)].succ < 0) { iv[size_t(b)].pred = a; iv[size_t(a)].succ = b; ++plan.handovers; }
            }
            if (confirmed >= 0 || c.from.empty()) {
                candidates.erase(candidates.begin() + std::ptrdiff_t(k));
                if (confirmed >= 0) for (auto& o : candidates) std::erase(o.from, confirmed);
            } else ++k;
        }
        for (int b = 0; b < n; ++b) {
            if (was[size_t(b)] || !on(b)) continue;
            Candidate c{b, {}, t, *now[size_t(b)]};
            for (int a = 0; a < n; ++a)
                if (a != b && was[size_t(a)] && on(a) && *now[size_t(a)] == c.state)
                    if (const int i = current(a, t); i >= 0 && iv[size_t(i)].succ < 0) c.from.push_back(a);
            if (!c.from.empty()) candidates.push_back(std::move(c));
        }
    }
    for (int i = 0; i < int(iv.size()); ++i) {
        if (iv[size_t(i)].pred >= 0) continue;
        plan.chains.emplace_back();
        for (int k = i; k >= 0; k = iv[size_t(k)].succ) plan.chains.back().push_back(k);
    }
    std::sort(plan.chains.begin(), plan.chains.end(), [&](auto& a, auto& b) {
        const auto &p = iv[size_t(a[0])], &q = iv[size_t(b[0])];
        return std::pair(p.start, p.object) < std::pair(q.start, q.object);
    });
    struct Free { int64_t from; Vec3 pos; };
    std::vector<Free> voices;
    for (int c = 0; c < int(plan.chains.size()); ++c) {
        const auto& chain = plan.chains[size_t(c)];
        const auto &first = iv[size_t(chain.front())], &last = iv[size_t(chain.back())];
        const auto pos = stateAtSample(objects[size_t(first.object)], first.start).pos;
        int best = -1; double nearest = 0;
        for (int v = 0; v < int(voices.size()); ++v)
            if (voices[size_t(v)].from <= first.start)
                if (const double d = distance(voices[size_t(v)].pos, pos); best < 0 || d < nearest) { best = v; nearest = d; }
        if (best < 0) { best = int(voices.size()); voices.push_back({}); plan.voices.emplace_back(); }
        int64_t end = 0; for (int i : chain) end = std::max(end, iv[size_t(i)].end);
        plan.voices[size_t(best)].push_back(c);
        voices[size_t(best)] = {end, stateAtSample(objects[size_t(last.object)], last.end).pos};
    }
    return plan;
}
}
