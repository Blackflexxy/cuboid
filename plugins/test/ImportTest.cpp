// Plays imported projects without REAPER: reads the .rpp text, runs its automation and items through real Senders and
// a real Composer, exports, and compares with the master that was imported.
// usage: cuboid_import_test <work dir> [<Cuboid Sender.vst3>] [<master> ...]
#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#endif
#include "../composer/ComposerEditor.h"
#include "../sender/SenderEditor.h"
JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE("-Wshadow-field-in-constructor", "-Wnon-virtual-dtor", "-Wpragma-pack", "-Wextra-semi")
#include <pluginterfaces/base/ibstream.h>
#include <pluginterfaces/vst/ivstaudioprocessor.h>
#include <pluginterfaces/vst/ivstmessage.h>
#include <pluginterfaces/vst/ivsteditcontroller.h>
#include <pluginterfaces/vst/ivstparameterchanges.h>
#include <pluginterfaces/vst/ivstprocesscontext.h>
JUCE_END_IGNORE_WARNINGS_GCC_LIKE
#include <fstream>
#include <iostream>
using namespace cuboid;
using namespace juce;
static int failures = 0;
#define CHECK(x) do { if (!(x)) { ++failures; std::cout << "  FAIL line " << __LINE__ << ": " #x "\n"; } } while (0)
static std::string sessionName(const char* what) { return std::string("imptest-") + what + "-" + String::toHexString(Random::getSystemRandom().nextInt()).toStdString(); }

// ---- the project text ----
struct Block {
    std::vector<std::string> head; std::vector<std::vector<std::string>> lines; std::vector<Block> blocks;
    const Block* find(const std::string& n) const { for (auto& b : blocks) if (b.head[0] == n) return &b; return nullptr; }
    const std::vector<std::string>* line(const std::string& n) const { for (auto& l : lines) if (l[0] == n) return &l; return nullptr; }
    double number(const std::string& n, size_t i) const { auto* l = line(n); return l && l->size() > i ? std::stod((*l)[i]) : std::nan(""); }
};
static std::vector<std::string> words(const std::string& l) {
    std::vector<std::string> w; size_t i = 0;
    while (i < l.size()) {
        if (l[i] == ' ') { ++i; continue; }
        if (l[i] == '"' || l[i] == '\'' || l[i] == '`') { const auto e = l.find(l[i], i + 1); if (e == l.npos) throw std::runtime_error("open quote: " + l); w.push_back(l.substr(i + 1, e - i - 1)); i = e + 1; }
        else { const auto e = std::min(l.find(' ', i), l.size()); w.push_back(l.substr(i, e - i)); i = e; }
    }
    return w;
}
static Block parse(std::istream& in) {
    std::vector<Block> stack; std::string l;
    while (std::getline(in, l)) {
        l.erase(0, l.find_first_not_of(' '));
        if (l.empty()) continue;
        if (l[0] == '<') { Block b; b.head = words(l.substr(1)); stack.push_back(std::move(b)); }
        else if (l == ">") {
            if (stack.empty()) throw std::runtime_error("one > too many");
            auto b = std::move(stack.back()); stack.pop_back();
            if (stack.empty()) return b;
            stack.back().blocks.push_back(std::move(b));
        } else { if (stack.empty()) throw std::runtime_error("text outside a block"); stack.back().lines.push_back(words(l)); }
    }
    throw std::runtime_error("a block is not closed");
}
/// The bytes a VST3 gets in setState(). Checks REAPER's framing on the way.
static MemoryBlock vstState(const Block& vst) {
    MemoryOutputStream header, body;
    CHECK(Base64::convertFromBase64(header, vst.lines.front()[0]));
    String all; for (size_t i = 1; i + 1 < vst.lines.size(); ++i) all << vst.lines[i][0];
    CHECK(Base64::convertFromBase64(body, all));
    auto u32 = [](const MemoryOutputStream& m, size_t at) { return ByteOrder::littleEndianInt(static_cast<const char*>(m.getData()) + at); };
    const auto braces = vst.head[5]; const auto id = std::stoul(braces);
    CHECK(header.getDataSize() == 60 && u32(header, 0) == id && u32(header, 4) == 0xfeed5eee);
    CHECK(u32(header, 48) == body.getDataSize()); CHECK(u32(body, 0) + 16 == body.getDataSize());
    return {static_cast<const char*>(body.getData()) + 8, u32(body, 0)};
}
struct Envelope { std::vector<std::pair<double, double>> p; size_t at = 0; };
static std::map<const Block*, Envelope> envelopes; // of the open project
static double envAt(const Block* env, double t, double otherwise) {
    if (!env) return otherwise;
    // Linear between points. Asked for every sample, so it remembers where the last search ended.
    auto& [p, c] = envelopes[env];
    if (p.empty()) for (auto& l : env->lines) if (l[0] == "PT") p.push_back({std::stod(l[1]), std::stod(l[2])});
    while (c > 0 && p[c].first > t) --c;
    while (c + 1 < p.size() && p[c + 1].first <= t) ++c;
    if (t <= p[c].first || c + 1 == p.size()) return p[c].second;
    return p[c].second + (p[c + 1].second - p[c].second) * (t - p[c].first) / (p[c + 1].first - p[c].first);
}
/// Any one channel of a 24-bit CAF (either byte order) or WAV.
struct RawFile {
    std::ifstream f; bool big = false; int channels = 0; int64 offset = 0, frames = 0; std::vector<char> buf;
    explicit RawFile(const File& file) : f(file.getFullPathName().toStdString(), std::ios::binary) {
        char h[12]; f.read(h, 12); const bool caf = !std::memcmp(h, "caff", 4); CHECK(f && (caf || !std::memcmp(h, "RIFF", 4)));
        for (int64 at = caf ? 8 : 12; f.seekg(at) && f.read(h, caf ? 12 : 8);) {
            const auto n = caf ? int64(ByteOrder::bigEndianInt64(h + 4)) : int64(ByteOrder::littleEndianInt(h + 4)); at += caf ? 12 : 8;
            if (!std::memcmp(h, "desc", 4)) { char d[32]; f.read(d, 32); channels = int(ByteOrder::bigEndianInt(d + 24)); big = !(ByteOrder::bigEndianInt(d + 12) & 2); CHECK(ByteOrder::bigEndianInt(d + 28) == 24); }
            if (!std::memcmp(h, "fmt ", 4)) { char d[16]; f.read(d, 16); channels = ByteOrder::littleEndianShort(d + 2); CHECK(ByteOrder::littleEndianShort(d + 14) == 24); }
            if (!std::memcmp(h, "data", 4)) { offset = at + (caf ? 4 : 0); frames = (file.getSize() - offset) / (channels * 3); if (n > 0) frames = jmin(frames, (n - (caf ? 4 : 0)) / (channels * 3)); return; }
            at += n + (caf ? 0 : (n & 1));
        }
        CHECK(false);
    }
    void add(int channel, int64 at, int n, float* out, const std::function<double(int)>& gain) {
        const int64 a = jmax<int64>(0, at), b = jmin<int64>(frames, at + n);
        if (b <= a) return;
        CHECK(channel < channels);
        buf.resize(size_t((b - a) * channels * 3)); f.clear(); f.seekg(offset + a * channels * 3); f.read(buf.data(), std::streamsize(buf.size()));
        for (int64 i = a; i < b; ++i) { const auto* p = buf.data() + size_t(((i - a) * channels + channel) * 3); out[i - at] += float(double(big ? ByteOrder::bigEndian24Bit(p) : ByteOrder::littleEndian24Bit(p)) / 8388608.0 * gain(int(i - at))); }
    }
};

