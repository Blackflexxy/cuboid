#pragma once
// Turns a master into DAW tracks: one Cuboid Sender per bed channel and object (or voice), items that play
// single channels of the master's own audio file, and parameter automation.
#include "cuboid/Master.h"
#include <functional>
namespace cuboid {
enum class ImportLayout {
    PerObject, ///< one track per object
    Voices     ///< one track per continuous sound, followed while an encoder moves it between objects
};
/// The Sender's parameters, in the order the host numbers them.
enum class SendParam : int { X, Y, Z, Size, Gain, Width, Snap, Binaural, Assign, Output };
inline constexpr int kSendParams = 10;
const char* paramId(SendParam) noexcept;
double toHost(SendParam, double value) noexcept; ///< to the host's 0..1
double fromHost(SendParam, double normalised) noexcept;

/// Values are in the parameter's own unit and move linearly between points. A jump is two points one sample apart.
struct ImportPoint { int64_t sample; double value; bool operator==(const ImportPoint&) const = default; };
struct ImportCurve { SendParam param; std::vector<ImportPoint> points; };
struct ImportItem {
    std::string name; int file = 0, channel = 0; ///< index into ImportPlan::files, channel in that file from 0
    int64_t start = 0, length = 0, offset = 0;   ///< samples; `offset` is the position in the file
    double gain = 1; std::vector<ImportPoint> gainCurve; ///< linear gain; the curve counts from the item's start and replaces `gain`
    int object = -1;                             ///< in the master's scene; -1 for a bed channel
};
struct ImportTrack {
    enum class Folder { None, Parent, Child, LastChild };
    std::string name; Folder folder = Folder::None;
    bool sender = true; int bed = -1; ///< BedChannel, or -1 for an object
    ObjectState state;                ///< for what has no curve
    std::vector<ImportCurve> curves; std::vector<ImportItem> items;
};
struct ImportFile { std::filesystem::path path; int channels = 0; };
struct ImportPlan {
    std::string name, session; uint32_t sampleRate = 48000; int64_t length = 0; double fps = 24;
    std::vector<ImportFile> files; std::vector<ImportTrack> tracks;
    std::vector<int> split;            ///< master file channels that writeSplit() has to put into files[1]
    std::vector<std::string> warnings;
    int handovers = 0;                 ///< Voices only
    size_t points() const, items() const;
};
struct ImportOptions {
    ImportLayout layout = ImportLayout::PerObject;
    std::string session;                ///< empty: from the master's name
    std::filesystem::path splitDir;     ///< where the file for channels REAPER cannot address goes; empty: next to the master
};
/// REAPER's take channel mode for one channel of a file, counted from 0: 3..66 for the first 64, then (REAPER 7)
/// 131..194 for the next 64. The numbers between are stereo pairs. Checked in REAPER 7.86.
constexpr int reaperMonoMode(int channel) noexcept { return channel + (channel < 64 ? 3 : 67); }
inline constexpr int kReaperMonoChannels = 128;
/// Largest distance of a thinned curve from the original, in room units, size units, or dB / 50.
inline constexpr double kImportTolerance = 2e-5;
ImportPlan planImport(const MasterReader&, const ImportOptions&);
/// Copies the channels in `split`, if any. `progress` gets 0..1 and returns false to stop (then false is returned).
bool writeSplit(const ImportPlan&, MasterReader&, const std::function<bool(double)>& progress = {});

/// How REAPER names one of our plugins in a project.
struct ReaperFx { std::string line, header; /* the <VST line and the pin block, or empty to use what REAPER computes itself */ };
struct ReaperChunkOptions {
    double at = 0;                           ///< seconds on the project's time line where the master starts
    std::filesystem::path projectDir;        ///< files in here are referred to by name
    ReaperFx sender;
};
std::string reaperTrack(const ImportPlan&, size_t track, const ReaperChunkOptions& = {}); ///< a <TRACK block
std::string reaperProject(const ImportPlan&, const std::filesystem::path& projectDir);
/// Plans, splits if needed and writes the project.
ImportPlan importToReaper(const std::filesystem::path& master, const std::filesystem::path& rpp, ImportOptions);

/// What two masters of the same programme differ by, object by object (matched by name if all names are unique,
/// else by order). Positions count only where the first master's object is audible.
struct MasterDiff { double position = 0, size = 0, audio = 0; int64_t positionAt = 0, audioAt = 0; int positionObject = 0, audioChannel = 0, objects = 0, unmatched = 0; };
/// `shift`: samples by which `b` is late. With `slack`, `b` may be anywhere `a` is, or passes, within that many samples.
MasterDiff compareMasters(MasterReader& a, MasterReader& b, int64_t shift = 0, int64_t slack = 0);
}
