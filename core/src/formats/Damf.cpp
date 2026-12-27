// Dolby Atmos Master Format: X.atmos and X.atmos.metadata (YAML), X.atmos.audio (CAF).
#include "Internal.h"
#include <algorithm>
#include <cmath>
#include <map>
namespace cuboid::fmt {
namespace {
constexpr const char* kModes[] = {"undefined", "off", "near", "mid", "far"};
// Dolby's tools refuse a whole DAMF that says "mid", so mid is written as undefined. ADM can store it.
const char* writtenMode(BinauralMode m) { return kModes[m == BinauralMode::Mid ? 0 : int(m)]; }
constexpr int kFirstObjectId = 10;

std::string cafHeader(uint32_t sampleRate, int channels, int64_t dataBytes) {
    std::string h = "caff"; putBe(h, 1, 2); putBe(h, 0, 2);
    h += "desc"; putBe(h, 32, 8);
    const double sr = sampleRate; uint64_t bits; std::memcpy(&bits, &sr, 8); putBe(h, bits, 8);
    h += "lpcm";
    for (int v : {2 /* little-endian */, channels * 3, 1, channels, 24}) putBe(h, v, 4);
    h += "data"; putBe(h, dataBytes + 4, 8); putBe(h, 0, 4); // the edit count belongs to the chunk
    return h;
}
std::string yamlName(const fs::path& p) {
    std::string q = "\"";
    for (char c : utf8(p.filename())) { if (c == '"' || c == '\\') q += '\\'; q += c; }
    return q + '"';
}
std::string fpsText(double fps) {
    for (double n : {24.0, 30.0}) if (std::abs(fps - n / 1.001) < 0.006) return fixed(n / 1.001, n == 24 ? 3 : 2);
    return compact(fps, 3);
}
std::string dbText(double db) { return db <= -100 ? "-.inf" : compact(db, 6); }

class DamfWriter final : public MasterWriter {
public:
    ~DamfWriter() override { abort(); }
    void open(const fs::path& p, uint32_t sampleRate, int channels) override {
        abort();
        if (channels < 1 || channels > kMaxChannels) fail("bad channel count");
        path_ = p; rate_ = sampleRate; channels_ = channels; frames_ = 0;
        audio_.open(withSuffix(p, ".audio"));
        audio_.write(cafHeader(rate_, channels_, 0));
        open_ = true;
    }
    void write(const float* const* ch, int frames) override {
        if (!open_) fail("no master is open");
        if (frames <= 0) return;
        pack24(ch, channels_, frames, buf_); audio_.write(buf_); frames_ += frames;
    }
    void finish(Scene s) override {
        if (!open_) fail("no master is open");
        try {
            s.sampleRate = rate_; s.lengthSamples = frames_;
            if (s.channelCount() != channels_) fail("the scene and the audio have different channel counts");
            validate(s);
            audio_.overwrite(0, cafHeader(rate_, channels_, frames_ * channels_ * 3));
            root_.open(path_); root_.write(rootText(s)); root_.close();
            meta_.open(withSuffix(path_, ".metadata")); writeEvents(s); meta_.close();
            audio_.close();
            audio_.commit(); meta_.commit(); root_.commit();
            open_ = false;
        } catch (...) { abort(); throw; }
    }
    void abort() noexcept override { open_ = false; audio_.discard(); meta_.discard(); root_.discard(); }
private:
    std::string rootText(const Scene& s) const {
        std::string t = "version: 0.5.1\npresentations:\n  - type: home\n    simplified: false\n    metadata: "
            + yamlName(withSuffix(path_, ".metadata")) + "\n    audio: " + yamlName(withSuffix(path_, ".audio"))
            + "\n    offset: 0.0\n    fps: " + fpsText(s.fps)
            + "\n    scBedConfiguration: [3]\n    creationTool: Cuboid\n    creationToolVersion: 0.1.0\n";
        if (!s.bed.empty()) t += "    bedInstances:\n      - channels:\n";
        for (auto b : s.bed)
            t += std::string("          - channel: ") + damfName(b) + "\n            ID: " + std::to_string(int(b)) + "\n";
        if (!s.objects.empty()) t += "    objects:\n";
        for (size_t i = 0; i < s.objects.size(); ++i) t += "      - ID: " + std::to_string(kFirstObjectId + i) + "\n";
        return t;
    }
    void writeEvents(const Scene& s) {
        std::string t = "sampleRate: " + std::to_string(rate_) + "\nevents:\n";
        auto common = [](const std::string& gain, int ramp, const char* extra, const char* mode) {
            return "    importance: 1.0\n    gain: " + gain + "\n    rampLength: " + std::to_string(ramp)
                + "\n    trimBypass: false\n" + extra + "    headTrackMode: undefined\n    binauralRenderMode: " + mode + "\n";
        };
        auto head = [](int id, int64_t at) {
            return "  - ID: " + std::to_string(id) + "\n    samplePos: " + std::to_string(at) + "\n";
        };
        for (auto b : s.bed)
            t += head(int(b), 0) + "    active: true\n" + common("0", 0, "", b == BedChannel::LFE ? "off" : "undefined");

        struct Track { std::vector<Keyframe> keys; size_t next = 0; Keyframe written; };
        std::vector<Track> tracks;
        // Events go in time order. A map keeps the next time of each object, so nothing is sorted as a whole.
        std::multimap<int64_t, size_t> queue;
        for (size_t i = 0; i < s.objects.size(); ++i) {
            tracks.push_back({storedKeys(s.objects[i], s.lengthSamples, rate_), 0, {}});
            queue.emplace(0, i);
        }
        while (!queue.empty()) {
            const auto [at, i] = *queue.begin(); queue.erase(queue.begin());
            auto& tr = tracks[i];
            const auto& k = tr.keys[tr.next];
            const auto& st = k.state;
            t += head(kFirstObjectId + int(i), at);
            auto yes = [](bool b) { return b ? "true\n" : "false\n"; };
            const auto pos = "    pos: [" + compact(st.pos.x, 10) + ", " + compact(st.pos.y, 10) + ", " + compact(st.pos.z, 10) + "]\n";
            const auto mode = writtenMode(st.binaural);
            if (tr.next == 0) {
                t += std::string("    active: ") + yes(st.active) + pos + "    snap: " + yes(st.snap)
                    + "    elevation: true\n    zones: all\n    size: " + compact(st.size, 10) + "\n"
                    + common(dbText(st.gainDb), k.ramp, "    dialog: -1\n    music: -1\n    screenFactor: 0.0\n    depthFactor: 0.25\n", mode);
                tr.written = k;
            } else if (!st.active) {
                // Dolby's converter ignores the other fields of an inactive event, so they must not count as written.
                t += "    active: false\n";
                tr.written.state.active = false;
            } else { // Like Dolby's own files: what is left out stays as it was for this ID.
                const auto& p = tr.written;
                if (st.active != p.state.active) t += std::string("    active: ") + yes(st.active);
                t += pos;
                if (st.snap != p.state.snap) t += std::string("    snap: ") + yes(st.snap);
                if (st.size != p.state.size) t += "    size: " + compact(st.size, 10) + "\n";
                if (st.gainDb != p.state.gainDb) t += "    gain: " + dbText(st.gainDb) + "\n";
                if (k.ramp != p.ramp) t += "    rampLength: " + std::to_string(k.ramp) + "\n";
                if (st.binaural != p.state.binaural) t += std::string("    binauralRenderMode: ") + mode + "\n";
                tr.written = k;
            }
            if (++tr.next < tr.keys.size()) queue.emplace(tr.keys[tr.next].sample, i);
            else tr.keys = {};
            if (t.size() > 1 << 20) { meta_.write(t); t.clear(); }
        }
        meta_.write(t);
    }
    fs::path path_; uint32_t rate_ = 0; int channels_ = 0; int64_t frames_ = 0; bool open_ = false;
    OutFile audio_, meta_, root_; std::string buf_;
};

// The files use a small, fixed subset of YAML: "key: value" lines, "- " list items and one-line [a, b] lists.
struct YamlLine { int indent = 0; bool item = false; std::string key, value; };
std::string_view trim(std::string_view s) {
    while (!s.empty() && std::strchr(" \t\r\n", s.front())) s.remove_prefix(1);
    while (!s.empty() && std::strchr(" \t\r\n", s.back())) s.remove_suffix(1);
    return s;
}
bool parseLine(std::string_view s, YamlLine& l) {
    l = {};
    while (l.indent < int(s.size()) && s[size_t(l.indent)] == ' ') ++l.indent;
    s = trim(s);
    if (s.starts_with("- ")) { l.item = true; s = trim(s.substr(2)); }
    if (s.empty() || s[0] == '#') return false;
    const auto colon = s.find(':');
    if (colon == s.npos) return false;
    l.key = trim(s.substr(0, colon)); auto v = trim(s.substr(colon + 1));
    if (!v.empty() && (v[0] == '"' || v[0] == '\'')) {
        const char q = v[0];
        for (size_t i = 1; i < v.size(); ++i) {
            if (q == '"' && v[i] == '\\' && i + 1 < v.size()) ++i;
            else if (v[i] == q) { if (q == '\'' && i + 1 < v.size() && v[i + 1] == q) ++i; else break; }
            l.value += v[i];
        }
    } else {
        if (const auto c = v.find(" #"); c != v.npos) v = trim(v.substr(0, c));
        l.value = v;
    }
    return true;
}
bool isTrue(const std::string& v) { return v == "true" || v == "True" || v == "TRUE"; }

struct DamfReader final : MasterReader {
    Scene s; PcmSource pcm; MasterAudio source;
    explicit DamfReader(const fs::path& path) {
        std::string metaName, audioName; std::vector<int> ids;
        std::vector<int> objectOf; // per audio channel: object index, or -1 for a bed channel
        readRoot(path, metaName, audioName, ids, objectOf);
        auto sibling = [&](const std::string& name, const char* suffix) {
            const auto a = path.parent_path() / fromUtf8(name), b = withSuffix(path, suffix);
            if (!name.empty() && fs::exists(a)) return a;
            if (fs::exists(b)) return b; // the three files were renamed together
            fail("missing " + utf8(name.empty() ? b : a));
        };
        const auto l = readCaf(sibling(audioName, ".audio"));
        if (l.channels != int(ids.size())) fail(utf8(path) + ": the audio has " + std::to_string(l.channels) + " channels, the description " + std::to_string(ids.size()));
        std::vector<int> map(ids.size());
        std::map<int, size_t> byId;
        int bed = 0;
        for (size_t c = 0; c < ids.size(); ++c) {
            const int o = objectOf[c];
            map[size_t(o < 0 ? bed++ : int(s.bed.size()) + o)] = int(c);
            if (o >= 0) byId[ids[c]] = size_t(o);
        }
        s.lengthSamples = l.frames;
        s.name = utf8(path.stem());
        readEvents(sibling(metaName, ".metadata"), byId);
        validate(s);
        source = {audioPath_, l.channels, map};
        pcm.open(audioPath_, l, std::move(map));
    }
    const Scene& scene() const override { return s; }
    const MasterAudio& audio() const override { return source; }
    int read(int64_t start, float* const* ch, int frames) override { return pcm.read(start, ch, frames); }
private:
    fs::path audioPath_;
    void readRoot(const fs::path& path, std::string& meta, std::string& audio, std::vector<int>& ids, std::vector<int>& objectOf) {
        std::ifstream f(path, std::ios::binary);
        if (!f) fail("cannot open " + utf8(path));
        enum { None, Bed, Objects } section = None;
        int sectionIndent = 0, presentations = 0; std::string line; YamlLine l;
        while (std::getline(f, line)) {
            if (!parseLine(line, l)) continue;
            if (section != None && l.indent <= sectionIndent && !(l.item && l.indent == sectionIndent)) section = None;
            if (l.item && l.key == "type" && ++presentations > 1) break; // only the first presentation
            if (section == None) {
                if (l.key == "metadata") meta = l.value;
                else if (l.key == "audio") audio = l.value;
                else if (l.key == "fps") { s.fps = number(l.value.substr(0, l.value.find("df"))); }
                else if (l.key == "bedInstances") { section = Bed; sectionIndent = l.indent; }
                else if (l.key == "objects") { section = Objects; sectionIndent = l.indent; }
            } else if (section == Bed && l.key == "channel") {
                int c = 0; while (c < kMaxBedChannels && l.value != damfName(BedChannel(c))) ++c;
                if (c == kMaxBedChannels) fail(utf8(path) + ": unknown bed channel " + l.value);
                objectOf.push_back(addBedChannel(s, BedChannel(c))); ids.push_back(-1);
            } else if (l.key == "ID") {
                const int id = int(number(l.value));
                if (section == Bed && !ids.empty()) ids.back() = id;
                else if (section == Objects) {
                    objectOf.push_back(int(s.objects.size())); ids.push_back(id); s.objects.push_back({});
                }
            }
        }
        if (ids.empty()) fail(utf8(path) + ": not an Atmos master");
    }
    PcmLayout readCaf(const fs::path& p) {
        audioPath_ = p;
        std::ifstream f(p, std::ios::binary); char h[64];
        const uint64_t size = fs::file_size(p);
        if (!f.read(h, 8) || std::memcmp(h, "caff", 4)) fail(utf8(p) + ": not a CAF file");
        PcmLayout l; bool desc = false; uint64_t at = 8;
        while (f.seekg(std::streamoff(at)) && f.read(h, 12)) {
            const auto bytes = getBe(h + 4, 8); at += 12;
            if (!std::memcmp(h, "desc", 4)) {
                char d[32]; if (!f.read(d, 32)) break;
                const auto rateBits = getBe(d, 8); double rate; std::memcpy(&rate, &rateBits, 8);
                if (std::memcmp(d + 8, "lpcm", 4) || !(rate > 0 && rate < 1e6)) fail(utf8(p) + ": not linear PCM");
                s.sampleRate = uint32_t(rate);
                l.isFloat = getBe(d + 12, 4) & 1; l.bigEndian = !(getBe(d + 12, 4) & 2);
                l.channels = int(getBe(d + 24, 4)); l.bits = int(getBe(d + 28, 4));
                if (l.channels < 1 || l.channels > kMaxChannels || getBe(d + 16, 4) != uint64_t(l.frameBytes())) fail(utf8(p) + ": unsupported layout");
                desc = true;
            } else if (!std::memcmp(h, "data", 4)) {
                if (!desc) break;
                l.offset = at + 4;
                if (size < l.offset) break;
                // -1 means "to the end of the file"; it is what a crashed recorder leaves behind.
                const auto n = std::min(bytes == ~uint64_t(0) || bytes < 4 ? ~uint64_t(0) : bytes - 4, size - l.offset);
                l.frames = int64_t(n / uint64_t(l.frameBytes()));
                return l;
            }
            if (bytes > size - at) break;
            at += bytes;
        }
        fail(utf8(p) + ": no audio data");
    }
    void readEvents(const fs::path& p, const std::map<int, size_t>& byId) {
        std::ifstream f(p, std::ios::binary);
        if (!f) fail("cannot open " + utf8(p));
        std::vector<Keyframe> now(s.objects.size()); // fields carry over from the previous event of the same ID
        int id = -1; int64_t at = 0; bool inEvents = false, pending = false; std::string line; YamlLine l; int lineNo = 0;
        std::vector<YamlLine> fields;
        auto flush = [&] {
            if (!pending) return;
            for (auto& e : fields) { // ID and samplePos carry over from the previous event of any ID
                if (e.key == "ID") id = int(number(e.value));
                else if (e.key == "samplePos") at = int64_t(number(e.value));
            }
            const auto it = byId.find(id);
            if (it != byId.end()) {
                auto& k = now[it->second]; auto& st = k.state; k.sample = at;
                for (auto& [indent, item, key, v] : fields) {
                    if (key == "active") st.active = isTrue(v);
                    else if (key == "snap") st.snap = isTrue(v);
                    else if (key == "size") st.size = std::clamp(number(v), 0.0, 1.0);
                    else if (key == "gain") st.gainDb = std::max(number(v), -100.0);
                    else if (key == "rampLength") k.ramp = int32_t(std::clamp(number(v), 0.0, 2e9));
                    else if (key == "binauralRenderMode") {
                        st.binaural = BinauralMode::Undefined;
                        for (int m = 0; m < 5; ++m) if (v == kModes[m]) st.binaural = BinauralMode(m);
                    } else if (key == "pos") {
                        const auto a = v.find(','), b = v.find(',', a + 1);
                        if (v.size() < 7 || v[0] != '[' || v.back() != ']' || b == v.npos) fail("bad position '" + v + "'");
                        const std::string_view t = v;
                        st.pos = clampToRoom({number(t.substr(1, a - 1)), number(t.substr(a + 1, b - a - 1)), number(t.substr(b + 1, v.size() - b - 2))});
                    }
                }
                auto& keys = s.objects[it->second].keys;
                if (!keys.empty() && at < keys.back().sample) fail("events are not in time order");
                if (at < s.lengthSamples && at >= 0) {
                    if (!keys.empty() && keys.back().sample == at) keys.back() = k; else keys.push_back(k);
                }
            }
            fields.clear(); pending = false;
        };
        try {
            while (std::getline(f, line)) {
                ++lineNo;
                if (!parseLine(line, l)) continue;
                if (l.key == "events" && !l.item) { inEvents = true; continue; }
                if (!inEvents) {
                    if (l.key == "sampleRate" && uint32_t(number(l.value)) != s.sampleRate) fail("the sample rate differs from the audio's");
                    continue;
                }
                if (l.item) flush();
                pending = true; fields.push_back(l);
            }
            flush();
        } catch (const std::exception& e) { fail(utf8(p) + ", line " + std::to_string(lineNo) + ": " + e.what()); }
    }
};
}
std::unique_ptr<MasterReader> openDamf(const fs::path& p) { return std::make_unique<DamfReader>(p); }
}
namespace cuboid { std::unique_ptr<MasterWriter> makeDamfWriter() { return std::make_unique<fmt::DamfWriter>(); } }
