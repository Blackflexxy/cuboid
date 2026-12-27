#pragma once
// Shared scene model. Room-centric Cartesian, never polar:
//   x -1 left .. 1 right, y -1 back .. 1 front, z 0 ear level .. 1 ceiling.
// The whole cube is reachable. Nothing may normalise a position to a sphere.
#include <cstdint>
#include <string>
#include <vector>
namespace cuboid {
struct Vec3 { double x = 0, y = 1, z = 0; bool operator==(const Vec3&) const = default; };
enum class BinauralMode : int32_t { Undefined, Off, Near, Mid, Far };
struct ObjectState {
    Vec3 pos; double size = 0; /* 0..1 */ double gainDb = 0; /* <= -100 means silent */
    bool active = true, snap = false; BinauralMode binaural = BinauralMode::Undefined;
    bool operator==(const ObjectState&) const = default;
};
/// At `sample` the object starts moving to `state`, linearly, arriving `ramp` samples later.
struct Keyframe { int64_t sample = 0; int32_t ramp = 0; ObjectState state; };
struct ObjectTrack { std::string name; std::vector<Keyframe> keys; /* ascending by sample */ };
enum class BedChannel : int32_t { L, R, C, LFE, Lss, Rss, Lrs, Rrs, Lts, Rts };
inline constexpr int kMaxObjects = 118, kMaxBedChannels = 10, kMaxChannels = 128;
const char* damfName(BedChannel) noexcept;
Vec3 clampToRoom(Vec3) noexcept;
struct Scene {
    std::string name; uint32_t sampleRate = 48000; int64_t lengthSamples = 0; double fps = 24;
    std::vector<BedChannel> bed; std::vector<ObjectTrack> objects;
    /// Audio channel order everywhere: bed channels, then objects.
    int channelCount() const { return int(bed.size() + objects.size()); }
};
/// Interpolated state (pos, size and gain ramp; the rest switches at the keyframe).
ObjectState stateAt(const ObjectTrack&, int64_t sample) noexcept;
/// Throws std::runtime_error describing the first problem.
void validate(const Scene&);
}
