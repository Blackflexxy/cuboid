#pragma once
// Streaming master file I/O. Not real-time safe: call from a worker or an offline bounce.
#include "cuboid/Scene.h"
#include <filesystem>
#include <memory>
#include <vector>
namespace cuboid {
/// Audio is pushed while bouncing; metadata is only needed at the end. All methods but abort() throw on error.
struct MasterWriter {
    virtual ~MasterWriter() = default;
    virtual void open(const std::filesystem::path&, uint32_t sampleRate, int channels) = 0;
    /// Planar float, bed then objects. Stored as 24-bit.
    virtual void write(const float* const* channels, int frames) = 0;
    /// Sets the length from the frames written, validates, writes metadata, closes.
    virtual void finish(Scene) = 0;
    /// Closes and deletes partial output.
    virtual void abort() noexcept = 0;
};
/// Where the samples are, for hosts that play the file themselves.
struct MasterAudio { std::filesystem::path file; int fileChannels = 0; std::vector<int> channels; /* file channel of each scene channel, from 0 */ };
struct MasterReader {
    virtual ~MasterReader() = default;
    virtual const Scene& scene() const = 0;
    virtual const MasterAudio& audio() const = 0;
    /// Returns frames read, 0 at the end.
    virtual int read(int64_t start, float* const* channels, int frames) = 0;
};
std::unique_ptr<MasterWriter> makeDamfWriter(); ///< X.atmos + X.atmos.metadata + X.atmos.audio
std::unique_ptr<MasterWriter> makeAdmWriter();  ///< X.wav, ADM BWF / BW64
std::unique_ptr<MasterReader> openMaster(const std::filesystem::path&); ///< by content; .atmos or ADM .wav
}
