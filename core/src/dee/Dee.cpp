#include "Internal.h"
#include "cuboid/Path.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <thread>
#ifndef _WIN32
#include <pwd.h>
#include <unistd.h>
#endif
namespace fs = std::filesystem;
namespace cuboid {
using F = DeeFormat;
namespace {
constexpr const char *kMeasure = "dee_measure_loudness", *kShim = "dee_shim";
#ifdef _WIN32
constexpr const char* kExe = ".exe";
#else
constexpr const char* kExe = "";
#endif
fs::path program(const fs::path& dir, const char* name) { return dir / (std::string(name) + kExe); }
fs::path env(const char* name) {
#ifdef _WIN32
    const wchar_t* e = _wgetenv(std::wstring(name, name + std::strlen(name)).c_str());
#else
    const char* e = std::getenv(name);
#endif
    return e ? fs::path(e) : fs::path();
}
constexpr const char* kProfiles[] = {"none", "music_light", "music_standard", "film_light", "film_standard", "speech"};
constexpr const char* kWarps[][2] = {{"normal", "normal"}, {"warping", "warping"}, {"prologiciix", "ProLogicIIx"}, {"loro", "LoRo"}};

const char* encoderOf(F f) {
    return f == F::TrueHd ? "dee_dthd_encoder" : f == F::Ac4Atmos ? "dee_ac4ajoc_encoder" : f == F::Ac4Ims ? "dee_ac4ims_encoder" : "dee_ddpjoc_encoder";
}
bool isDdp(F f) { return f <= F::DdpBluray; }
bool isAc4(F f) { return f >= F::Ac4Atmos; }
int rateOf(const DeeOutput& o) { return o.dataRate ? o.dataRate : deeInfo(o.format).defaultRate; }
template <class A> bool among(const A& list, const std::string& s) { return std::find(std::begin(list), std::end(list), s) != std::end(list); }
const char* warpName(const std::string& id) {
    for (auto& w : kWarps) if (id == w[0]) return w[1];
    return nullptr;
}

/// Removed with everything in it on scope exit.
struct TempDir {
    fs::path path;
    explicit TempDir(const fs::path& parent) {
        static std::atomic<unsigned> count{0};
        std::random_device rd;
        path = parent / (".cuboid-" + std::to_string(rd()) + "-" + std::to_string(count++));
        if (!fs::create_directory(path)) throw std::runtime_error("cannot make a temporary folder in " + utf8(parent));
    }
    ~TempDir() {
        // Windows can hold on to the files of a process that was just stopped.
        for (int i = 0; i < 20; ++i) {
            std::error_code e;
            fs::remove_all(path, e);
            if (!e) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

bool isProgram(const fs::path& p) {
    std::error_code e;
    if (!fs::is_regular_file(p, e)) return false;
#ifdef _WIN32
    return true;
#else
    return ::access(p.c_str(), X_OK) == 0;
#endif
}
bool hasTools(const fs::path& dir) { return isProgram(program(dir, kMeasure)) && isProgram(program(dir, encoderOf(F::DdpStreaming))); }
fs::path toolsOf(const DeeOptions& o) { return o.toolsDir.empty() ? findDeeTools() : hasTools(o.toolsDir) ? fs::absolute(o.toolsDir) : fs::path(); }
fs::path shimOf(const DeeOptions& o, const fs::path& tools) { return o.shim.empty() ? findDeeShim(tools) : isProgram(o.shim) ? fs::absolute(o.shim) : fs::path(); }

std::string toolsProblem(const DeeOptions& o) {
    if (!toolsOf(o).empty()) return {};
    return o.toolsDir.empty() ? "DEE tools not found; set CUBOID_DEE_DIR to the folder that holds dee_ddpjoc_encoder" : "no DEE tools in " + utf8(o.toolsDir);
}
/// Everything about the options that does not depend on the format.
std::string commonProblem(const DeeOptions& o) {
    if (!among(kProfiles, o.drc)) return "unknown DRC profile: " + o.drc;
    if (o.dialnorm < -31 || o.dialnorm > 0) return "dialnorm must be between -31 and -1, or 0 for the measured loudness, not " + std::to_string(o.dialnorm);
    if (!(std::abs(o.delayMs) <= 3600000)) return "the delay must be within an hour";
    if (!o.warpMode.empty() && !warpName(o.warpMode)) return "unknown warp mode: " + o.warpMode;
    return {};
}
void require(const std::string& problem) { if (!problem.empty()) throw std::runtime_error(problem); }

fs::path parentOf(const fs::path& p) { return fs::absolute(p).parent_path(); }
void checkFolder(const fs::path& file) {
    if (file.empty()) throw std::runtime_error("no output file given");
    if (!fs::is_directory(parentOf(file))) throw std::runtime_error("no such folder: " + utf8(parentOf(file)));
    if (fs::is_directory(file)) throw std::runtime_error("output is a folder: " + utf8(file));
}
void checkInput(const DeeOptions& o) {
    if (!fs::is_regular_file(o.input)) throw std::runtime_error("no such file: " + utf8(o.input));
    require(commonProblem(o));
    require(toolsProblem(o));
}
void checkOutputs(const DeeOptions& o) {
    for (size_t i = 0; i < o.outputs.size(); ++i) {
        auto& out = o.outputs[i];
        require(deeProblem(o, out.format));
        const auto& rates = deeInfo(out.format).rates;
        if (out.dataRate && std::find(rates.begin(), rates.end(), out.dataRate) == rates.end()) {
            std::string list;
            for (int r : rates) list += (list.empty() ? "" : ", ") + std::to_string(r);
            throw std::runtime_error(std::string(deeInfo(out.format).name) + (rates.empty() ? " has no bitrate setting" : " takes " + list + " kbps, not " + std::to_string(out.dataRate)));
        }
        checkFolder(out.file);
        std::error_code e;
        if (fs::equivalent(o.input, out.file, e)) throw std::runtime_error("input and output are the same file");
        for (size_t k = 0; k < i; ++k)
            if (fs::weakly_canonical(o.outputs[k].file) == fs::weakly_canonical(out.file)) throw std::runtime_error("two outputs have the same name: " + utf8(out.file));
    }
}
bool hasColon(const fs::path& p) { return utf8(p.relative_path()).find(':') != std::string::npos; } ///< a drive letter does not count
/// The master itself, or a stand-in where DEE needs one: for another warp mode, and because the AC-4 IMS encoder
/// cuts an input path at the first ':'.
fs::path inputFor(const DeeOptions& o, const TempDir& work) {
    const auto p = fs::absolute(o.input);
    return o.warpMode.empty() && !hasColon(p) ? p : dee::linkMaster(p, o.warpMode, work.path);
}
void requireResult(const fs::path& p, const char* what) {
    std::error_code e;
    const auto size = fs::file_size(p, e);
    if (e || size == 0) throw std::runtime_error(std::string("DEE reported success but wrote no ") + what);
}
std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
void spit(const fs::path& p, const std::string& s) {
    std::ofstream out(p, std::ios::binary);
    out << s;
    if (!out.flush()) throw std::runtime_error("cannot write " + utf8(p));
}
std::string fixed(double seconds) { // independent of the host's locale
    const long long us = std::llround(std::abs(seconds) * 1e6);
    char b[40];
    std::snprintf(b, sizeof b, "%lld.%06lld", us / 1000000, us % 1000000);
    return b;
}
struct Space { double output, temporary; }; ///< bytes per second of master
Space spaceFor(const DeeOptions& o, const DeeOutput& out) {
    if (out.format != F::TrueHd) return {rateOf(out) * 125.0, 0};
    const double pcm = o.elements * 48000 * 3.0; // the encoder first writes every element as a 24-bit WAV
    return {pcm * 0.75, pcm};
}
void checkSpace(const fs::path& dir, double bytes) {
    std::error_code e;
    const auto free = fs::space(dir, e).available;
    if (e || double(free) >= bytes) return;
    char b[160];
    std::snprintf(b, sizeof b, "not enough disk space: about %.1f GB needed, temporary files included, %.1f GB free in ", bytes / 1e9, double(free) / 1e9);
    throw std::runtime_error(b + utf8(dir));
}

Loudness measure(const DeeOptions& o, const fs::path& input, const fs::path& manifest, const DeeProgressFn& fn, const std::atomic<bool>* cancel) {
    dee::runTool(dee::measureCommand(o, toolsOf(o), input, manifest), "DEE loudness measurement",
                 fn ? [&fn](double f) { fn({DeeProgress::Measure, f, 0}); } : std::function<void(double)>(), cancel);
    requireResult(manifest, "loudness manifest");
    return dee::parseManifest(slurp(manifest));
}

dee::Args encode(const DeeOptions& o, size_t index, const fs::path& input, const fs::path& manifest, const Loudness& loud, const DeeProgressFn& fn, const std::atomic<bool>* cancel) {
    const auto& out = o.outputs[index];
    const auto& info = deeInfo(out.format);
    const auto folder = parentOf(out.file);
    // All encoders but TrueHD's cut -o at the first ':' and still report success ("/a/b:c/x.ec3" lands in "/a/b"),
    // so a folder with a colon in its name gets its file by way of the system's temporary folder.
    const bool detour = out.format != F::TrueHd && hasColon(folder);
    TempDir beside(folder);
    std::optional<TempDir> elsewhere;
    if (detour) elsewhere.emplace(fs::temp_directory_path());
    const auto& work = detour ? elsewhere->path : beside.path;
    if (detour && hasColon(work)) throw std::runtime_error("DEE cannot write to a folder with ':' in its path: " + utf8(work));
    const auto space = spaceFor(o, out);
    checkSpace(folder, (space.output + space.temporary) * loud.seconds);

    const auto target = work / (std::string("out.") + info.extension);
    const auto tools = toolsOf(o);
    auto warnings = dee::runTool(dee::encodeCommand(o, out, tools, shimOf(o, tools), input, manifest, o.dialnorm ? o.dialnorm : loud.dialnorm, work, target),
                                 std::string(info.name) + " encode",
                                 fn ? [&fn, index](double f) { fn({DeeProgress::Encode, f, int(index)}); } : std::function<void(double)>(), cancel);
    requireResult(target, "bitstream");
    const auto ready = beside.path / "ready";
    if (detour) fs::copy_file(target, ready); else fs::rename(target, ready);
    fs::rename(ready, fs::absolute(out.file));
    if (o.keepLog && out.format == F::TrueHd) {
        std::error_code e;
        fs::rename(fromUtf8(utf8(target) + ".log.html"), fromUtf8(utf8(fs::absolute(out.file)) + ".log.html"), e);
        if (e) warnings.push_back("the TrueHD log could not be kept: " + e.message());
    }
    return warnings;
}
}

namespace dee {
bool needsShim(const DeeOptions& o, DeeFormat f) {
    if (isAc4(f)) return false;
    if (f == F::TrueHd) return o.objectsAsIs || o.audioAsIs || o.noiseShaping || o.drc == "none";
    return o.objectsAsIs || !o.phaseShift || f != F::DdpStreaming;
}
Command measureCommand(const DeeOptions& o, const fs::path& tools, const fs::path& input, const fs::path& manifest) {
    return {program(tools, kMeasure), {"--input-format", "atmos_mezz", "-i", utf8(fs::absolute(input)), "--progress", "1", "--start", "0",
            "--loudness-management", std::string("measure_only:dialogue_intelligence=") + (o.music ? "0" : "1"), "--output-manifest", utf8(manifest)}};
}
Command encodeCommand(const DeeOptions& o, const DeeOutput& out, const fs::path& tools, const fs::path& shim, const fs::path& input,
                      const fs::path& manifest, int dialnorm, const fs::path& work, const fs::path& output) {
    const auto f = out.format;
    const auto exe = program(tools, encoderOf(f));
    const bool viaShim = needsShim(o, f);
    const std::string rate = std::to_string(rateOf(out));
    Command c{viaShim ? shim : exe, {}};
    auto add = [&c](std::initializer_list<std::string> a) { c.args.insert(c.args.end(), a); };
    const auto onOff = [](bool b) { return b ? "on" : "off"; };
    if (viaShim) {
        add({f == F::TrueHd ? "dthd_encoder" : "ddpjoc_encoder", "--binary", utf8(exe)});
        if (isDdp(f)) {
            add({"--layout", f == F::DdpStreaming ? "5.1" : f == F::DdpStandard ? "7.1/eac3" : "7.1", "--bitrate", rate});
            if (!o.phaseShift) add({"--phase90", "off"});
        }
        if (o.objectsAsIs) add({"--oamd-as-is", "on"});
        if (f == F::TrueHd) {
            if (o.audioAsIs) add({"--as-is", "on"});
            if (o.noiseShaping) add({"--noise-shaping", onOff(*o.noiseShaping)});
            add({"--drc", o.drc});
        }
        add({"--"});
    }
    if (f == F::TrueHd)
        add({"--presentation", "atmos:number_of_elements=" + std::to_string(o.elements) + ":legacy_authoring=" + (o.legacyAuthoring ? "1" : "0") + (viaShim ? "" : ":drc_profile=" + o.drc)});
    if (f != F::Ac4Atmos) add({"--input-format", "atmos_mezz"});
    add({"-i", utf8(fs::absolute(input)), "--progress", "1"});
    if (f == F::TrueHd) add({"--loudness-management", "skip:dialnorm=" + std::to_string(dialnorm), "--temp-dir", utf8(work)});
    else {
        const bool music = f == F::Ac4Ims && o.imsMusic;
        const std::string mode = music ? "mode=music:" : viaShim && isDdp(f) ? (f == F::DdpStreaming ? "ddpjoc:" : "bluray:") : "";
        add({"--loudness-management", std::string("measure_only:dialogue_intelligence=") + (o.music || music ? "0" : "1"),
             "--input-manifest", utf8(fs::absolute(manifest)), "--encoder", mode + "drc_profile=" + (music ? "music_light" : o.drc)});
        if (!viaShim) add({"--data-rate", rate});
        if (f == F::Ac4Atmos) add({"--level", "3", "--output-manifest", utf8(work / "mux.json")});
    }
    const double latency = !o.cutCodecDelay || f == F::TrueHd ? 0 : (isAc4(f) ? 2048 : 256) / 48000.0;
    const double start = latency - o.delayMs / 1000;
    add({"--start", start > 0 ? fixed(start) : "0"});
    if (start < 0) add({"--add-silence", fixed(start) + ":0"});
    add({"-o", utf8(output)});
    return c;
}
static void link(const fs::path& target, const fs::path& name) {
    std::error_code e;
    fs::create_symlink(target, name, e);
#ifdef _WIN32 // needs a privilege there; hard links need the same drive
    if (e) fs::create_hard_link(target, name, e);
    if (e) { e.clear(); fs::copy_file(target, name, e); }
#endif
    if (e) throw std::runtime_error("cannot link " + utf8(target) + ": " + e.message());
}
fs::path linkMaster(const fs::path& master, const std::string& warpMode, const fs::path& folder) {
    std::ifstream in(master, std::ios::binary);
    std::string result, line, head(4, '\0');
    in.read(head.data(), 4);
    if (head == "RIFF" || head == "BW64" || head == "RF64") {
        if (!warpMode.empty()) throw std::runtime_error("the warp mode can only be set for a DAMF master (.atmos), not for ADM");
        link(fs::absolute(master), folder / "master.wav");
        return folder / "master.wav";
    }
    in.clear();
    in.seekg(0);
    int found = 0;
    for (size_t total = 0; std::getline(in, line);) {
        if ((total += line.size()) > 1 << 20) break;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto key = line.find_first_not_of(" -");
        const auto colon = key == line.npos ? line.npos : line.find(':', key);
        const auto name = colon == line.npos ? std::string() : line.substr(key, colon - key);
        const std::string indent(key == line.npos ? 0 : key, ' ');
        if (name == "warpMode" && !warpMode.empty()) continue;
        if (name == "metadata" || name == "audio") {
            auto value = line.substr(colon + 1);
            const auto from = value.find_first_not_of(" \t"), to = value.find_last_not_of(" \t");
            value = from == value.npos ? "" : value.substr(from, to - from + 1);
            if (value.size() >= 2 && (value[0] == '"' || value[0] == '\'') && value.back() == value[0]) {
                const char q = value[0];
                std::string plain;
                for (size_t i = 1; i + 1 < value.size(); ++i) {
                    if (i + 2 < value.size() && ((q == '"' && value[i] == '\\') || (q == '\'' && value[i] == q))) ++i;
                    plain += value[i];
                }
                value = plain;
            }
            const auto target = fs::absolute(master).parent_path() / fromUtf8(value);
            if (value.empty() || !fs::is_regular_file(target)) throw std::runtime_error("the master's " + name + " file is missing: " + utf8(target));
            link(target, folder / ("master.atmos." + name));
            line = line.substr(0, key) + name + ": master.atmos." + name;
            if (name == "audio" && !warpMode.empty()) line += "\n" + indent + "warpMode: " + warpName(warpMode);
            ++found;
        }
        result += line + "\n";
    }
    if (found != 2) throw std::runtime_error("unsupported or corrupted input file: " + utf8(master));
    spit(folder / "master.atmos", result);
    return folder / "master.atmos";
}
}

const DeeFormatInfo& deeInfo(DeeFormat f) {
    static const DeeFormatInfo infos[kDeeFormats] = {
        {"ddp", "DD+ Atmos 5.1", "ec3", {384, 448, 576, 640, 768, 1024}, 1024},
        {"ddp71", "DD+ Atmos 7.1", "ec3", {768, 1024, 1152, 1280, 1408, 1536, 1664, 1792, 2048}, 1536},
        {"bluray", "DD+ Atmos Blu-ray", "eb3", {1152, 1280, 1408, 1512, 1536, 1664}, 1536},
        {"thd", "TrueHD Atmos", "thd", {}, 0},
        {"ac4", "AC-4 Atmos", "ac4", {256, 320, 448, 768}, 448},
        {"ims", "AC-4 IMS", "ac4", {64, 96, 128, 144, 256, 320}, 256}};
    return infos[size_t(f)];
}

fs::path findDeeTools() {
    if (const auto e = env("CUBOID_DEE_DIR"); !e.empty() && hasTools(e)) return fs::absolute(e);
    // Where deew keeps its settings.
    std::vector<fs::path> bases;
#ifdef _WIN32
    bases = {env("LOCALAPPDATA")};
#else
#ifdef __APPLE__
    const char* sub = "Library/Application Support";
#else
    const char* sub = ".config";
    bases.push_back(env("XDG_CONFIG_HOME"));
#endif
    if (const auto h = env("HOME"); !h.empty()) bases.push_back(h / sub);
    // A sandboxed host points HOME at its container.
    passwd pw{}, *res = nullptr;
    char buf[4096];
    if (::getpwuid_r(::getuid(), &pw, buf, sizeof buf, &res) == 0 && res) bases.push_back(fs::path(pw.pw_dir) / sub);
#endif
    for (auto& b : bases) if (!b.empty() && hasTools(b / "deew" / "dee")) return b / "deew" / "dee";
    return {};
}
fs::path findDeeShim(const fs::path& tools) {
    if (const auto e = env("CUBOID_DEE_SHIM"); !e.empty() && isProgram(e)) return fs::absolute(e);
    if (tools.empty()) return {};
    const auto dir = fs::absolute(tools / "").lexically_normal().parent_path();
    for (auto& p : {program(dir, kShim), program(dir.parent_path(), kShim)}) if (isProgram(p)) return p;
    return {};
}

std::string deeProblem(const DeeOptions& o, DeeFormat f) {
    if (auto p = commonProblem(o); !p.empty()) return p;
    if (auto p = toolsProblem(o); !p.empty()) return p;
    if (f == F::TrueHd && o.elements != 12 && o.elements != 14 && o.elements != 16) return "TrueHD Atmos has 12, 14 or 16 elements, not " + std::to_string(o.elements);
    const auto tools = toolsOf(o);
    if (!isProgram(program(tools, encoderOf(f)))) return std::string(encoderOf(f)) + " is missing from " + utf8(tools);
    if (!dee::needsShim(o, f) || !shimOf(o, tools).empty()) return {};
    std::string why = f == F::DdpStandard || f == F::DdpBluray ? "This format" : f != F::TrueHd && !o.phaseShift ? "Turning the surround phase shift off" :
        f == F::TrueHd && o.drc == "none" ? "TrueHD without DRC" : o.objectsAsIs ? "Coding object metadata as it is" : o.audioAsIs ? "Coding TrueHD audio as it is" : "The noise shaping setting";
    return why + " needs dee_shim, which was not found. Put it beside the DEE tools or set CUBOID_DEE_SHIM.";
}
DeeOptions withoutShimExtras(DeeOptions o) {
    o.objectsAsIs = o.audioAsIs = false;
    o.noiseShaping.reset();
    return o;
}
fs::path deeOutputPath(const fs::path& stem, const std::vector<DeeFormat>& all, size_t index) {
    const auto& info = deeInfo(all[index]);
    bool taken = false;
    for (size_t i = 0; i < index; ++i) taken = taken || std::string(deeInfo(all[i]).extension) == info.extension;
    auto p = stem;
    return p += (taken ? "." + std::string(info.id) : "") + "." + info.extension;
}
double deeBytesPerSecond(const DeeOptions& o) {
    double sum = 0, most = 0;
    for (auto& out : o.outputs) {
        const auto s = spaceFor(o, out);
        sum += s.output;
        most = std::max(most, s.temporary);
    }
    return sum + most;
}

Loudness deeMeasure(const DeeOptions& o, const fs::path& manifest, const DeeProgressFn& fn, const std::atomic<bool>* cancel) {
    checkInput(o);
    checkFolder(manifest);
    TempDir work(parentOf(manifest));
    const auto l = measure(o, inputFor(o, work), work.path / "loudness.json", fn, cancel);
    fs::rename(work.path / "loudness.json", manifest);
    return l;
}

DeeResult deeRun(const DeeOptions& o, const DeeProgressFn& fn, const std::atomic<bool>* cancel) {
    checkInput(o); // everything that can be known before spending time on the measurement
    checkOutputs(o);
    TempDir work(fs::temp_directory_path());
    const auto input = inputFor(o, work);
    const auto manifest = work.path / "loudness.json", forced = work.path / "dialnorm.json";
    DeeResult r;
    r.loudness = measure(o, input, manifest, fn, cancel);
    if (o.dialnorm) spit(forced, dee::withDialnorm(slurp(manifest), o.dialnorm));
    for (size_t i = 0; i < o.outputs.size(); ++i) {
        try {
            const auto w = encode(o, i, input, o.dialnorm && isDdp(o.outputs[i].format) ? forced : manifest, r.loudness, fn, cancel);
            r.written.push_back(o.outputs[i].file);
            for (auto& s : w) r.warnings.push_back(std::string(deeInfo(o.outputs[i].format).name) + ": " + s);
        } catch (const std::runtime_error& e) {
            if (cancel && cancel->load()) throw;
            r.failed.push_back(e.what());
        }
    }
    if (r.written.empty() && !r.failed.empty()) {
        std::string all;
        for (auto& f : r.failed) all += (all.empty() ? "" : "\n") + f;
        throw std::runtime_error(all);
    }
    return r;
}
}
