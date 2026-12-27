#include "Import.h"
#include "ComposerProcessor.h"
JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE("-Wshadow-field-in-constructor", "-Wnon-virtual-dtor", "-Wpragma-pack", "-Wextra-semi")
#include <pluginterfaces/base/funknown.h>
namespace {
/// Published by Cockos in reaper_vst3_interfaces.h.
struct IReaperHostApplication : Steinberg::FUnknown {
    virtual void* PLUGIN_API getReaperApi(const char* name) = 0;
    virtual void* PLUGIN_API getReaperParent(Steinberg::uint32 what) = 0; ///< 3 = project
    virtual void* PLUGIN_API reaperExtended(Steinberg::uint32 call, void*, void*, void*) = 0;
};
const Steinberg::TUID kReaperIid = INLINE_UID(0x79655E36, 0x77EE4267, 0xA573FEF7, 0x4912C27C);
}
JUCE_END_IGNORE_WARNINGS_GCC_LIKE
namespace cuboid {
using namespace juce;
ReaperApi ReaperApi::load(const std::function<void*(const char*)>& get, ReaProject* project) {
    ReaperApi a;
#define CUBOID_NEED(R, name, args) a.name = reinterpret_cast<R (*) args>(get(#name)); if (!a.name) throw std::runtime_error("This version of REAPER is too old: it has no " #name ".");
#define CUBOID_TRY(R, name, args) a.name = reinterpret_cast<R (*) args>(get(#name));
    CUBOID_REAPER_API(CUBOID_NEED) CUBOID_REAPER_API_OPTIONAL(CUBOID_TRY)
#undef CUBOID_NEED
#undef CUBOID_TRY
    auto* active = a.EnumProjects(-1, nullptr, 0);
    a.project = project ? project : active;
    if (!a.InsertTrackInProject && !a.InsertTrackAtIndex) throw std::runtime_error("This version of REAPER is too old: it has no InsertTrackAtIndex.");
    if (!a.InsertTrackInProject && a.project != active) throw std::runtime_error("Bring this project's tab to the front first.");
    return a;
}
static std::string chunkOf(const ReaperApi& a, MediaTrack* t) {
    std::string s;
    for (size_t size = 1 << 16; size <= size_t(1) << 26; size *= 4) {
        s.assign(size, '\0');
        if (!a.GetTrackStateChunk(t, s.data(), int(size), false)) return {};
        s.resize(std::strlen(s.c_str()));
        if (s.size() + 2 < size) return s;
    }
    return {};
}
/// How this REAPER writes our Sender, taken from a fresh instance.
static ReaperFx senderFx(const std::string& chunk) {
    std::vector<std::string> lines; std::istringstream in(chunk);
    for (std::string l; std::getline(in, l);) { const auto a = l.find_first_not_of(" \t"), b = l.find_last_not_of(" \t\r"); if (a != l.npos) lines.push_back(l.substr(a, b - a + 1)); }
    for (size_t i = 0; i + 1 < lines.size(); ++i) if (lines[i].starts_with("<VST ")) return {lines[i], lines[i + 1]};
    return {};
}
std::vector<std::string> buildInReaper(const ReaperApi& a, const ImportPlan& plan, double at) {
    auto notes = plan.warnings;
    const int base = a.CountTracks(a.project);
    auto insert = [&](int index) {
        if (a.InsertTrackInProject) a.InsertTrackInProject(a.project, index, 0); else a.InsertTrackAtIndex(index, false);
        auto* t = a.CountTracks(a.project) == index + 1 ? a.GetTrack(a.project, index) : nullptr;
        if (!t) throw std::runtime_error("REAPER did not add a track.");
        return t;
    };
    a.Undo_BeginBlock2(a.project); a.PreventUIRefresh(1);
    auto close = [&](const char* name, int flags) { a.PreventUIRefresh(-1); a.TrackList_AdjustWindows(false); a.UpdateArrange(); a.Undo_EndBlock2(a.project, name, flags); };
    try {
        auto* first = insert(base);
        if (a.TrackFX_AddByName(first, "VST3:Cuboid Sender (Cuboid)", false, -1) < 0) throw std::runtime_error("REAPER does not know Cuboid Sender. Install its VST3 and let REAPER scan for plugins.");
        ReaperChunkOptions opt; opt.at = at; opt.sender = senderFx(chunkOf(a, first));
        if (opt.sender.line.empty()) throw std::runtime_error("REAPER did not describe Cuboid Sender as a VST3.");
        int incomplete = 0;
        for (size_t i = 0; i < plan.tracks.size(); ++i) {
            const auto& want = plan.tracks[i];
            auto* t = i == 0 ? first : insert(base + int(i));
            if (!a.SetTrackStateChunk(t, reaperTrack(plan, i, opt).c_str(), false)) throw std::runtime_error("REAPER refused the track \"" + want.name + "\".");
            // SetTrackStateChunk() says yes to nearly everything, so look at what arrived.
            bool ok = a.TrackFX_GetCount(t) == int(want.sender) && a.CountTrackMediaItems(t) == int(want.items.size());
            for (auto& c : want.curves) { auto* e = ok ? a.GetFXEnvelope(t, 0, int(c.param), false) : nullptr; ok = e && a.CountEnvelopePoints(e) == int(c.points.size()); }
            for (int k = 0; ok && k < int(want.items.size()); ++k) {
                auto* take = a.GetActiveTake(a.GetTrackMediaItem(t, k)); auto* source = take ? a.GetMediaItemTake_Source(take) : nullptr;
                // Items may be stored in another order only if their starts are equal, which does not happen on one track.
                const auto& item = want.items[size_t(k)];
                ok = source && a.GetMediaSourceNumChannels(source) == plan.files[size_t(item.file)].channels && int(a.GetMediaItemTakeInfo_Value(take, "I_CHANMODE")) == reaperMonoMode(item.channel);
            }
            incomplete += !ok;
        }
        if (incomplete) notes.push_back(std::to_string(incomplete) + " tracks are not as they should be: check their plugin, items and automation, and that REAPER can open the audio file.");
    } catch (...) {
        for (int i = a.CountTracks(a.project); --i >= base;) a.DeleteTrack(a.GetTrack(a.project, i));
        close("Import master (failed)", 0);
        throw;
    }
    if (a.Main_OnCommandEx) a.Main_OnCommandEx(40047, 0, a.project); // Peaks: Build any missing peaks
    close("Import master", -1);
    const double rate = a.GetSetProjectInfo(a.project, "PROJECT_SRATE", 0, false);
    const bool fixed = a.GetSetProjectInfo(a.project, "PROJECT_SRATE_USE", 0, false) > 0;
    if (!fixed || std::abs(rate - plan.sampleRate) > 0.5)
        notes.push_back("The master has " + std::to_string(plan.sampleRate) + " Hz and the project " + (fixed ? std::to_string(std::lround(rate)) + " Hz" : std::string("follows the audio device"))
            + ". Set the project to " + std::to_string(plan.sampleRate) + " Hz, or the audio will be resampled.");
    return notes;
}

ReaperHost::~ReaperHost() { if (host_) static_cast<IReaperHostApplication*>(host_)->release(); }
void ReaperHost::setIHostApplication(Steinberg::FUnknown* u) {
    void* p = nullptr;
    if (!u || u->queryInterface(kReaperIid, &p) != Steinberg::kResultOk || !p) return;
    if (host_) static_cast<IReaperHostApplication*>(host_)->release();
    host_ = p;
}
ReaperApi ReaperHost::api() const {
    auto* h = static_cast<IReaperHostApplication*>(host_);
    if (!h) throw std::runtime_error("This host does not let plugins add tracks.");
    return ReaperApi::load([h](const char* n) { return h->getReaperApi(n); }, static_cast<ReaProject*>(h->getReaperParent(3)));
}

ImportButton::ImportButton(ComposerProcessor& p, ReaperHost& h) : TextButton("Import master..."), p_(p), host_(h) {
    setEnabled(h.available());
    setTooltip(h.available() ? "Makes a track with a Cuboid Sender for every object of an .atmos or ADM .wav master, with its movement as automation"
                             : "Only the VST3 in REAPER can add tracks. Elsewhere, make a REAPER project with: cuboid import master.atmos project.rpp");
}
ImportButton::~ImportButton() { stopTimer(); cancel_ = true; if (worker_.joinable()) worker_.join(); }
void ImportButton::clicked() {
    if (worker_.joinable()) { cancel_ = true; return; }
    const bool cursor = p_.ui().getProperty("importAtCursor", false);
    PopupMenu m;
    m.addItem(1, "One track per object..."); m.addItem(2, "Voices: one track per continuous sound...");
    m.addSeparator(); m.addItem(3, "Start at the edit cursor", true, cursor);
    m.showMenuAsync(PopupMenu::Options().withTargetComponent(this), [safe = SafePointer(this), cursor](int r) {
        if (!safe) return;
        if (r == 3) { safe->p_.ui().setProperty("importAtCursor", !cursor, nullptr); safe->clicked(); }
        else if (r) safe->choose(r == 2 ? ImportLayout::Voices : ImportLayout::PerObject);
    });
}
void ImportButton::choose(ImportLayout layout) {
    chooser_ = std::make_unique<FileChooser>("Import master", File::getSpecialLocation(File::userMusicDirectory), "*.atmos;*.wav");
    chooser_->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
        [this, layout](const FileChooser& c) { if (c.getResult() != File()) start(c.getResult(), layout); });
}
void ImportButton::start(const File& f, ImportLayout layout) {
    if (worker_.joinable()) return;
    ImportOptions o; o.layout = layout; o.session = p_.session().toStdString();
    error_ = {}; plan_ = {}; at_ = 0; progress_ = 0; done_ = cancel_ = false;
    try {
        const auto a = host_.api();
        if (p_.ui().getProperty("importAtCursor", false)) at_ = a.GetCursorPositionEx(a.project);
        std::vector<char> dir(8192, 0); a.GetProjectPathEx(a.project, dir.data(), int(dir.size()));
        if (dir[0]) o.splitDir = dir.data();
    } catch (const std::exception& e) { error_ = String::fromUTF8(e.what()); finish(); return; }
    worker_ = std::thread([this, o, path = f.getFullPathName().toStdString()] {
        try {
            auto r = openMaster(path);
            plan_ = planImport(*r, o);
            if (!writeSplit(plan_, *r, [this](double x) { progress_ = x; return !cancel_; })) cancel_ = true;
        } catch (const std::exception& e) { error_ = String::fromUTF8(e.what()); }
        done_ = true;
    });
    setButtonText("Cancel"); startTimerHz(10);
}
void ImportButton::timerCallback() {
    if (const double x = progress_; x > 0) setButtonText("Cancel (" + String(roundToInt(100 * x)) + "%)");
    if (!done_) return;
    stopTimer(); worker_.join(); setButtonText("Import master...");
    if (!cancel_ || error_.isNotEmpty()) finish();
}
void ImportButton::finish() {
    String text;
    if (error_.isEmpty()) {
        try {
            const auto notes = buildInReaper(host_.api(), plan_, at_);
            text << int(plan_.tracks.size()) << " tracks were added, in session \"" << String::fromUTF8(plan_.session.c_str()) << "\". Undo removes them in one step.";
            for (auto& n : notes) text << "\n\n" << String::fromUTF8(n.c_str());
        } catch (const std::exception& e) { error_ = String::fromUTF8(e.what()); }
    }
    AlertWindow::showMessageBoxAsync(error_.isEmpty() ? MessageBoxIconType::InfoIcon : MessageBoxIconType::WarningIcon,
        error_.isEmpty() ? "Master imported" : "Import failed", error_.isEmpty() ? text : error_, "OK", this);
}
}
