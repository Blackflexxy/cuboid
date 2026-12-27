#pragma once
// Private to core/src/formats and its tests.
#include "cuboid/Master.h"
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
namespace cuboid::fmt {
namespace fs = std::filesystem;

std::string utf8(const fs::path&);
fs::path fromUtf8(std::string_view);
fs::path withSuffix(const fs::path&, const char* suffix); ///< appends, unlike replace_extension
[[noreturn]] void fail(const std::string&);

// Numbers. printf and strtod follow the host's locale (a decimal comma breaks both formats), so neither is used.
std::string fixed(double v, int decimals);   ///< fixed point, at most 12 decimals, never "-0"
std::string compact(double v, int decimals); ///< the same without trailing zeros
double number(std::string_view);             ///< also reads YAML's .inf / -.inf; throws on junk

template <class T> void putLe(std::string& s, T v, int bytes) { for (int i = 0; i < bytes; ++i) s += char(uint64_t(v) >> (8 * i)); }
template <class T> void putBe(std::string& s, T v, int bytes) { for (int i = bytes; i--;) s += char(uint64_t(v) >> (8 * i)); }
uint64_t getLe(const char*, int bytes) noexcept;
uint64_t getBe(const char*, int bytes) noexcept;

/// An output file that is written next to its final name and only takes that name on commit(),
/// so a failed bounce neither leaves debris nor damages the previous master.
class OutFile {
public:
    ~OutFile() { discard(); }
    void open(const fs::path& final);
    void write(std::string_view);
    void overwrite(uint64_t pos, std::string_view); ///< patches earlier bytes, then returns to the end
    uint64_t size() const { return size_; }
    void close();  ///< flushes, throws if the disk did not take it
    void commit(); ///< close() must have succeeded
    void discard() noexcept;
private:
    fs::path final_, part_; std::ofstream f_; uint64_t size_ = 0;
};

/// Interleaves and converts planar float to 24-bit little-endian, clipping.
void pack24(const float* const* in, int channels, int frames, std::string& out);

struct PcmLayout {
    uint64_t offset = 0; int64_t frames = 0; int channels = 0, bits = 24; bool isFloat = false, bigEndian = false;
    int frameBytes() const { return channels * bits / 8; }
};
/// Interleaved PCM in a file. `map[i]` is the file channel that output channel i comes from.
class PcmSource {
public:
    void open(const fs::path&, PcmLayout, std::vector<int> map);
    int read(int64_t start, float* const* out, int frames);
private:
    std::ifstream f_; PcmLayout l_; std::vector<int> map_; std::vector<char> buf_;
};

/// The keyframes to store for a track. Always starts at sample 0.
///
/// DEE and the Dolby conversion tool ignore DAMF rampLength and ADM interpolationLength: an object just
/// arrives within a few milliseconds of the event. So a long ramp is stored as many small ones. Readers that do
/// honour ramps still get exactly the same line.
std::vector<Keyframe> storedKeys(const ObjectTrack&, int64_t length, uint32_t sampleRate);

Vec3 speakerPosition(BedChannel) noexcept; ///< LFE is at floor level, z -1, as Dolby writes it
/// Adds a bed channel. A second bed's channels become static objects; returns the object index, or -1 for the bed.
int addBedChannel(Scene&, BedChannel);

inline constexpr uint64_t kRiffLimit = 0xffffffffu;
/// Everything before the samples. RF64 with a ds64 chunk if a size passes `limit`; the length never changes.
/// RF64 and not BW64, because Dolby's tools reject the BW64 tag.
std::string wavHeader(uint64_t fileBytes, uint64_t dataBytes, int64_t frames, uint32_t sampleRate, int channels,
                      uint64_t limit = kRiffLimit);
std::unique_ptr<MasterWriter> makeAdmWriter(uint64_t riffLimit);

std::unique_ptr<MasterReader> openDamf(const fs::path&);
std::unique_ptr<MasterReader> openAdm(const fs::path&);
}