struct Head : AudioPlayHead {
    int64 pos = 0; bool playing = false;
    Optional<PositionInfo> getPosition() const override { PositionInfo p; p.setTimeInSamples(pos); p.setIsPlaying(playing); return p; }
};
/// What a host sends for an envelope in one block.
enum class Host { Points /* every point at its sample, plus the block's ends */, BlockStart /* one value, for the block's first sample */, BlockEnd };
/// One track with a Sender, fed by its own items or by those of its child tracks.
struct Track {
    SenderProcessor p; const Block* env[kSendParams] = {}; std::vector<const Block*> items; std::string name;
    std::vector<float> l;
    Track(const Block& t, Head& h, double rate, int size) : name((*t.line("NAME"))[1]), l(size_t(size)) {
        const auto* fx = t.find("FXCHAIN");
        const auto state = vstState(*fx->find("VST"));
        p.setPlayHead(&h); p.setRateAndBufferSizeDetails(rate, size);
        p.setStateInformation(state.getData(), int(state.getSize()));
        CHECK(p.mono() && !p.stereo() && p.name().toStdString() == name);
        for (auto& b : fx->blocks) if (b.head[0] == "PARMENV") { const int i = std::stoi(b.head[1]); CHECK(p.getParameters()[i]->getName(50).isNotEmpty()); env[i] = &b; }
        p.prepareToPlay(rate, size);
        for (auto& b : t.blocks) if (b.head[0] == "ITEM") items.push_back(&b);
    }
    void run(std::map<std::string, RawFile>& files, const File& dir, int64 pos, int n, double rate, Host host) {
        std::fill(l.begin(), l.end(), 0.0f);
        for (auto* i : items) {
            const auto start = int64(std::llround(i->number("POSITION", 1) * rate)), len = int64(std::llround(i->number("LENGTH", 1) * rate)), off = int64(std::llround(i->number("SOFFS", 1) * rate));
            const int64 a = jmax(pos, start), b = jmin(pos + n, start + len);
            if (b <= a) continue;
            const auto source = (*i->find("SOURCE")->line("FILE"))[1];
            auto it = files.find(source); if (it == files.end()) it = files.emplace(source, dir.getChildFile(String::fromUTF8(source.c_str()))).first;
            const auto* v = i->find("VOLENV"); const double g = i->number("VOLPAN", 3);
            it->second.add([m = int(i->number("CHANMODE", 1))] { return m > 66 ? m - 67 : m - 3; }(), a - start + off, int(b - a), l.data() + (a - pos), [&](int k) { return g * envAt(v, double(a - start + k) / rate, 1); });
        }
        auto params = p.getParameters(); auto& points = p.automation(); points.clear();
        static constexpr int lane[kSendParams] = {HostAutomation::X, HostAutomation::Y, HostAutomation::Z, HostAutomation::Size, HostAutomation::Gain, HostAutomation::Width, HostAutomation::Snap, -1, -1, -1};
        for (int i = 0; i < kSendParams; ++i) {
            if (!env[i]) continue;
            const double t0 = double(pos) / rate, t1 = double(pos + n - 1) / rate;
            auto put = [&](int at, double v) { if (lane[i] >= 0) points.add(lane[i], at, fromHost(SendParam(i), v)); };
            const double first = envAt(env[i], t0, 0), last = envAt(env[i], t1, 0);
            if (host == Host::Points) {
                put(0, first);
                for (auto& q : env[i]->lines) if (q[0] == "PT") if (const double t = std::stod(q[1]); t > t0 && t < t1) put(int(std::llround((t - t0) * rate)), std::stod(q[2]));
                put(n - 1, last);
            }
            params[i]->setValueNotifyingHost(float(host == Host::BlockStart ? first : last));
        }
        AudioBuffer<float> b(2, n); for (int c = 0; c < 2; ++c) b.copyFrom(c, 0, l.data(), n);
        MidiBuffer m; p.processBlock(b, m);
    }
};
struct Session { Block project; std::vector<std::unique_ptr<Track>> tracks; };
/// "Opens" a project. Folder parents take the items of the tracks up to the end of the folder.
static void open(Session& s, const std::string& text, Head& h, double rate, int block) {
    std::istringstream in(text); s.project = parse(in); envelopes.clear();
    int depth = 0;
    for (auto& t : s.project.blocks) {
        if (t.head[0] != "TRACK") continue;
        if (t.find("FXCHAIN")) { CHECK(depth == 0); s.tracks.push_back(std::make_unique<Track>(t, h, rate, block)); }
        else { CHECK(depth == 1); for (auto& b : t.blocks) if (b.head[0] == "ITEM") s.tracks.back()->items.push_back(&b); }
        depth += int(t.number("ISBUS", 2));
    }
    CHECK(depth == 0);
}
/// Bounces the project to `out` through a Composer whose state is the project's too.
static bool bounce(const std::string& text, const File& dir, const File& out, int64 length, double rate, int block, Host host) {
    Head h; Session s; open(s, text, h, rate, block);
    ComposerProcessor c; const auto state = vstState(*s.project.find("MASTERFXLIST")->find("VST"));
    c.setPlayHead(&h); c.setNonRealtime(true); c.setRateAndBufferSizeDetails(rate, block);
    c.setStateInformation(state.getData(), int(state.getSize())); c.prepareToPlay(rate, block); c.refresh();
    CHECK(!s.tracks.empty() && c.session() == s.tracks[0]->p.session()); CHECK(c.sources().size() == s.tracks.size());
    ExportOptions o; o.adm = out.hasFileExtension("wav"); o.file = out; c.setExportOptions(o);
    if (const auto e = c.arm(); e.isNotEmpty()) { std::cout << e << "\n"; CHECK(false); return false; }
    std::map<std::string, RawFile> files; AudioBuffer<float> b(2, block); MidiBuffer m;
    h.playing = true;
    for (h.pos = 0; h.pos < length; h.pos += block) {
        const int n = int(jmin<int64>(block, length - h.pos));
        for (auto& t : s.tracks) t->run(files, dir, h.pos, n, rate, host);
        AudioBuffer<float> v(b.getArrayOfWritePointers(), 2, n); v.clear(); c.processBlock(v, m);
    }
    c.releaseResources();
    for (int i = 0; i < 12000 && c.takeStatus()->phase < Take::Phase::Done; ++i) Thread::sleep(5);
    const auto t = *c.takeStatus(); if (t.phase != Take::Phase::Done) std::cout << t.error << "\n";
    CHECK(t.phase == Take::Phase::Done); return t.phase == Take::Phase::Done;
}
/// For any layout: every item's object against the track that plays it.
static void compareVoices(MasterReader& original, MasterReader& played, const ImportPlan& plan) {
    const auto &s = original.scene(), &t = played.scene();
    double pos = 0, audio = 0; int64 worst = 0; size_t worstVoice = 0; int voice = -1; const int beds = int(t.bed.size());
    struct Part { const ImportItem* item; int64 until; };
    std::vector<std::vector<Part>> voices;
    for (auto& k : plan.tracks) {
        if (k.bed >= 0) continue;
        if (k.sender) { ++voice; voices.emplace_back(); }
        for (auto& i : k.items) voices[size_t(voice)].push_back({&i, i.start + i.length});
    }
    CHECK(int(t.objects.size()) == int(voices.size()));
    constexpr int block = 4096;
    std::vector<std::vector<float>> x(size_t(s.channelCount()), std::vector<float>(block)), y(size_t(t.channelCount()), std::vector<float>(block)); std::vector<float*> px, py;
    for (auto& v : x) px.push_back(v.data());
    for (auto& v : y) py.push_back(v.data());
    for (auto& v : voices) { std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.item->start < b.item->start; }); for (size_t i = 0; i + 1 < v.size(); ++i) v[i].until = jmin(v[i].until, int64(v[i + 1].item->start)); }
    for (int64 at = 0; at < s.lengthSamples; at += block) {
        const int n = int(jmin<int64>(block, s.lengthSamples - at)); original.read(at, px.data(), n); played.read(at, py.data(), n);
        for (size_t v = 0; v < voices.size(); ++v) {
            std::vector<double> sum(size_t(n), 0.0);
            for (auto& q : voices[v]) {
                const auto& i = *q.item; const int64 a = jmax<int64>(at, i.start), b = jmin<int64>(at + n, i.start + i.length);
                for (int64 k = a; k < b; ++k) sum[size_t(k - at)] += double(x[s.bed.size() + size_t(i.object)][size_t(k - at)]) * std::pow(10.0, stateAt(s.objects[size_t(i.object)], jmin(k, int64(i.start + i.length - 1))).gainDb / 20);
                // The export has a grid of 64 samples, so around a jump the track may be anywhere on the way.
                for (int64 k = jmax<int64>(at, i.start + 130); k < jmin<int64>(at + n, q.until); k += 64) {
                    const auto w = stateAt(s.objects[size_t(i.object)], k).pos, got = stateAt(t.objects[v], k).pos; Vec3 lo = w, hi = w;
                    if (jmax(std::abs(w.x - got.x), std::abs(w.y - got.y), std::abs(w.z - got.z)) > 0.002)
                        for (int64 m = jmax<int64>(0, k - 130); m <= k + 130; m += 13) { const auto z = stateAt(s.objects[size_t(i.object)], m).pos; lo = {jmin(lo.x, z.x), jmin(lo.y, z.y), jmin(lo.z, z.z)}; hi = {jmax(hi.x, z.x), jmax(hi.y, z.y), jmax(hi.z, z.z)}; }
                    pos = jmax(pos, jmax(lo.x - got.x, got.x - hi.x), jmax(lo.y - got.y, got.y - hi.y), jmax(lo.z - got.z, got.z - hi.z));
                }
            }
            for (int k = 0; k < n; ++k) if (const double e = std::abs(sum[size_t(k)] - double(y[size_t(beds) + v][size_t(k)])); e > audio) { audio = e; worst = at + k; worstVoice = v; }
        }
    }
    std::cout << "  voices: " << voices.size() << ", handovers " << plan.handovers << "; position error " << pos << ", audio error " << audio << " in voice " << worstVoice + 1 << " at " << worst << "\n";
    CHECK(pos < 0.004); CHECK(audio < 1e-3);
}
static void roundTrip(const std::string& master, const File& dir) {
    auto r = openMaster(master); const auto& s = r->scene();
    std::cout << "round trip " << master << ": " << s.objects.size() << " objects, " << double(s.lengthSamples) / s.sampleRate << " s\n";
    for (auto layout : {ImportLayout::PerObject, ImportLayout::Voices}) {
        const File rpp = dir.getChildFile(layout == ImportLayout::Voices ? "voices.rpp" : "object.rpp");
        ImportOptions o; o.layout = layout; o.session = sessionName("play");
        const auto plan = importToReaper(master, rpp.getFullPathName().toStdString(), o);
        for (int block : {512, 2048}) for (auto host : {Host::Points, Host::BlockEnd, Host::BlockStart}) {
            if (layout == ImportLayout::Voices && (block != 512 || host != Host::Points)) continue;
            const File out = dir.getChildFile("back.atmos");
            if (!bounce(rpp.loadFileAsString().toStdString(), dir, out, s.lengthSamples, s.sampleRate, block, host)) return;
            auto b = openMaster(toPath(out)); CHECK(b->scene().lengthSamples == s.lengthSamples);
            if (layout == ImportLayout::Voices) { compareVoices(*r, *b, plan); continue; }
            const auto raw = compareMasters(*r, *b), slack = compareMasters(*r, *b, 0, 130);
            CHECK(raw.unmatched == 0);
            std::cout << "  block " << block << (host == Host::Points ? ", points inside:  " : host == Host::BlockEnd ? ", value of the end: " : ", value of the start:")
                      << " position error " << raw.position << " (" << slack.position << " outside 130 samples around jumps), size " << slack.size << ", audio " << raw.audio << "\n";
            if (host == Host::Points) std::cout << "    worst: object " << slack.positionObject << " at " << slack.positionAt << ", audio channel " << raw.audioChannel << " at " << raw.audioAt << "\n";
            if (host == Host::Points) { CHECK(slack.position < 0.004); CHECK(slack.size < 0.005); CHECK(raw.audio < 2e-3); }
        }
    }
}

