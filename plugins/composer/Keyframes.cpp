#include "Keyframes.h"
#include <algorithm>
#include <cmath>
#include <limits>
namespace cuboid {
static constexpr std::array<double, 5> kTol{KeyframeBuilder::kPosTolerance, KeyframeBuilder::kPosTolerance,
                                            KeyframeBuilder::kPosTolerance, KeyframeBuilder::kSizeTolerance, 0.05};
KeyframeBuilder::Values KeyframeBuilder::values(const ObjectState& s) { return {s.pos.x, s.pos.y, s.pos.z, s.size, s.gainDb}; }
int KeyframeBuilder::walls(const ObjectState& s) {
    return (s.pos.x == -1) | (s.pos.x == 1) << 1 | (s.pos.y == -1) << 2 | (s.pos.y == 1) << 3 | (s.pos.z == 0) << 4 | (s.pos.z == 1) << 5 | (s.size == 0) << 6;
}
bool KeyframeBuilder::sameFlags(const ObjectState& a, const ObjectState& b) {
    return a.active == b.active && a.snap == b.snap && a.binaural == b.binaural;
}
void KeyframeBuilder::openRun() {
    from_ = to_; fromAt_ = toAt_;
    lo_.fill(-std::numeric_limits<double>::infinity());
    hi_.fill(std::numeric_limits<double>::infinity());
}
void KeyframeBuilder::closeRun() {
    if (toAt_ > fromAt_ && !(to_ == from_)) {
        // A jump may already own this sample; samples must ascend, so start one later.
        const int64_t at = std::max(fromAt_, keys_.back().sample + 1);
        keys_.push_back({at, int32_t(std::max<int64_t>(0, toAt_ - at)), to_});
    }
    openRun();
}
void KeyframeBuilder::jump(int64_t at, const ObjectState& s) {
    if (!keys_.empty()) {
        closeRun();
        at = std::max(at, keys_.back().sample + 1);
    }
    keys_.push_back({at, 0, s});
    to_ = s; toAt_ = at;
    openRun();
}
void KeyframeBuilder::add(int64_t start, int frames, const ObjectState& begin, const ObjectState& end) {
    if (frames <= 0) return;
    if (keys_.empty() || !(begin == to_)) jump(start, begin);
    if (!sameFlags(begin, end)) { // switches at the block edge, position still ramps
        auto s = begin;
        s.active = end.active; s.snap = end.snap; s.binaural = end.binaural;
        jump(start, s);
    }
    const int64_t at = start + frames;
    if (walls(end) != walls(to_)) {
        if (toAt_ > fromAt_) closeRun(); // leaving or reaching a wall: this block stands alone
        to_ = end; toAt_ = at;
        closeRun();
        return;
    }
    const auto v = values(end);
    // Slopes from the run's start that pass within tolerance of every point so far.
    const auto old = values(from_);
    for (size_t i = 0; i < v.size(); ++i) {
        const double slope = (v[i] - old[i]) / double(at - fromAt_);
        if (slope < lo_[i] || slope > hi_[i]) { closeRun(); break; }
    }
    const auto base = values(from_);
    const double dt = double(at - fromAt_);
    for (size_t i = 0; i < v.size(); ++i) {
        lo_[i] = std::max(lo_[i], (v[i] - kTol[i] - base[i]) / dt);
        hi_[i] = std::min(hi_[i], (v[i] + kTol[i] - base[i]) / dt);
    }
    to_ = end; toAt_ = at;
}
std::vector<Keyframe> KeyframeBuilder::finish(int64_t length) {
    if (!keys_.empty()) closeRun();
    std::erase_if(keys_, [&](const Keyframe& k) { return k.sample >= length; });
    return std::move(keys_);
}
}
