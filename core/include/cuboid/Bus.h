#pragma once
// Sender -> Composer audio and metadata, across processes (hosts may isolate plugins).
// Audio is indexed by host timeline sample, so hosts that process tracks ahead still line up.
#include "cuboid/Scene.h"
#include <chrono>
#include <memory>
#include <optional>
#include <string>
namespace cuboid {
inline constexpr int kBusSlots = kMaxChannels;
struct SourceInfo { std::string name; uint64_t instanceId = 0; int bedChannel = -1; /* BedChannel, or -1 = object */ uint32_t colour = 0; };
/// One mono source. A stereo sender owns two. publish() is real-time safe.
struct BusWriter {
    virtual ~BusWriter() = default; ///< releases the slot
    virtual int slot() const noexcept = 0;
    virtual void setInfo(const SourceInfo&) = 0;
    /// `timeline` is the host position; when stopped pass playing=false and any value.
    virtual void publish(int64_t timeline, bool playing, const float* audio, int frames, const ObjectState& begin, const ObjectState& end) noexcept = 0;
};
enum class BusRead { Ok, Missing /* output is silence */ };
struct BusReader {
    virtual ~BusReader() = default;
    virtual std::optional<SourceInfo> source(int slot) const = 0; ///< message thread
    virtual bool isLive(int slot) const noexcept = 0;
    /// wait > 0 only for offline rendering, where a source may still be on its way.
    virtual BusRead read(int slot, int64_t timeline, bool playing, float* audio, int frames, ObjectState& begin, ObjectState& end, std::chrono::microseconds wait = {}) noexcept = 0;
};
/// Session names let several projects run at once. Both return null, with a reason, when shared memory is refused.
std::unique_ptr<BusWriter> joinBus(const std::string& session, const SourceInfo&, std::string* error = nullptr);
std::unique_ptr<BusReader> openBus(const std::string& session, std::string* error = nullptr);
}
