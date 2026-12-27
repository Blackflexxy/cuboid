#pragma once
// Parameter points inside one block. JUCE's VST3 wrapper keeps only the last point of a block, which would smear
// every jump over the whole block, so SenderVst3 also records them here. No allocation, audio thread only.
#include <algorithm>
#include <array>
namespace cuboid {
class HostAutomation {
public:
    enum Lane { X, Y, Z, Size, Gain, Width, Snap, Lanes };
    static constexpr int kMaxPoints = 64;
    void clear() noexcept { for (auto& l : lanes_) l.count = 0; }
    /// Points of a lane come in time order.
    void add(int lane, int offset, double value) noexcept {
        auto& l = lanes_[size_t(lane)];
        offset = std::max(0, offset);
        if (l.count && l.at[size_t(l.count - 1)] >= offset) { // two values at one sample: a jump
            const int before = l.count > 1 ? l.at[size_t(l.count - 2)] : -1;
            if (before >= offset - 1) { l.value[size_t(l.count - 1)] = value; return; }
            l.at[size_t(l.count - 1)] = offset - 1;
        }
        if (l.count == kMaxPoints) --l.count; // the end value matters most
        l.at[size_t(l.count)] = offset; l.value[size_t(l.count++)] = value;
    }
    bool has(int lane) const noexcept { return lanes_[size_t(lane)].count > 0; }
    /// A single point at the start of the block comes from a host that automates once per block. The value is then
    /// approached over the block, as without this class.
    bool inside(int lane) const noexcept { const auto& l = lanes_[size_t(lane)]; return l.count > 1 || (l.count == 1 && l.at[0] > 0); }
    double first(int lane) const noexcept { return lanes_[size_t(lane)].value[0]; }
    /// A point at `offset` is reached after that sample is done, at offset + 1, so that blocks join without steps.
    /// `s` is 0..frames; `from` and `to` are the values at the ends of a block without points inside.
    double at(int lane, int s, int frames, double from, double to) const noexcept {
        const auto& l = lanes_[size_t(lane)];
        if (!inside(lane)) return s <= 0 ? from : s >= frames ? to : from + (to - from) * double(s) / frames;
        int t0 = 0; double v0 = from;
        for (size_t i = 0; i < size_t(l.count); ++i) {
            const int t1 = l.at[i] + 1;
            if (s < t1) return v0 + (l.value[i] - v0) * double(s - t0) / double(t1 - t0);
            t0 = t1; v0 = l.value[i];
        }
        return v0;
    }
    /// The same for a switch: it changes at its point.
    bool on(int lane, int s, bool from, bool to) const noexcept {
        const auto& l = lanes_[size_t(lane)];
        if (!inside(lane)) return to;
        for (size_t i = 0; i < size_t(l.count); ++i) { if (s < l.at[i] + 1) return from; from = l.value[i] > 0.5; }
        return from;
    }
    /// Where the block has to be divided, ascending, ending with `frames`. Returns the number of entries.
    static constexpr int kMaxCuts = Lanes * kMaxPoints * 2 + 1;
    int cuts(int frames, std::array<int, kMaxCuts>& out) const noexcept {
        size_t n = 0;
        for (int k = 0; k < Lanes; ++k) if (inside(k))
            for (size_t i = 0; i < size_t(lanes_[size_t(k)].count); ++i) {
                const int o = lanes_[size_t(k)].at[i];
                if (o + 1 < frames) out[n++] = o + 1;
                if (k == Snap && o > 0 && o < frames) out[n++] = o;
            }
        std::sort(out.begin(), out.begin() + std::ptrdiff_t(n));
        n = size_t(std::unique(out.begin(), out.begin() + std::ptrdiff_t(n)) - out.begin());
        out[n++] = frames;
        return int(n);
    }
private:
    struct Points { int count = 0; std::array<int, kMaxPoints> at; std::array<double, kMaxPoints> value; };
    std::array<Points, Lanes> lanes_;
};
}
