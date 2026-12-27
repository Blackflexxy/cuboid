#pragma once
#include "../common/Common.h"
#include "Keyframes.h"
#include "cuboid/Dee.h"
#include "cuboid/Master.h"
#include <algorithm>
namespace cuboid {
/// Fixed when armed: which slot feeds which channel of the master.
struct TakePlan {
    struct Source { int slot = -1; uint64_t id = 0; juce::String name; int channel = 0; bool bed = false; };
    std::vector<BedChannel> bed;
    std::vector<Source> sources; ///< several may share a bed channel
    int objects = 0;
    int channels() const { return int(bed.size()) + objects; }
};
struct ExportOptions {
    juce::File file; bool adm = true;
    bool measure = false; ///< loudness, even if nothing is encoded
    std::array<bool, kDeeFormats> formats{}; ///< by DeeFormat
    std::array<int, kDeeFormats> rates{}; ///< kbps, 0 for the default
    DeeOptions dee; ///< the settings only; deeOptions() adds the files
    bool encoding() const { return std::find(formats.begin(), formats.end(), true) != formats.end(); }
    bool usesDee() const { return measure || encoding(); }
    bool operator==(const ExportOptions&) const = default;
};
/// What DEE is run with: files filled in, and without what the format of the master or a missing dee_shim rules out.
DeeOptions deeOptions(const ExportOptions&);
/// Why the chosen encodes cannot run, or empty.
juce::String encodeProblem(const ExportOptions&, double sampleRate);
/// One recording: a lock-free queue from the audio thread to a worker that writes the master and
/// then, if asked, runs DEE.
class Take : private juce::Thread {
public:
    enum class Phase { Armed, Recording, Finishing, Measuring, Encoding, Done, Failed, Cancelled };
    struct Motion { ObjectState begin, end; };
    static constexpr juce::int64 kKeepFree = 256 << 20; ///< bytes left on the disk for metadata and everyone else
    Take(TakePlan, ExportOptions, double sampleRate, juce::int64 keepFree = kKeepFree);
    static double recordableSeconds(const juce::File&, int channels, double sampleRate, juce::int64 keepFree = kKeepFree, double extraBytesPerSecond = 0);
    ~Take() override; ///< finishes a master in progress, cancels an encode
    const TakePlan& plan() const { return plan_; }
    const ExportOptions& options() const { return opt_; }
    double sampleRate() const { return rate_; }

    // Audio thread. `channels` are bed then objects, `motion` one per object.
    bool wantsAudio() const noexcept { return !stop_.load() && !cancel_.load(); }
    bool started() const noexcept { return started_.load(); }
    /// Offline this waits for space; in real time a full queue is counted and later written as silence.
    void push(juce::int64 timeline, int frames, const float* const* channels, const Motion* motion, bool offline) noexcept;
    /// Ends the recording. Real-time safe.
    void stop(bool jumped = false) noexcept { if (jumped) jumped_.store(true); stop_.store(true); }
    void noteMissing(size_t source, int frames) noexcept { missing_[source].fetch_add(frames, std::memory_order_relaxed); }
    void notePeak(size_t source, float peak) noexcept { if (peak > peaks_[source].load(std::memory_order_relaxed)) peaks_[source].store(peak, std::memory_order_relaxed); }

    // Other threads.
    void cancel() noexcept { cancel_.store(true); }
    Phase phase() const noexcept { return phase_.load(); }
    bool busy() const noexcept { return phase() < Phase::Done; }
    bool masterWritten() const noexcept { return masterWritten_.load(); }
    double progress() const noexcept { return progress_.load(); } ///< of measuring or encoding
    double seconds() const noexcept { return double(written_.load()) / rate_; }
    juce::int64 overrunFrames() const noexcept { return overrun_.load(); }
    juce::String error() const;
    juce::StringArray warnings() const; ///< includes what is known so far while recording
    void warn(const juce::String&); ///< repeated text is kept once
    int encodingIndex() const noexcept { return output_.load(); } ///< which of the chosen formats, from 0
private:
    struct Segment { juce::int64 timeline; int frames; };
    void run() override;
    void drain(MasterWriter&);
    void writeSilence(MasterWriter&, juce::int64 frames);
    void encode();
    juce::StringArray sourceReport() const;
    const TakePlan plan_; const ExportOptions opt_; const double rate_; const juce::int64 keepFree_;
    juce::AudioBuffer<float> ring_;  juce::AbstractFifo audio_;
    std::vector<Segment> segments_; std::vector<Motion> motion_; juce::AbstractFifo segs_;
    std::unique_ptr<std::atomic<juce::int64>[]> missing_;
    std::unique_ptr<std::atomic<float>[]> peaks_;
    std::atomic<bool> stop_{false}, cancel_{false}, started_{false}, quit_{false}, dead_{false}, jumped_{false}, masterWritten_{false};
    std::atomic<Phase> phase_{Phase::Armed};
    std::atomic<double> progress_{0};
    std::atomic<int> output_{0};
    std::atomic<juce::int64> written_{0}, overrun_{0};
    // Worker.
    std::vector<KeyframeBuilder> keys_;
    juce::int64 origin_ = 0, clipped_ = 0;
    mutable juce::CriticalSection text_; juce::String error_; juce::StringArray warnings_;
};
}
