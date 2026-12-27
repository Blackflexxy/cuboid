#pragma once
#include "../common/Common.h"
#include "HostAutomation.h"
#include "cuboid/Bus.h"
namespace cuboid {
struct StereoPair { Vec3 left, right; };
/// L and R placed `width` either side of `centre`, each clamped to the room on its own.
StereoPair spread(Vec3 centre, double width) noexcept;

class SenderProcessor : public juce::AudioProcessor, private juce::Timer {
public:
    SenderProcessor();
    ~SenderProcessor() override;
    juce::AudioProcessorValueTreeState params;
    // Not automatable. Message thread.
    juce::String session() const, name() const;
    juce::uint32 colour() const;
    void setSession(const juce::String&);
    void setName(const juce::String&); ///< empty: follow the host's track name
    void setColour(juce::uint32);
    juce::ValueTree ui() { return params.state.getOrCreateChildWithName("ui", nullptr); }
    juce::String status() const; ///< empty when connected
    int slotCount() const;       ///< bus slots currently held
    /// Two objects, left and right. With mono() the input is summed into one, which is what a host needs whose
    /// tracks always have two channels.
    bool stereo() const { return getMainBusNumInputChannels() > 1 && !mono(); }
    bool mono() const { return mono_.load(); }
    void setMono(bool);
    /// Points for the next processBlock(). Filled by the VST3 wrapper; tests fill it themselves.
    HostAutomation& automation() { return automation_; }
    juce::VST3ClientExtensions* getVST3ClientExtensions() override { return vst3_.get(); }
    ObjectState currentState() const noexcept; ///< before the stereo spread
    /// Brings the bus registration up to date with the settings. Any thread but audio.
    void refresh();

    const juce::String getName() const override { return "Cuboid Sender"; }
    void prepareToPlay(double, int) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void updateTrackProperties(const TrackProperties&) override;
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
    struct Link { std::vector<std::unique_ptr<BusWriter>> writers; };
    void timerCallback() override { refresh(); }
    std::array<SourceInfo, 2> wanted(int& count) const;
    struct Moment { ObjectState state; double gainDb = 0, width = 1; };
    Moment momentAt(int sample, int frames, const Moment& from, const Moment& to) const noexcept;
    void publish(Link&, const juce::AudioBuffer<float>&, int start, int frames, Transport, const Moment& a, const Moment& b) noexcept;

    mutable juce::CriticalSection lock_; ///< guards everything below but the audio-thread part
    juce::String session_{"default"}, name_, trackName_, joined_, status_;
    juce::uint32 colour_, trackColour_ = 0;
    bool customColour_ = false;
    uint64_t id_;
    std::array<SourceInfo, 2> sent_;
    std::chrono::steady_clock::time_point retry_{};
    RtSwap<Link> link_;

    std::atomic<bool> mono_{false};
    std::atomic<float>*x_, *y_, *z_, *size_, *gain_, *width_, *snap_, *binaural_, *assign_, *output_;
    // Audio thread.
    juce::AudioBuffer<float> scratch_;
    Moment last_; float lastPass_ = 0;
    HostAutomation automation_; std::array<int, HostAutomation::kMaxCuts> cuts_{};
    std::unique_ptr<juce::VST3ClientExtensions> vst3_;
    juce::int64 expected_ = 0; bool wasPlaying_ = false, fresh_ = true;
};
}
