#pragma once
// Original compact headphone model: a rigid-sphere head (arrival time and high-frequency shadow per ear),
// three broad pinna-like filters for height and front/back, and a small synthetic room.
// THIS IS NOT DOLBY'S BINAURAL RENDERER, nor derived from it or from any measured HRTF set. It gives a
// believable direction and distance while mixing; it does not predict how a Dolby decoder will sound.
#include "Panner.h"
#include <array>
#include <vector>
namespace cuboid::render {
/// Virtual loudspeakers on the walls of the cube itself, ceiling corners included, so that positions which
/// share one speaker in a 7.1.4 room are still told apart on headphones.
inline constexpr std::array<Vec3, 17> kVirtual {{
    {-1, 1, 0}, {1, 1, 0}, {0, 1, 0}, {-1, .5, 0}, {1, .5, 0}, {-1, 0, 0}, {1, 0, 0}, {-1, -1, 0}, {1, -1, 0}, {0, -1, 0},
    {-1, 1, 1}, {1, 1, 1}, {-1, 0, 1}, {1, 0, 1}, {0, 0, 1}, {-1, -1, 1}, {1, -1, 1}}};
inline constexpr std::array<Vec3, 8> kCorners {{
    {-1, 1, 0}, {1, 1, 0}, {-1, -1, 0}, {1, -1, 0}, {-1, 1, 1}, {1, 1, 1}, {-1, -1, 1}, {1, -1, 1}}};

class Binaural {
public:
    static constexpr int kInputs = int(kVirtual.size() + kCorners.size());
    void prepare(double sampleRate, int maxBlock);
    void reset() noexcept;
    /// in: the direct buses in kVirtual order, then the room sends in kCorners order. Overwrites l and r.
    void process(const float* const* in, float* l, float* r, int n) noexcept;
private:
    struct Biquad {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, s1 = 0, s2 = 0;
        float run(float x) noexcept { const float y = b0 * x + s1; s1 = b1 * x - a1 * y + s2; s2 = b2 * x - a2 * y; return y; }
    };
    struct Ear { int delay = 0; float tap[4] {}, b0 = 1, b1 = 0, a1 = 0, x1 = 0, y1 = 0; };
    struct Voice { Biquad pinna[3]; Ear ear[2]; std::vector<float> buf; };
    struct Tap { int delay[2]; float gain[2]; };
    struct Corner { std::array<Tap, 6> tap {}; std::vector<float> buf; float lp = 0; };
    struct Line { std::vector<float> buf; int pos = 0; float gain = 0, lp = 0; };
    void late(float* l, float* r, int n) noexcept;

    int block = 0, voiceHist = 0, cornerHist = 0, preDelay = 0;
    float wallPole = 0, dampPole = 0, lateGain = 1;
    std::array<Voice, kVirtual.size()> voices;
    std::array<Corner, kCorners.size()> corners;
    std::array<Line, 8> lines;
};
}
