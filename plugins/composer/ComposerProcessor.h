#pragma once
#include "Import.h"
#include "Take.h"
#include "cuboid/Bus.h"
#include "cuboid/Render.h"
#include <map>
namespace cuboid {
struct SourceMix { bool mute = false, solo = false; float levelDb = 0; };
struct SourceView { int slot = -1; SourceInfo info; SourceMix mix; ObjectState state; float peak = 0; };

class ComposerProcessor : public juce::AudioProcessor, private juce::Timer {
public:
    ComposerProcessor();
    ~ComposerProcessor() override;
    juce::AudioProcessorValueTreeState params;
    ReaperHost& reaper() { return reaper_; }
    juce::VST3ClientExtensions* getVST3ClientExtensions() override { return &reaper_; }
    juce::ValueTree ui() { return params.state.getOrCreateChildWithName("ui", nullptr); }

    // Not for the audio thread.
    juce::String session() const;
    void setSession(const juce::String&);
    juce::String status() const; ///< bus error, or empty
    std::vector<SourceView> sources();
    void setMix(uint64_t id, SourceMix);
    ExportOptions exportOptions() const;
    void setExportOptions(const ExportOptions&);
    /// Starts waiting for the transport. Returns the reason when it cannot.
    juce::String arm();
    void stopTake();   ///< ends the recording and writes the master
    void cancelTake(); ///< drops the recording, or stops the encode
    struct TakeStatus { Take::Phase phase; double progress, seconds; juce::int64 overrun; int channels, objects; juce::String error; juce::StringArray warnings; bool masterWritten; ExportOptions options; int encoding = 0; };
    std::optional<TakeStatus> takeStatus() const;
    /// Reads the bus this many samples late and reports it as latency, for hosts that run the Composer
    /// before the Senders. The master stays on the true timeline. Ignored while recording.
    void setLookahead(int samples);
    int lookahead() const { return lookahead_.load(); }
    double recordableSeconds() const; ///< free disk space for the chosen file and its encodes; negative when unknown
    /// What is really being heard: the chosen layout, or binaural when the output is too narrow.
    Layout activeLayout() const;
    bool layoutFellBack() const;
    /// Follows the bus, settings and layout. Any thread but audio; also runs on a timer.
    void refresh() { refresh(false); }

    const juce::String getName() const override { return "Cuboid Composer"; }
    void prepareToPlay(double, int) override;
    void releaseResources() override;
    void setNonRealtime(bool) noexcept override;
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    double getTailLengthSeconds() const override { return 0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;
private:
    static constexpr int kMaxOut = 16, kTakeGrid = 64;
    struct Monitor {
        std::unique_ptr<Renderer> renderer; Layout wanted, layout; juce::AudioChannelSet bus;
        int channels = 0; std::array<int, kMaxOut> dest{};
    };
    struct Slot { // message thread writes the first group, audio thread the second
        std::atomic<uint64_t> id{0}; std::atomic<int> bed{-1}; std::atomic<bool> live{false}, heard{true}; std::atomic<float> gain{1};
        std::atomic<float> x{0}, y{0}, z{0}, size{0}, peak{0};
    };
    struct Heard { ObjectState last; float gain = 1, solo = 1; bool stalled = false, known = false; };
    void timerCallback() override;
    bool armSeen_ = false;
    void refresh(bool aboutToRun);
    void updateMonitor(bool force);
    TakePlan planTake() const;
    void updateTake(bool aboutToRun);
    // Audio thread, or any one thread while audio is stopped.
    void gather(BusReader*, int frames, juce::int64 at, bool playing) noexcept; ///< reads every slot once
    void record(Take&, int frames, juce::int64 at) noexcept;
    int takeStep(const Take&, int frames, juce::int64 at) const noexcept;
    void endPass(BusReader*, Take*, bool jumped) noexcept;
    void render(Monitor&, bool haveBus, int frames) noexcept;

    ReaperHost reaper_;
    mutable juce::CriticalSection lock_;
    juce::String session_{"default"}, opened_, status_;
    std::map<uint64_t, SourceMix> mix_;
    std::vector<SourceView> sources_;
    ExportOptions export_;
    std::chrono::steady_clock::time_point retry_{};
    double rate_ = 0;
    RtSwap<BusReader> bus_; RtSwap<Monitor> monitor_; RtSwap<Take> take_;
    std::array<Slot, kBusSlots> slots_;
    std::atomic<bool> offlineEnded_{false}; int endedTicks_ = 0;
    std::atomic<int> lookahead_{0};
    std::atomic<float>*layout_, *level_, *input_;

    // Audio thread.
    int maxBlock_ = 0;
    juce::AudioBuffer<float> audio_, bed_, recBed_, out_, in_;
    std::array<Heard, kBusSlots> heard_;
    std::array<ObjectState, kBusSlots> begin_, end_;
    std::array<bool, kBusSlots> got_{};
    std::array<BlockObject, kBusSlots> objects_{};
    std::array<float, kBusSlots> peak_{};
    std::array<Take::Motion, kMaxChannels> motion_;
    std::array<const float*, kMaxChannels> takeAudio_{};
    float lastLevel_ = 1, lastInput_ = 0;
    juce::int64 expected_ = 0, readNext_ = 0, playStart_ = 0, takeOrigin_ = 0;
    bool wasPlaying_ = false;
};
}
