#pragma once
// Runs the user's own installed DEE 6.7 command-line tools, and dee_shim where a setting needs it. Never bundled, never modified.
#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>
namespace cuboid {
enum class DeeFormat { DdpStreaming, DdpStandard, DdpBluray, TrueHd, Ac4Atmos, Ac4Ims };
struct DeeFormatInfo {
    const char *id, *name, *extension;
    std::vector<int> rates; ///< kbps; empty for TrueHD, which is lossless
    int defaultRate;
};
inline constexpr int kDeeFormats = 6;
const DeeFormatInfo& deeInfo(DeeFormat);

struct DeeOutput {
    DeeFormat format = DeeFormat::DdpStreaming; std::filesystem::path file;
    int dataRate = 0; ///< kbps, 0: the format's default
    bool operator==(const DeeOutput&) const = default;
};
/// The defaults are deew's.
struct DeeOptions {
    std::filesystem::path toolsDir;  ///< empty: findDeeTools()
    std::filesystem::path shim;      ///< empty: findDeeShim()
    std::filesystem::path input;     ///< .atmos or ADM .wav, 48 kHz
    std::vector<DeeOutput> outputs;
    std::string drc = "none";        ///< none music_light music_standard film_light film_standard speech
    bool music = true;               ///< no dialogue gating
    int dialnorm = 0;                ///< -31..-1, 0: measured. Not for AC-4.
    std::string warpMode;            ///< empty: as in the master; normal warping prologiciix loro (.atmos only)
    double delayMs = 0;              ///< positive adds silence, negative cuts the start
    bool cutCodecDelay = true;       ///< decodes in sync, without the first 256 (DD+) or 2048 (AC-4) samples
    bool phaseShift = true;          ///< DD+: 90 degrees on the surrounds
    bool objectsAsIs = true;         ///< DD+ and TrueHD: object metadata as authored. Needs dee_shim.
    int elements = 16;               ///< TrueHD: 12 14 16
    bool legacyAuthoring = false;    ///< TrueHD
    bool audioAsIs = true;           ///< TrueHD: samples as they were read. Needs dee_shim.
    std::optional<bool> noiseShaping;///< TrueHD: empty follows audioAsIs, else DEE's choice. Needs dee_shim.
    bool keepLog = false;            ///< TrueHD: also writes <output>.log.html
    bool imsMusic = false;           ///< AC-4 IMS: no dialogue enhancement, DRC music_light whatever `drc` says
    bool operator==(const DeeOptions&) const = default;
};
struct Loudness { double integrated = 0, truePeak = 0; int dialnorm = -31; double seconds = 0; };
struct DeeProgress { enum Stage { Measure, Encode } stage; double fraction; int output = 0; /* index into outputs */ };
using DeeProgressFn = std::function<void(DeeProgress)>;
struct DeeResult { Loudness loudness; std::vector<std::filesystem::path> written; std::vector<std::string> failed, warnings; };

std::filesystem::path findDeeTools(); ///< $CUBOID_DEE_DIR, then deew's folder; empty if not found
/// $CUBOID_DEE_SHIM, then dee_shim in the tools folder or the one above it; empty if not found.
std::filesystem::path findDeeShim(const std::filesystem::path& toolsDir);
/// Why this format cannot be encoded with these options, or empty. Looks at the options and the installed tools, not at files.
std::string deeProblem(const DeeOptions&, DeeFormat);
/// Turns off what only refines the result and needs dee_shim. DRC none on TrueHD and phaseShift = false stay: those are choices.
DeeOptions withoutShimExtras(DeeOptions);
/// `stem` plus the format's extension. Formats that share an extension with an earlier one also get their id.
std::filesystem::path deeOutputPath(const std::filesystem::path& stem, const std::vector<DeeFormat>& all, size_t index);
/// Disk space per second of master, for all outputs and the largest temporary files. An estimate on the high side.
double deeBytesPerSecond(const DeeOptions&);

/// Pass 1. Writes the loudness manifest. Throws std::runtime_error with DEE's own error lines.
Loudness deeMeasure(const DeeOptions&, const std::filesystem::path& manifest, const DeeProgressFn& = {}, const std::atomic<bool>* cancel = nullptr);
/// Measures once, then encodes every output from that. A failed output does not stop the others, but it throws if none
/// was written, on bad options and on cancel; outputs finished before a cancel are kept.
DeeResult deeRun(const DeeOptions&, const DeeProgressFn& = {}, const std::atomic<bool>* cancel = nullptr);
}
