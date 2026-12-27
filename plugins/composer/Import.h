#pragma once
// "Import master...": builds tracks in the open REAPER project through the functions REAPER gives its VST3 plugins.
#include "cuboid/Import.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <functional>
#include <thread>
class MediaTrack; class ReaProject; class MediaItem; class MediaItem_Take; class PCM_source; class TrackEnvelope;
namespace cuboid {
class ComposerProcessor;
/// Signatures as in reaper_plugin_functions.h. Null when this REAPER does not have the function.
struct ReaperApi {
#define CUBOID_REAPER_API(F) \
    F(ReaProject*, EnumProjects, (int, char*, int)) F(void, GetProjectPathEx, (ReaProject*, char*, int)) \
    F(double, GetCursorPositionEx, (ReaProject*)) F(double, GetSetProjectInfo, (ReaProject*, const char*, double, bool)) \
    F(void, Undo_BeginBlock2, (ReaProject*)) F(void, Undo_EndBlock2, (ReaProject*, const char*, int)) \
    F(void, PreventUIRefresh, (int)) F(void, TrackList_AdjustWindows, (bool)) F(void, UpdateArrange, ()) \
    F(int, CountTracks, (ReaProject*)) F(MediaTrack*, GetTrack, (ReaProject*, int)) F(void, DeleteTrack, (MediaTrack*)) \
    F(bool, GetTrackStateChunk, (MediaTrack*, char*, int, bool)) F(bool, SetTrackStateChunk, (MediaTrack*, const char*, bool)) \
    F(int, TrackFX_AddByName, (MediaTrack*, const char*, bool, int)) F(int, TrackFX_GetCount, (MediaTrack*)) \
    F(TrackEnvelope*, GetFXEnvelope, (MediaTrack*, int, int, bool)) F(int, CountEnvelopePoints, (TrackEnvelope*)) \
    F(int, CountTrackMediaItems, (MediaTrack*)) F(MediaItem*, GetTrackMediaItem, (MediaTrack*, int)) \
    F(MediaItem_Take*, GetActiveTake, (MediaItem*)) F(PCM_source*, GetMediaItemTake_Source, (MediaItem_Take*)) \
    F(int, GetMediaSourceNumChannels, (PCM_source*)) F(double, GetMediaItemTakeInfo_Value, (MediaItem_Take*, const char*))
/// One of the first two is needed; the last only builds waveforms.
#define CUBOID_REAPER_API_OPTIONAL(F) \
    F(void, InsertTrackInProject, (ReaProject*, int, int)) F(void, InsertTrackAtIndex, (int, bool)) F(void, Main_OnCommandEx, (int, int, ReaProject*))
#define CUBOID_FIELD(R, name, args) R (*name) args = nullptr;
    CUBOID_REAPER_API(CUBOID_FIELD) CUBOID_REAPER_API_OPTIONAL(CUBOID_FIELD)
#undef CUBOID_FIELD
    ReaProject* project = nullptr;
    /// Throws, naming the first function that is missing.
    static ReaperApi load(const std::function<void*(const char*)>& get, ReaProject* project);
};
/// Adds the plan's tracks after the existing ones, in one undo step. `at` is in seconds. Message thread. Throws after
/// removing whatever it had added. Returns what the user should know, including anything REAPER did not take over.
std::vector<std::string> buildInReaper(const ReaperApi&, const ImportPlan&, double at);

/// Gets hold of REAPER's functions. In other hosts, and as an Audio Unit, available() stays false.
class ReaperHost : public juce::VST3ClientExtensions {
public:
    ~ReaperHost() override;
    void setIHostApplication(Steinberg::FUnknown*) override;
    bool available() const { return host_ != nullptr; }
    ReaperApi api() const;
private:
    void* host_ = nullptr;
};

class ImportButton : public juce::TextButton, private juce::Timer {
public:
    ImportButton(ComposerProcessor&, ReaperHost&);
    ~ImportButton() override;
    void clicked() override;
private:
    void choose(ImportLayout);
    void start(const juce::File&, ImportLayout);
    void finish();
    void timerCallback() override;
    ComposerProcessor& p_; ReaperHost& host_;
    std::unique_ptr<juce::FileChooser> chooser_;
    std::thread worker_; std::atomic<bool> cancel_{false}, done_{false}; std::atomic<double> progress_{0};
    ImportPlan plan_; juce::String error_; double at_ = 0;
};
}
