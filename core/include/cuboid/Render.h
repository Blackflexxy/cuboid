#pragma once
// Real-time monitoring renderers. process() must not allocate, lock or throw.
#include "cuboid/Scene.h"
#include <memory>
#include <span>
namespace cuboid {
enum class Layout { Binaural, Stereo, L5_1, L7_1, L5_1_4, L7_1_4, L9_1_6 };
int channelCount(Layout) noexcept;
/// L R C LFE Ls Rs [Lrs Rrs] [Lw Rw] then heights front to back, L before R.
std::span<const Vec3> speakerPositions(Layout) noexcept;
struct BlockObject { const float* audio; ObjectState begin, end; }; ///< interpolate across the block
struct BlockInput { const float* bed[kMaxBedChannels] = {}; /* by BedChannel; null = silent */ std::span<const BlockObject> objects; };
struct Renderer {
    virtual ~Renderer() = default;
    virtual void prepare(double sampleRate, int maxBlock) = 0;
    virtual void reset() noexcept = 0;
    /// Overwrites `out`, channelCount(layout) channels.
    virtual void process(const BlockInput&, float* const* out, int frames) noexcept = 0;
};
std::unique_ptr<Renderer> makeRenderer(Layout);
}
