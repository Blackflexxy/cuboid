#include "Commands.h"
#include "cuboid/Dee.h"
#include <algorithm>
#include <charconv>
#include <csignal>
#include <cstdio>
#include <random>
#include <stdexcept>
using namespace cuboid;
namespace {
std::atomic<bool> interrupted{false};
static_assert(std::atomic<bool>::is_always_lock_free);

const char* kMeasureUsage = "usage: cuboid measure <in> [manifest.json] [--film] [--warp-mode M]\n";
const char* kEncodeUsage = R"(usage: cuboid encode <in.atmos|in.wav> <out>... [options]
Measures loudness once, then encodes every output. Defaults are those of deew.

Formats, taken from the extension of each output:
  .ec3  DD+ Atmos 5.1, streaming   ddp      384 448 576 640 768 1024*
        DD+ Atmos 7.1, E-AC-3      ddp71    768 1024 1152 1280 1408 1536* 1664 1792 2048    needs dee_shim
  .eb3  DD+ Atmos 7.1, Blu-ray     bluray   1152 1280 1408 1512 1536* 1664                  needs dee_shim
  .thd  TrueHD Atmos (also .mlp)   thd
  .ac4  AC-4 Atmos                 ac4      256 320 448* 768
        AC-4 immersive stereo      ims      64 96 128 144 256* 320
  --format F[,F...]     use these instead; with several, <out> is one name without an extension

All formats:
  --rate N | F=N,...    kbps, for every output or per format (--rate ddp=768,ac4=320)
  --drc P               none* music_light music_standard film_light film_standard speech
  --film                measure dialogue; the default measures the whole programme
  --dialnorm N          -31..-1, or 0* for the measured loudness; AC-4 always uses the measured one
  --warp-mode M         normal warping prologiciix loro; default: as in the master; .atmos only
  --delay MS            positive adds silence, negative cuts the start; default 0
  --keep-codec-delay    do not cut the codec's own delay (DD+ 5.3 ms, AC-4 42.7 ms): nothing is lost
                        at the start, but the decoded sound comes that much late
DD+:
  --phase-shift on*|off       90 degree shift of the surrounds; off needs dee_shim
DD+ and TrueHD:
  --objects-as-is on*|off     object metadata as authored; needs dee_shim
TrueHD:
  --elements 12|14|16*        --legacy on|off*
  --audio-as-is on*|off       no noise shaping, samples as read; needs dee_shim
  --noise-shaping on|off      default: off with audio as is, else on; needs dee_shim
  --keep-log                  also write <out>.log.html
  DRC none needs dee_shim.
AC-4 immersive stereo:
  --ims-music                 no dialogue enhancement, DRC music_light

DEE is looked up in $CUBOID_DEE_DIR, then deew's folder; dee_shim in $CUBOID_DEE_SHIM, then beside or above DEE.
)";

void line(const std::string& what, double fraction) {
    std::fprintf(stderr, "\r%s %3.0f %%", what.c_str(), fraction * 100);
    if (fraction >= 1) std::fputc('\n', stderr);
}
void print(const Loudness& l) {
    std::printf("integrated %.1f LKFS, true peak %.1f dBTP, dialnorm %d\n", l.integrated, l.truePeak, l.dialnorm);
}
int usage(const char* text, const std::string& why = {}) {
    if (!why.empty()) std::fprintf(stderr, "%s\n\n", why.c_str());
    std::fputs(text, stderr);
    return 2;
}
template <class T> bool number(const std::string& s, T& v) {
    const auto [end, err] = std::from_chars(s.data(), s.data() + s.size(), v);
    return err == std::errc() && end == s.data() + s.size();
}
Args split(const std::string& s) {
    Args r;
    for (size_t at = 0;;) {
        const auto comma = s.find(',', at);
        r.push_back(s.substr(at, comma - at));
        if (comma == s.npos) return r;
        at = comma + 1;
    }
}
std::optional<DeeFormat> byId(const std::string& id) {
    for (int i = 0; i < kDeeFormats; ++i) if (id == deeInfo(DeeFormat(i)).id) return DeeFormat(i);
    return {};
}
std::optional<DeeFormat> byExtension(const std::filesystem::path& p) {
    auto e = p.extension().string();
    std::transform(e.begin(), e.end(), e.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; });
    if (e == ".mlp") return DeeFormat::TrueHd;
    for (int i = 0; i < kDeeFormats; ++i) if (e == "." + std::string(deeInfo(DeeFormat(i)).extension)) return DeeFormat(i);
    return {};
}

int measure(const Args& a) {
    DeeOptions o;
    Args files;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i] == "--film") o.music = false;
        else if (a[i] == "--warp-mode" && i + 1 < a.size()) o.warpMode = a[++i];
        else if (a[i].rfind("--", 0) == 0) return usage(kMeasureUsage, "unknown option: " + a[i]);
        else files.push_back(a[i]);
    }
    if (files.empty() || files.size() > 2) return usage(kMeasureUsage);
    std::signal(SIGINT, [](int) { interrupted = true; });
    o.input = files[0];
    const auto temp = std::filesystem::temp_directory_path() / ("cuboid-measure-" + std::to_string(std::random_device{}()) + ".json");
    print(deeMeasure(o, files.size() > 1 ? std::filesystem::path(files[1]) : temp, [](DeeProgress p) { line("measuring", p.fraction); }, &interrupted));
    if (files.size() < 2) std::filesystem::remove(temp);
    return 0;
}