// ---- the built VST3 ----
namespace vst {
using namespace Steinberg;
struct Queue final : Vst::IParamValueQueue {
    Vst::ParamID id = 0; std::vector<std::pair<int32, double>> p;
    tresult PLUGIN_API queryInterface(const TUID, void**) override { return kNoInterface; }
    Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
    Steinberg::uint32 PLUGIN_API release() override { return 1; }
    Vst::ParamID PLUGIN_API getParameterId() override { return id; }
    int32 PLUGIN_API getPointCount() override { return int32(p.size()); }
    tresult PLUGIN_API getPoint(int32 i, int32& o, Vst::ParamValue& v) override { o = p[size_t(i)].first; v = p[size_t(i)].second; return kResultTrue; }
    tresult PLUGIN_API addPoint(int32, Vst::ParamValue, int32&) override { return kResultFalse; }
};
struct Changes final : Vst::IParameterChanges {
    std::vector<Queue> q;
    tresult PLUGIN_API queryInterface(const TUID, void**) override { return kNoInterface; }
    Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
    Steinberg::uint32 PLUGIN_API release() override { return 1; }
    int32 PLUGIN_API getParameterCount() override { return int32(q.size()); }
    Vst::IParamValueQueue* PLUGIN_API getParameterData(int32 i) override { return &q[size_t(i)]; }
    Vst::IParamValueQueue* PLUGIN_API addParameterData(const Vst::ParamID&, int32&) override { return nullptr; }
};
struct Stream final : IBStream {
    MemoryBlock d; size_t at = 0;
    tresult PLUGIN_API queryInterface(const TUID, void**) override { return kNoInterface; }
    Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
    Steinberg::uint32 PLUGIN_API release() override { return 1; }
    tresult PLUGIN_API read(void* b, int32 n, int32* got) override { const auto m = std::min(size_t(n), d.getSize() - at); std::memcpy(b, static_cast<char*>(d.getData()) + at, m); at += m; if (got) *got = int32(m); return kResultOk; }
    tresult PLUGIN_API write(void*, int32, int32*) override { return kResultFalse; }
    tresult PLUGIN_API seek(Steinberg::int64 p, int32 mode, Steinberg::int64* r) override { at = size_t(mode == kIBSeekSet ? p : mode == kIBSeekCur ? juce::int64(at) + p : juce::int64(d.getSize()) + p); if (r) *r = Steinberg::int64(at); return kResultOk; }
    tresult PLUGIN_API tell(Steinberg::int64* p) override { *p = Steinberg::int64(at); return kResultOk; }
};
/// The factory of a VST3 bundle, which stays loaded.
static IPluginFactory* load(const File& bundle) {
#if JUCE_MAC
    const auto url = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8*>(bundle.getFullPathName().toRawUTF8()), CFIndex(bundle.getFullPathName().getNumBytesAsUTF8()), true);
    const auto b = CFBundleCreate(nullptr, url); CFRelease(url);
    CHECK(b && CFBundleLoadExecutable(b)); if (!b) return nullptr;
    auto fn = [&](const char* n) { const auto s = CFStringCreateWithCString(nullptr, n, kCFStringEncodingASCII); auto* p = CFBundleGetFunctionPointerForName(b, s); CFRelease(s); return p; };
    CHECK(reinterpret_cast<bool (*)(CFBundleRef)>(fn("bundleEntry"))(b));
    return reinterpret_cast<IPluginFactory* (*)()>(fn("GetPluginFactory"))();
#else
    static DynamicLibrary lib;
    const auto name = bundle.getFileNameWithoutExtension();
#if JUCE_WINDOWS
    CHECK(lib.open(bundle.getChildFile("Contents/x86_64-win/" + name + ".vst3").getFullPathName()));
    if (auto* f = lib.getFunction("InitDll")) reinterpret_cast<bool (*)()>(f)();
#else
    CHECK(lib.open(bundle.getChildFile("Contents/x86_64-linux/" + name + ".so").getFullPathName()));
    if (auto* f = lib.getFunction("ModuleEntry")) reinterpret_cast<bool (*)(void*)>(f)(lib.getNativeHandle());
#endif
    auto* get = lib.getFunction("GetPluginFactory");
    return get ? reinterpret_cast<IPluginFactory* (PLUGIN_API*)()>(get)() : nullptr;
#endif
}
/// A class ID as 32 hex digits. In memory its first three fields are little-endian on Windows.
static String idText(const char* cid) {
    std::array<char, 16> b; std::memcpy(b.data(), cid, 16);
#if COM_COMPATIBLE
    std::reverse(b.begin(), b.begin() + 4); std::reverse(b.begin() + 4, b.begin() + 6); std::reverse(b.begin() + 6, b.begin() + 8);
#endif
    return String::toHexString(b.data(), 16, 0).toUpperCase();
}
/// Loads the real plugin, gives it a track's state from project text, and drives it with points inside a block.
static void check(const File& bundle, const std::string& text) {
    std::cout << "VST3 " << bundle.getFileName() << "\n";
    auto* factory = load(bundle); CHECK(factory); if (!factory) return;
    std::istringstream in(text); const auto project = parse(in); const Block* track = nullptr;
    for (auto& t : project.blocks) if (t.head[0] == "TRACK" && t.find("FXCHAIN") && !t.find("FXCHAIN")->line("nothing") && String((*t.line("NAME"))[1]) == "Corners A") track = &t;
    CHECK(track); const auto& chunk = *track->find("FXCHAIN")->find("VST");
    TUID id, controllerId = {}; bool found = false;
    for (int32 i = 0; i < factory->countClasses(); ++i) {
        PClassInfo c; factory->getClassInfo(i, &c);
        const bool audio = !std::strcmp(c.category, "Audio Module Class");
        if (audio) { std::memcpy(id, c.cid, 16); found = true; } else std::memcpy(controllerId, c.cid, 16);
        if (audio) { const auto hex = idText(c.cid); CHECK(chunk.head[5] == (String(std::stoul(chunk.head[5])) + "{" + hex + "}").toStdString()); CHECK(chunk.head[1] == "VST3: " + std::string(c.name) + " (Cuboid)"); }
    }
    CHECK(found);
    Vst::IComponent* comp = nullptr; CHECK(factory->createInstance(id, Vst::IComponent_iid, reinterpret_cast<void**>(&comp)) == kResultOk);
    comp->initialize(nullptr);
    Vst::IEditController* ctl = nullptr; CHECK(factory->createInstance(controllerId, Vst::IEditController_iid, reinterpret_cast<void**>(&ctl)) == kResultOk);
    ctl->initialize(nullptr);
    { Vst::IConnectionPoint *x = nullptr, *y = nullptr; comp->queryInterface(Vst::IConnectionPoint_iid, reinterpret_cast<void**>(&x)); ctl->queryInterface(Vst::IConnectionPoint_iid, reinterpret_cast<void**>(&y)); if (x && y) { x->connect(y); y->connect(x); } if (x) x->release(); if (y) y->release(); }
    // The numbers in PARMENV are positions in this list.
    static constexpr const char* names[] = {"X", "Y", "Z", "Size", "Gain", "Stereo Width", "Snap", "Binaural Mode", "Assignment", "Track Output"};
    std::vector<Vst::ParamID> ids;
    for (int32 i = 0; i < kSendParams; ++i) {
        Vst::ParameterInfo p{}; CHECK(ctl->getParameterInfo(i, p) == kResultOk); ids.push_back(p.id);
        CHECK(String(CharPointer_UTF16(reinterpret_cast<const CharPointer_UTF16::CharType*>(p.title))) == names[i]);
    }
    Stream st; st.d = vstState(chunk);
    CHECK(comp->setState(&st) == kResultOk);
    st.at = 0; CHECK(ctl->setComponentState(&st) == kResultOk); // hosts give the state to both halves
    for (int i : {0, 1, 2}) CHECK(ctl->getParamNormalized(ids[size_t(i)]) == (i == 1 ? 1.0 : 0.0));
    Vst::IAudioProcessor* proc = nullptr; CHECK(comp->queryInterface(Vst::IAudioProcessor_iid, reinterpret_cast<void**>(&proc)) == kResultOk);
    { FUnknown *u = nullptr, *w = nullptr; proc->queryInterface(FUnknown_iid, reinterpret_cast<void**>(&u)); comp->queryInterface(FUnknown_iid, reinterpret_cast<void**>(&w)); CHECK(u && u == w); u->release(); w->release(); }
    constexpr int n = 2048; Vst::ProcessSetup setup{Vst::kRealtime, Vst::kSample32, n, 48000}; CHECK(proc->setupProcessing(setup) == kResultOk);
    comp->activateBus(Vst::kAudio, Vst::kInput, 0, true); comp->activateBus(Vst::kAudio, Vst::kOutput, 0, true); CHECK(comp->setActive(true) == kResultOk); proc->setProcessing(true);
    const auto session = String(XmlDocument::parse(String::fromUTF8(static_cast<const char*>(st.d.getData()) + 8))->getStringAttribute("session"));
    auto bus = openBus(session.toStdString()); CHECK(bus); int slot = -1;
    for (int i = 0; i < kBusSlots; ++i) if (bus->isLive(i)) slot = i;
    CHECK(slot >= 0); if (slot < 0) return;
    CHECK(bus->source(slot)->name == "Corners A");
    std::vector<float> zero(n), il(n, 0.5f), ir(n, 0.5f), ol(n), orr(n); float *is[] = {il.data(), ir.data()}, *os[] = {ol.data(), orr.data()};
    Vst::AudioBusBuffers ib, ob; ib.numChannels = ob.numChannels = 2; ib.channelBuffers32 = is; ob.channelBuffers32 = os;
    Vst::ProcessContext pc{}; pc.state = Vst::ProcessContext::kPlaying; pc.sampleRate = 48000;
    Vst::ProcessData d; d.processMode = Vst::kRealtime; d.symbolicSampleSize = Vst::kSample32; d.numSamples = n; d.numInputs = d.numOutputs = 1; d.inputs = &ib; d.outputs = &ob; d.processContext = &pc;
    CHECK(proc->process(d) == kResultOk);
    // X jumps from -1 to 1 between samples 699 and 700; Y runs from 1 to -1 between 1000 and 2000.
    Changes c; c.q.resize(2); c.q[0].id = ids[0]; c.q[0].p = {{0, 0.0}, {699, 0.0}, {700, 1.0}, {n - 1, 1.0}}; c.q[1].id = ids[1]; c.q[1].p = {{0, 1.0}, {1000, 1.0}, {2000, 0.0}, {n - 1, 0.0}};
    pc.projectTimeSamples = n; d.inputParameterChanges = &c; CHECK(proc->process(d) == kResultOk);
    std::vector<float> a(n); ObjectState s0, s1; bus->read(slot, 0, true, a.data(), n, s0, s1); CHECK((s1.pos == Vec3{-1, 1, 0})); CHECK(a[5] == 0.5f);
    double worst = 0; bool wall = true;
    for (int at = 0; at < n; at += 4) {
        CHECK(bus->read(slot, n + at, true, a.data(), 4, s0, s1) == BusRead::Ok);
        const double y = at + 4 <= 1001 ? 1 : at + 4 >= 2001 ? -1 : 1 - 2 * (at + 4 - 1001) / 1000.0;
        worst = jmax(worst, std::abs(s1.pos.y - y)); wall = wall && s1.pos.x == (at + 4 <= 700 ? -1.0 : 1.0);
    }
    std::cout << "  jump inside a 2048 block lands on its sample: " << (wall ? "yes" : "no") << "; ramp error " << worst << "\n"; CHECK(wall && worst < 1e-5);
    proc->setProcessing(false); comp->setActive(false); proc->release(); ctl->terminate(); ctl->release(); comp->terminate(); CHECK(comp->release() == 0);
}
}

