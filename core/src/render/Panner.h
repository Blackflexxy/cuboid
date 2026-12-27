#pragma once
// Room-centric Cartesian amplitude panner. Speakers are grouped into height layers, layers into rows,
// and power is shared between neighbours along z, then y, then x with sin/cos laws. There are no
// angles and no distance from a centre anywhere, so every point of the cube keeps its own gains.
#include "cuboid/Render.h"
#include <span>
namespace cuboid::render {
inline constexpr int kMaxSpeakers = 20;
class Panner {
public:
    /// `speakers` is indexed by output channel; `skip` is a channel that is never panned to (the LFE).
    explicit Panner(std::span<const Vec3> speakers, int skip = -1);
    /// Writes one gain per speaker. Their squares sum to 1 (times a small level trim for size > 0).
    void gains(const Vec3& pos, double size, bool snap, float* out) const noexcept;
private:
    struct Row { int n = 0; double x[4]; int ch[4]; };
    struct Layer { int n = 0; double y[4]; Row row[4]; };
    int count = 0, layers = 0;
    double z[2] {};
    Layer layer[2];
};
}