int encode(const Args& a) {
    DeeOptions o;
    Args files, rates;
    std::vector<DeeFormat> formats;
    std::string bad;
    bool objects = false, audio = false; // asked for by name
    for (size_t i = 0; i < a.size() && bad.empty(); ++i) {
        const auto& k = a[i];
        if (k.rfind("--", 0) != 0) { files.push_back(k); continue; }
        if (k == "--film") { o.music = false; continue; }
        if (k == "--keep-codec-delay") { o.cutCodecDelay = false; continue; }
        if (k == "--keep-log") { o.keepLog = true; continue; }
        if (k == "--ims-music") { o.imsMusic = true; continue; }
        static const Args valued{"--format", "--rate", "--drc", "--dialnorm", "--warp-mode", "--delay", "--phase-shift", "--objects-as-is", "--elements", "--legacy", "--audio-as-is", "--noise-shaping"};
        if (std::find(valued.begin(), valued.end(), k) == valued.end()) { bad = "unknown option: " + k; break; }
        if (i + 1 == a.size()) { bad = k + " needs a value"; break; }
        const auto& v = a[++i];
        const auto wrong = [&] { bad = "bad value for " + k + ": " + v; };
        const auto onOff = [&](auto& to) { if (v == "on" || v == "off") to = v == "on"; else wrong(); };
        if (k == "--format") {
            for (auto& id : split(v)) if (auto f = byId(id)) formats.push_back(*f); else wrong();
        }
        else if (k == "--rate") rates = split(v);
        else if (k == "--drc") o.drc = v;
        else if (k == "--dialnorm") { if (!number(v, o.dialnorm)) wrong(); }
        else if (k == "--warp-mode") o.warpMode = v;
        else if (k == "--delay") {
            // from_chars for double is not in every libc++ yet; this also keeps the locale and "nan" out.
            const auto dot = v.find('.');
            const auto whole = v.substr(v.rfind('-', 0) == 0 || v.rfind('+', 0) == 0, dot == v.npos ? v.npos : dot - (v[0] == '-' || v[0] == '+'));
            const auto part = dot == v.npos ? std::string("0") : v.substr(dot + 1);
            unsigned w = 0, p = 0;
            if (part.size() > 6 || !number(whole, w) || !number(part, p)) wrong();
            else {
                double f = p;
                for (size_t n = 0; n < part.size(); ++n) f /= 10;
                o.delayMs = (v[0] == '-' ? -1 : 1) * (w + f);
            }
        }
        else if (k == "--phase-shift") onOff(o.phaseShift);
        else if (k == "--objects-as-is") { onOff(o.objectsAsIs); objects = true; }
        else if (k == "--elements") { if (!number(v, o.elements)) wrong(); }
        else if (k == "--legacy") onOff(o.legacyAuthoring);
        else if (k == "--audio-as-is") { onOff(o.audioAsIs); audio = true; }
        else if (k == "--noise-shaping") onOff(o.noiseShaping);
    }
    if (!bad.empty()) return usage(kEncodeUsage, bad);
    if (files.size() < 2) return usage(kEncodeUsage);
    o.input = files[0];
    files.erase(files.begin());
    if (formats.empty()) {
        for (auto& f : files) {
            const auto format = byExtension(f);
            if (!format) return usage(kEncodeUsage, "cannot tell the format of " + f + "; use .ec3, .eb3, .thd, .mlp or .ac4, or --format");
            o.outputs.push_back({*format, f});
        }
    } else if (formats.size() == files.size()) {
        for (size_t i = 0; i < files.size(); ++i) o.outputs.push_back({formats[i], files[i]});
    } else if (files.size() == 1) {
        for (size_t i = 0; i < formats.size(); ++i) o.outputs.push_back({formats[i], deeOutputPath(files[0], formats, i)});
    } else return usage(kEncodeUsage, "give one output name, or one for each format");
    for (auto& r : rates) {
        const auto eq = r.find('=');
        const auto format = eq == r.npos ? std::nullopt : byId(r.substr(0, eq));
        int kbps = 0, used = 0;
        if (!number(eq == r.npos ? r : r.substr(eq + 1), kbps) || kbps <= 0 || (eq != r.npos && !format)) return usage(kEncodeUsage, "bad value for --rate: " + r);
        for (auto& out : o.outputs)
            if (format ? out.format == *format : !deeInfo(out.format).rates.empty()) { out.dataRate = kbps; ++used; }
        if (!used) return usage(kEncodeUsage, "--rate " + r + " matches no output");
    }
    if (const auto tools = o.toolsDir.empty() ? findDeeTools() : o.toolsDir; !tools.empty() && findDeeShim(tools).empty()) {
        // What was asked for by name stays, and fails with a reason.
        const auto plain = withoutShimExtras(o);
        if ((o.objectsAsIs && !objects) || (o.audioAsIs && !audio)) std::fputs("note: dee_shim was not found, so DEE smooths object metadata and processes TrueHD audio its own way\n", stderr);
        if (!objects) o.objectsAsIs = plain.objectsAsIs;
        if (!audio) o.audioAsIs = plain.audioAsIs;
    }
    std::signal(SIGINT, [](int) { interrupted = true; });
    const auto r = deeRun(o, [&](DeeProgress p) {
        line(p.stage == DeeProgress::Measure ? "measuring" : "encoding " + o.outputs[size_t(p.output)].file.filename().string(), p.fraction);
    }, &interrupted);
    print(r.loudness);
    for (auto& w : r.warnings) std::fprintf(stderr, "warning: %s\n", w.c_str());
    for (auto& f : r.written) std::printf("wrote %s\n", f.string().c_str());
    for (auto& f : r.failed) std::fprintf(stderr, "error: %s\n", f.c_str());
    return r.failed.empty() ? 0 : 1;
}
Register m("measure", {"<in> [manifest.json]  measure loudness with DEE", measure});
Register e("encode", {"<in> <out.ec3|.eb3|.thd|.ac4>... [options]  encode DD+, TrueHD and AC-4 Atmos; run without arguments for all options", encode});
}