// ---- a REAPER made of maps ----
struct FakeTrack { std::string chunk; Block block; };
static struct Fake {
    std::vector<std::unique_ptr<FakeTrack>> tracks; int undo = 0, refresh = 0, blocks = 0; std::string undoName; double rate = 48000, fixed = 1, cursor = 0; bool knowsSender = true; int refuseAt = -1, set = 0; std::string sender;
} fake;
static void* fakeApi(const char* name) {
    const std::string n = name;
#define FAKE(fnName, ...) if (n == #fnName) { decltype(ReaperApi::fnName) f = __VA_ARGS__; return reinterpret_cast<void*>(f); }
    FAKE(EnumProjects, [](int, char*, int) { return reinterpret_cast<ReaProject*>(&fake); })
    FAKE(GetProjectPathEx, [](ReaProject*, char* b, int) { b[0] = 0; })
    FAKE(GetCursorPositionEx, [](ReaProject*) { return fake.cursor; })
    FAKE(GetSetProjectInfo, [](ReaProject*, const char* d, double, bool) { return std::string(d) == "PROJECT_SRATE" ? fake.rate : fake.fixed; })
    FAKE(Undo_BeginBlock2, [](ReaProject*) { ++fake.undo; })
    FAKE(Undo_EndBlock2, [](ReaProject*, const char* s, int flags) { --fake.undo; fake.undoName = flags ? s : ""; ++fake.blocks; })
    FAKE(PreventUIRefresh, [](int d) { fake.refresh += d; })
    FAKE(TrackList_AdjustWindows, [](bool) {})
    FAKE(UpdateArrange, []() {})
    FAKE(CountTracks, [](ReaProject*) { return int(fake.tracks.size()); })
    FAKE(GetTrack, [](ReaProject*, int i) { return reinterpret_cast<MediaTrack*>(fake.tracks[size_t(i)].get()); })
    FAKE(DeleteTrack, [](MediaTrack* t) { std::erase_if(fake.tracks, [&](auto& q) { return q.get() == reinterpret_cast<FakeTrack*>(t); }); })
    FAKE(InsertTrackInProject, [](ReaProject*, int i, int) { CHECK(fake.undo == 1); fake.tracks.insert(fake.tracks.begin() + i, std::make_unique<FakeTrack>()); })
    FAKE(GetTrackStateChunk, [](MediaTrack* t, char* b, int size, bool) { const auto& c = reinterpret_cast<FakeTrack*>(t)->chunk; const auto k = std::min(c.size(), size_t(size) - 1); std::memcpy(b, c.data(), k); b[k] = 0; return true; })
    FAKE(SetTrackStateChunk, [](MediaTrack* t, const char* s, bool) { if (fake.set++ == fake.refuseAt) return false; auto* q = reinterpret_cast<FakeTrack*>(t); q->chunk = s; std::istringstream in(q->chunk); q->block = parse(in); return true; })
    FAKE(TrackFX_AddByName, [](MediaTrack* t, const char* s, bool rec, int how) { CHECK(std::string(s) == "VST3:Cuboid Sender (Cuboid)" && !rec && how == -1); if (!fake.knowsSender) return -1; reinterpret_cast<FakeTrack*>(t)->chunk = fake.sender; return 0; })
    FAKE(TrackFX_GetCount, [](MediaTrack* t) { auto* c = reinterpret_cast<FakeTrack*>(t)->block.find("FXCHAIN"); return c && c->find("VST") ? 1 : 0; })
    FAKE(GetFXEnvelope, [](MediaTrack* t, int, int index, bool) -> TrackEnvelope* { for (auto& b : reinterpret_cast<FakeTrack*>(t)->block.find("FXCHAIN")->blocks) if (b.head[0] == "PARMENV" && std::stoi(b.head[1]) == index) return reinterpret_cast<TrackEnvelope*>(const_cast<Block*>(&b)); return nullptr; })
    FAKE(CountEnvelopePoints, [](TrackEnvelope* e) { int c = 0; for (auto& l : reinterpret_cast<Block*>(e)->lines) c += l[0] == "PT"; return c; })
    FAKE(CountTrackMediaItems, [](MediaTrack* t) { int c = 0; for (auto& b : reinterpret_cast<FakeTrack*>(t)->block.blocks) c += b.head[0] == "ITEM"; return c; })
    FAKE(GetTrackMediaItem, [](MediaTrack* t, int i) -> MediaItem* { for (auto& b : reinterpret_cast<FakeTrack*>(t)->block.blocks) if (b.head[0] == "ITEM" && i-- == 0) return reinterpret_cast<MediaItem*>(&b); return nullptr; })
    FAKE(GetActiveTake, [](MediaItem* i) { return reinterpret_cast<MediaItem_Take*>(i); })
    FAKE(GetMediaItemTake_Source, [](MediaItem_Take* i) { return reinterpret_cast<PCM_source*>(i); })
    FAKE(GetMediaSourceNumChannels, [](PCM_source* i) { return RawFile(File(String::fromUTF8((*reinterpret_cast<Block*>(i)->find("SOURCE")->line("FILE"))[1].c_str()))).channels; })
    FAKE(GetMediaItemTakeInfo_Value, [](MediaItem_Take* i, const char* w) { CHECK(std::string(w) == "I_CHANMODE"); return reinterpret_cast<Block*>(i)->number("CHANMODE", 1); })
    FAKE(Main_OnCommandEx, [](int c, int, ReaProject*) { CHECK(c == 40047); })
#undef FAKE
    return nullptr;
}
static void reaperBackend(const std::string& master) {
    std::cout << "REAPER backend, against a stand-in\n";
    auto r = openMaster(master); ImportOptions o; o.session = "Mix 1"; const auto plan = planImport(*r, o);
    {   // what REAPER would say about a fresh Sender: same plugin line, its own file name
        fake.sender = reaperTrack(plan, 0); const auto a = fake.sender.find("\"Cuboid Sender.vst3\""); fake.sender.replace(a, 20, "\"Moved Sender.vst3\"");
    }
    fake.tracks.push_back(std::make_unique<FakeTrack>()); fake.tracks[0]->chunk = "mine"; auto* mine = fake.tracks[0].get();
    const auto api = ReaperApi::load(fakeApi, nullptr);
    const auto notes = buildInReaper(api, plan, 12.5);
    CHECK(notes == plan.warnings);
    CHECK(fake.tracks.size() == plan.tracks.size() + 1 && fake.tracks[0].get() == mine && mine->chunk == "mine");
    CHECK(fake.undo == 0 && fake.refresh == 0 && fake.blocks == 1 && fake.undoName == "Import master");
    for (size_t i = 1; i < fake.tracks.size(); ++i) {
        auto& b = fake.tracks[i]->block; CHECK((*b.line("NAME"))[1] == plan.tracks[i - 1].name); CHECK(b.find("FXCHAIN")->find("VST")->head[2] == "Moved Sender.vst3");
        const double from = double(plan.tracks[i - 1].items[0].start) / 48000; CHECK(std::abs(b.find("ITEM")->number("POSITION", 1) - 12.5 - from) < 1e-9); CHECK(std::abs(b.find("ITEM")->number("SOFFS", 1) - from) < 1e-9);
        const auto s = vstState(*b.find("FXCHAIN")->find("VST")); CHECK(String::fromUTF8(static_cast<const char*>(s.getData()) + 8).contains("session=\"Mix 1\""));
        if (auto* e = b.find("FXCHAIN")->find("PARMENV")) CHECK(e->number("PT", 1) == 12.5);
    }
    auto fails = [&](const char* text) { try { buildInReaper(ReaperApi::load(fakeApi, nullptr), plan, 0); } catch (const std::exception& e) { return String(e.what()).contains(text); } return false; };
    const auto before = fake.tracks.size();
    fake.refuseAt = fake.set + 3; CHECK(fails("refused")); fake.refuseAt = -1;
    CHECK(fake.tracks.size() == before && fake.undo == 0 && fake.refresh == 0 && fake.undoName.empty());
    fake.knowsSender = false; CHECK(fails("does not know")); fake.knowsSender = true; CHECK(fake.tracks.size() == before);
    fake.rate = 44100; CHECK(buildInReaper(api, plan, 0).size() == notes.size() + 1); fake.rate = 48000;
    try { ReaperApi::load([](const char* n) { return std::string(n) == "GetTrack" ? nullptr : fakeApi(n); }, nullptr); CHECK(false); } catch (const std::exception& e) { CHECK(String(e.what()).contains("GetTrack")); }
    ComposerProcessor c; ImportButton b(c, c.reaper()); CHECK(!b.isEnabled() && b.getTooltip().contains("REAPER"));
}
static void png(Component& c, const File& f) { f.deleteFile(); FileOutputStream s(f); PNGImageFormat().writeImageToStream(c.createComponentSnapshot(c.getLocalBounds(), true, 2.0f), s); }
/// Moves with everything that is hard: ramps, interrupted ramps, jumps inside blocks, gain fades, switching off.
static std::string hardMaster(const File& dir) {
    Scene s; s.sampleRate = 48000; s.bed = {BedChannel::LFE};
    auto st = [](double x, double y, double z, double db = 0, double size = 0, bool on = true) { ObjectState o; o.pos = {x, y, z}; o.gainDb = db; o.size = size; o.active = on; return o; };
    s.objects.push_back({"", {{0, 0, st(-1, -1, 0)}, {10007, 20011, st(1, 1, 1)}, {24001, 6000, st(-1, 1, 0)}, {50001, 0, st(1, -1, 1)}, {90003, 0, st(-1, -1, 1)}, {120000, 0, st(0, 0, 0.5, 0, 0.3)}, {150000, 9000, st(1, -1, 0, 0, 1)}}});
    s.objects.push_back({"", {{0, 0, st(0.3, 0.2, 0.1, -6)}, {30000, 24000, st(0.3, 0.2, 0.1, -20)}, {80000, 4800, st(0.3, 0.2, 0.1, -100)}, {120000, 4800, st(0.3, 0.2, 0.1, 3)}}});
    s.objects.push_back({"", {{0, 0, st(1, 1, 1, 0, 0, false)}, {33333, 0, st(1, 1, 1)}, {77777, 0, st(1, 1, 1, 0, 0, false)}, {111111, 480, st(-1, 1, 1)}}});
    s.objects.push_back({"", {{0, 0, st(0, 1, 0, 18)}, {60000, 12000, st(0, 1, 0, 6)}}}); // above the Sender's range
    const auto path = dir.getChildFile("hard.atmos").getFullPathName().toStdString();
    auto w = makeDamfWriter(); w->open(path, 48000, 5); std::vector<std::vector<float>> a(5, std::vector<float>(192000)); std::vector<const float*> p;
    for (size_t c = 0; c < 5; ++c) { for (size_t i = 0; i < 192000; ++i) a[c][i] = 0.1f * std::sin(float(i) * 0.02f * float(c + 1)); p.push_back(a[c].data()); }
    w->write(p.data(), 192000); w->finish(s); return path;
}
int main(int argc, char** argv) {
    if (argc < 2) { std::cout << "usage: cuboid_import_test <work dir> [<Cuboid Sender.vst3>] [<master> ...]\n"; return 2; }
    std::cout << std::unitbuf;
    ScopedJuceInitialiser_GUI gui;
    const File dir = File::getCurrentWorkingDirectory().getChildFile(argv[1]); dir.createDirectory();
    try {
        const auto hard = hardMaster(dir); roundTrip(hard, dir); reaperBackend(hard);
        for (int i = 2; i < argc; ++i) {
            const File f = File::getCurrentWorkingDirectory().getChildFile(argv[i]);
            if (!f.hasFileExtension("vst3")) { roundTrip(f.getFullPathName().toStdString(), dir); continue; }
            Scene s; s.objects.push_back({"Corners A", {{0, 0, {{-1, 1, 0}}}, {24000, 0, {{1, 1, 0}}}}});
            const auto m = dir.getChildFile("one.wav").getFullPathName().toStdString(); auto w = makeAdmWriter(); w->open(m, 48000, 1);
            std::vector<float> x(48000); const float* p = x.data(); w->write(&p, 48000); w->finish(s);
            ImportOptions o; o.session = sessionName("vst3"); vst::check(f, reaperProject(planImport(*openMaster(m), o), dir.getFullPathName().toStdString()));
        }
        { SenderProcessor p; SenderEditor e(p); png(e, dir.getChildFile("sender.png")); e.setSize(660, 440); png(e, dir.getChildFile("sender-min.png")); ComposerProcessor c; ComposerEditor k(c); k.setSize(900, 560); png(k, dir.getChildFile("composer-min.png")); }
    } catch (const std::exception& e) { std::cout << "EXCEPTION " << e.what() << "\n"; ++failures; }
    std::cout << (failures ? "FAILED " + std::to_string(failures) : std::string("all passed")) << "\n";
    return failures != 0;
}
