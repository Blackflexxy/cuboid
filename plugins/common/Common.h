#pragma once
#include "RtSwap.h"
#include "cuboid/Path.h"
#include "cuboid/Scene.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <array>
namespace cuboid {
inline constexpr std::array<juce::uint32, 8> kPalette{
    0xffe0a458, 0xff6fb3b8, 0xffc97b84, 0xff8fb56a, 0xff9d8ec7, 0xffd0c36a, 0xff6d9bd1, 0xffc98fb8};
/// Names of the assignment choices: 0 = object, 1 + BedChannel = bed.
inline juce::StringArray assignNames() {
    juce::StringArray a{"Object"};
    for (int i = 0; i < kMaxBedChannels; ++i) a.add(juce::String("Bed ") + damfName(BedChannel(i)));
    return a;
}
inline std::filesystem::path toPath(const juce::File& f) { return fromUtf8(f.getFullPathName().toStdString()); }
/// Never "-0.0".
inline juce::String plainNumber(float v, int decimals) {
    const auto s = juce::String(v, decimals);
    return s.containsAnyOf("123456789") ? s : juce::String(0.0, decimals);
}
inline double lerp(double a, double b, double f) noexcept { return f <= 0 ? a : f >= 1 ? b : a + (b - a) * f; }
inline ObjectState lerpState(const ObjectState& a, const ObjectState& b, double f) noexcept {
    ObjectState s = b;
    s.pos = {lerp(a.pos.x, b.pos.x, f), lerp(a.pos.y, b.pos.y, f), lerp(a.pos.z, b.pos.z, f)};
    s.size = lerp(a.size, b.size, f);
    s.gainDb = lerp(a.gainDb, b.gainDb, f);
    return s;
}
/// Hosts that derive the sample position from beats can be off by this much without having moved.
inline constexpr int kPositionJitter = 2;
/// Host transport for one block. Without a position the bus runs free.
struct Transport { juce::int64 sample = 0; bool playing = false; };
inline Transport transportOf(juce::AudioPlayHead* head, double sampleRate) noexcept {
    if (head)
        if (auto p = head->getPosition()) {
            if (auto s = p->getTimeInSamples()) return {*s, p->getIsPlaying()};
            if (auto t = p->getTimeInSeconds()) return {juce::int64(std::llround(*t * sampleRate)), p->getIsPlaying()};
        }
    return {};
}
/// Fixed audio-rate gain ramp over one block.
inline void applyRamp(float* d, int n, float from, float to) noexcept {
    if (from == to) { if (to != 1.0f) juce::FloatVectorOperations::multiply(d, to, n); return; }
    const float step = (to - from) / float(n);
    for (int i = 0; i < n; ++i) d[i] *= from + step * float(i + 1);
}
}
