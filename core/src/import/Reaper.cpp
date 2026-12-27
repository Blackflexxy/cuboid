// REAPER project text. The layout of the blocks follows projects saved by REAPER 7.86.
#include "Trace.h"
#include "../formats/Internal.h"
#include <random>
#include <stdexcept>
namespace cuboid {
namespace fs = std::filesystem;
using fmt::compact; using fmt::utf8;
namespace {
struct Plugin { const char* name; const char* file; const char* code; int channels; };
constexpr Plugin kSender{"Cuboid Sender", "Cuboid Sender.vst3", "Csnd", 2}, kComposer{"Cuboid Composer", "Cuboid Composer.vst3", "Ccmp", 2};

uint64_t random64() { static thread_local std::mt19937_64 g{(uint64_t(std::random_device{}()) << 32) ^ std::random_device{}()}; return g(); }
std::string hex(uint64_t v, int digits) { std::string s; while (digits--) s += "0123456789ABCDEF"[v >> (4 * digits) & 15]; return s; }
std::string guid() {
    const auto a = random64(), b = random64();
    return "{" + hex(a >> 32, 8) + "-" + hex(a >> 16, 4) + "-" + hex((a & 0x0fff) | 0x4000, 4) + "-" + hex((b >> 48 & 0x3fff) | 0x8000, 4) + "-" + hex(b, 12) + "}";
}
std::string base64(const std::string& d) {
    static constexpr char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string s;
    for (size_t i = 0; i < d.size(); i += 3) {
        uint32_t v = 0; for (size_t j = 0; j < 3; ++j) v = v << 8 | (i + j < d.size() ? uint8_t(d[i + j]) : 0u);
        for (size_t j = 0; j < 4; ++j) s += j <= std::min<size_t>(3, d.size() - i) ? k[v >> (18 - 6 * j) & 63] : '=';
    }
    return s;
}
std::string unbase64(const std::string& s) {
    std::string d; uint32_t v = 0; int bits = 0;
    for (char c : s) {
        const int x = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (x < 0) continue;
        v = v << 6 | uint32_t(x); bits += 6;
        if (bits >= 8) { bits -= 8; d += char(v >> bits); }
    }
    return d;
}
/// REAPER text has no escapes: the quote has to be a character that the text does not contain.
std::string quoted(std::string s) {
    for (auto& c : s) if (c == '\n' || c == '\r') c = ' ';
    for (char q : {'"', '\'', '`'}) if (s.find(q) == s.npos) return q + s + q;
    for (auto& c : s) if (c == '`') c = '\'';
    return '`' + s + '`';
}
std::string xml(const std::string& s) {
    std::string r;
    for (char c : s) switch (c) {
        case '&': r += "&amp;"; break; case '<': r += "&lt;"; break; case '>': r += "&gt;"; break; case '"': r += "&quot;"; break;
        default: if (uint8_t(c) >= 32) r += c;
    }
    return r;
}
/// JUCE's class ID for a VST3 component: fixed prefix, manufacturer code, plugin code.
std::string classId(const Plugin& p) { return std::string("\xAB\xCD\xEF\x01\x91\x82\xFA\xEB" "Cubd", 12) + p.code; }
/// REAPER's number for a VST3: FNV-1a over the ID with its first three fields in little-endian order, 31 bits.
/// Checked against all 43 VST3 plugins of a real plugin list.
uint32_t reaperId(const std::string& id) {
    static constexpr int order[] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    uint32_t h = 0x811c9dc5; for (int i : order) h = (h ^ uint8_t(id[size_t(i)])) * 16777619u;
    return h & 0x7fffffff;
}
ReaperFx fxOf(const Plugin& p) {
    const auto id = classId(p); std::string h;
    ReaperFx fx; fx.line = std::string("<VST \"VST3: ") + p.name + " (Cuboid)\" \"" + p.file + "\" 0 \"\" " + std::to_string(reaperId(id)) + "{";
    for (char c : id) fx.line += hex(uint8_t(c), 2);
    fx.line += "} \"\"";
    fmt::putLe(h, reaperId(id), 4); fmt::putLe(h, 0xfeed5eeeu, 4);
    for (int side = 0; side < 2; ++side) { fmt::putLe(h, p.channels, 4); for (int c = 0; c < p.channels; ++c) fmt::putLe(h, uint64_t(1) << c, 8); }
    fmt::putLe(h, 0, 4); fmt::putLe(h, 1, 4); fmt::putLe(h, 0xffff, 4);
    fx.header = base64(h);
    return fx;
}

struct Text {
    std::string s; int depth = 0;
    void line(const std::string& t) { if (t == ">") --depth; s.append(size_t(depth) * 2, ' '); s += t; s += '\n'; if (t[0] == '<') ++depth; }
};
void fx(Text& o, const ReaperFx& f, const std::string& state) {
    // copyXmlToBinary(), then the end marker of the JUCE wrapper with "no private data".
    std::string body = "VC2!"; fmt::putLe(body, state.size(), 4); body += state;
    std::string tail(9, '\0'); tail.append(8, '\0'); tail += "JUCEPrivateData";
    body += tail;
    std::string blob; fmt::putLe(blob, body.size(), 4); fmt::putLe(blob, 1, 4); blob += body; blob.append(8, '\0'); // no controller state
    auto header = unbase64(f.header);
    if (header.size() < 12) throw std::runtime_error("unexpected plugin block");
    for (size_t i = 0; i < 4; ++i) header[header.size() - 12 + i] = char(blob.size() >> (8 * i));
    o.line(f.line); o.line(base64(header));
    const auto b = base64(blob);
    for (size_t i = 0; i < b.size(); i += 128) o.line(b.substr(i, 128));
    o.line("AAAAAAAA"); o.line(">");
    o.line("FLOATPOS 0 0 0 0"); o.line("FXID " + guid());
}
std::string param(SendParam p, double v) { return std::string("<PARAM id=\"") + paramId(p) + "\" value=\"" + compact(v, 9) + "\"/>"; }
std::string senderState(const ImportPlan& plan, const ImportTrack& t) {
    const auto& s = t.state;
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?> <CuboidSender session=\"" + xml(plan.session) + "\" name=\"" + xml(t.name)
        + "\" colour=\"0\" mono=\"1\" id=\"" + std::to_string(random64() >> 1 & ~uint64_t(1)) + "\">"
        + param(SendParam::X, s.pos.x) + param(SendParam::Y, s.pos.y) + param(SendParam::Z, s.pos.z) + param(SendParam::Size, s.size)
        + param(SendParam::Gain, s.gainDb) + param(SendParam::Width, 1) + param(SendParam::Snap, s.snap)
        + param(SendParam::Binaural, int(s.binaural)) + param(SendParam::Assign, t.bed + 1) + param(SendParam::Output, 0) + "</CuboidSender>";
}
void envelope(Text& o, const std::string& head, const std::vector<ImportPoint>& p, double rate, double at, const std::function<double(double)>& map) {
    o.line(head); o.line("EGUID " + guid());
    for (auto* l : {"ACT 1 -1", "VIS 0 1 1", "LANEHEIGHT 0 0", "ARM 0", "DEFSHAPE 0 -1 -1"}) o.line(l);
    for (auto& q : p) o.line("PT " + compact(at + double(q.sample) / rate, 12) + " " + compact(map(q.value), 10) + " 0");
    o.line(">");
}
std::string fileName(const fs::path& file, const fs::path& dir) {
    std::error_code e;
    const auto f = fs::absolute(file, e).lexically_normal(), d = fs::absolute(dir, e).lexically_normal();
    return utf8(!dir.empty() && fs::equivalent(f.parent_path(), d, e) ? f.filename() : f);
}
void track(Text& o, const ImportPlan& plan, const ImportTrack& t, const ReaperChunkOptions& opt) {
    using F = ImportTrack::Folder;
    const double rate = plan.sampleRate; const auto id = guid();
    auto secs = [&](int64_t s) { return compact(double(s) / rate, 12); };
    o.line("<TRACK " + id); o.line("NAME " + quoted(t.name));
    for (auto* l : {"PEAKCOL 16576", "BEAT 0" /* items and envelopes stay in seconds when the tempo changes */, "AUTOMODE 0", "VOLPAN 1 0 -1 -1 1", "MUTESOLO 0 0 0", "IPHASE 0"}) o.line(l);
    o.line(t.folder == F::Parent ? "ISBUS 1 1" : t.folder == F::LastChild ? "ISBUS 2 -1" : "ISBUS 0 0");
    if (t.folder == F::Parent) o.line("BUSCOMP 1 0 0 0 0"); // children folded away
    o.line("NCHAN 2"); o.line("FX 1"); o.line("TRACKID " + id); o.line("MAINSEND 1 0");
    if (t.sender) {
        o.line("<FXCHAIN");
        for (auto* l : {"SHOW 0", "LASTSEL 0", "DOCKED 0", "BYPASS 0 0 0"}) o.line(l);
        fx(o, opt.sender.line.empty() ? fxOf(kSender) : opt.sender, senderState(plan, t));
        for (auto& c : t.curves)
            envelope(o, "<PARMENV " + std::to_string(int(c.param)) + " 0 1 0.5", c.points, rate, opt.at, [&](double v) { return toHost(c.param, v); });
        o.line("WAK 0 0"); o.line(">");
    }
    for (auto& i : t.items) {
        o.line("<ITEM"); o.line("POSITION " + compact(opt.at + double(i.start) / rate, 12)); o.line("SNAPOFFS 0"); o.line("LENGTH " + secs(i.length));
        // No automatic fades: items are cut where the object switches.
        for (auto* l : {"LOOP 0", "ALLTAKES 0", "FADEIN 1 0 0 1 0 0 0", "FADEOUT 1 0 0 1 0 0 0", "MUTE 0 0", "SEL 0"}) o.line(l);
        o.line("IGUID " + guid()); o.line("NAME " + quoted(i.name));
        // Pan law 0 dB, or a project with another one would turn mono channels down.
        o.line("VOLPAN 1 0 " + compact(i.gainCurve.empty() ? i.gain : 1.0, 12) + " 1"); o.line("SOFFS " + secs(i.offset)); o.line("PLAYRATE 1 1 0 -1 0 0.0025");
        o.line("CHANMODE " + std::to_string(reaperMonoMode(i.channel))); o.line("GUID " + guid());
        o.line("<SOURCE WAVE"); o.line("FILE " + quoted(fileName(plan.files[size_t(i.file)].path, opt.projectDir))); o.line(">");
        if (!i.gainCurve.empty()) envelope(o, "<VOLENV", i.gainCurve, rate, 0, [](double v) { return v; });
        o.line(">");
    }
    o.line(">");
}
}
std::string reaperTrack(const ImportPlan& plan, size_t t, const ReaperChunkOptions& opt) { Text o; track(o, plan, plan.tracks.at(t), opt); return o.s; }
std::string reaperProject(const ImportPlan& plan, const fs::path& dir) {
    Text o;
    o.line("<REAPER_PROJECT 0.1 \"7.0\""); o.line("PANLAW 1"); o.line("SAMPLERATE " + std::to_string(plan.sampleRate) + " 1 0");
    for (auto* l : {"TEMPO 120 4 4", "MASTER_NCH 2 2", "MASTER_VOLUME 1 0 -1 -1 1", "MASTER_FX 1", "<MASTERFXLIST", "SHOW 0", "LASTSEL 0", "DOCKED 0", "BYPASS 0 0 0"}) o.line(l);
    fx(o, fxOf(kComposer), "<?xml version=\"1.0\" encoding=\"UTF-8\"?> <CuboidComposer session=\"" + xml(plan.session)
        + "\"><PARAM id=\"layout\" value=\"0\"/><PARAM id=\"level\" value=\"0\"/><PARAM id=\"input\" value=\"0\"/></CuboidComposer>");
    o.line("WAK 0 0"); o.line(">");
    ReaperChunkOptions opt; opt.projectDir = dir;
    for (auto& t : plan.tracks) track(o, plan, t, opt);
    o.line(">");
    return o.s;
}
ImportPlan importToReaper(const fs::path& master, const fs::path& rpp, ImportOptions opt) {
    const auto dir = fs::absolute(rpp).parent_path();
    if (opt.splitDir.empty()) opt.splitDir = dir;
    auto reader = openMaster(master);
    auto plan = planImport(*reader, opt);
    const auto text = reaperProject(plan, dir);
    writeSplit(plan, *reader);
    fmt::OutFile f; f.open(rpp); f.write(text); f.close(); f.commit();
    return plan;
}
}
