#pragma once
#include "cuboid/Scene.h"
#include <array>
namespace cuboid {
/// Turns contiguous per-block states into sparse keyframes in constant memory per run.
/// Motion that stays within the tolerance of a straight line becomes one ramp. Points where the
/// source reaches or leaves a wall, floor or ceiling are always kept, so corners stay exact.
class KeyframeBuilder {
public:
    static constexpr double kPosTolerance = 0.001, kSizeTolerance = 0.002;
    /// Blocks must follow one another; `begin` differing from the last `end` is a jump.
    void add(int64_t start, int frames, const ObjectState& begin, const ObjectState& end);
    /// Nothing is known for a while: stay put. Ignored before the first block.
    void hold(int64_t start, int64_t frames) { while (!keys_.empty() && frames > 0) { const int n = int(frames < 1 << 30 ? frames : 1 << 30); add(start, n, to_, to_); start += n; frames -= n; } }
    std::vector<Keyframe> finish(int64_t length);
private:
    using Values = std::array<double, 5>; // x y z size gain
    static Values values(const ObjectState&);
    static int walls(const ObjectState&);
    static bool sameFlags(const ObjectState&, const ObjectState&);
    void jump(int64_t at, const ObjectState&);
    void openRun();
    void closeRun();
    std::vector<Keyframe> keys_;
    ObjectState from_, to_; int64_t fromAt_ = 0, toAt_ = 0;
    Values lo_{}, hi_{};
};
}
