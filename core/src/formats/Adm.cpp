// ADM BWF: RIFF or RF64 with the chunks JUNK/ds64, fmt, data, axml, chna, dbmd. The structure is the
// one Dolby's tools expect.
#include "Internal.h"
#include "Xml.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <unordered_map>
namespace cuboid::fmt {
namespace {
constexpr const char* kBedNames[] = {"RoomCentricLeft", "RoomCentricRight", "RoomCentricCenter", "RoomCentricLFE",
    "RoomCentricLeftSideSurround", "RoomCentricRightSideSurround", "RoomCentricLeftRearSurround",
    "RoomCentricRightRearSurround", "RoomCentricLeftTopSurround", "RoomCentricRightTopSurround"};
constexpr uint64_t kDataOffset = 116; // RIFF 12, JUNK 8+64, fmt 8+16, data 8
constexpr char kModeCodes[] = {4, 0, 1, 3, 2}; // BinauralMode -> dbmd

std::string hex(uint64_t v, int width) {
    std::string s;
    for (int i = width; i--;) s += "0123456789abcdef"[v >> (4 * i) & 15];
    return s;
}
int64_t ticks(int64_t sample, uint32_t rate) { return sample * 100000 / rate; } // 10 us, rounded down
std::string timeText(int64_t t) {
    auto pad = [](int64_t v, size_t w) { auto s = std::to_string(v); return std::string(w - std::min(w, s.size()), '0') + s; };
    return pad(t / 360000000, 2) + ":" + pad(t / 6000000 % 60, 2) + ":" + pad(t / 100000 % 60, 2) + "." + pad(t % 100000, 5);
}
/// The inverse: finds the sample whose rounded-down time this is.
int64_t parseTime(const std::string& t, uint32_t rate) {
    if (t.empty()) return 0;
    auto bad = [&] { fail("bad time '" + t + "'"); };
    const auto a = t.find(':'), b = t.find(':', a == t.npos ? a : a + 1);
    if (b == t.npos) bad();
    int64_t v[5] = {0, 0, 0, 0, 0}; int digits = 0, part = 0; // h, m, s, fraction, S-denominator
    for (char c : t) {
        if (c == ':' && part < 2) ++part;
        else if (c == '.' && part == 2) part = 3;
        else if (c == 'S' && part == 3) part = 4;
        else if (c >= '0' && c <= '9' && v[part] < 100'000'000'000) { if (part != 3 || digits < 9) { v[part] = v[part] * 10 + (c - '0'); digits += part == 3; } }
        else bad();
    }
    int64_t den = 1;
    if (part == 4) den = v[4]; else for (int i = 0; i < digits; ++i) den *= 10;
    if (den <= 0) bad();
    // One 10 us tick is under half a sample at 48 kHz, so rounding undoes both rounding down and rounding to nearest.
    // At 96 kHz only rounding up undoes what we and Dolby write.
    const int64_t n = v[3] * int64_t(rate);
    const bool up = part == 3 && digits == 5 && rate > 50000;
    return (v[0] * 3600 + v[1] * 60 + v[2]) * int64_t(rate) + (up ? (n + den - 1) / den : (2 * n + den) / (2 * den));
}

std::string dbmd(const Scene& s) {
    std::string d; putLe(d, 0x01000006, 4); // version 1.0.0.6
    auto segment = [&d](int id, const std::string& body) {
        // The checksum counts only the low byte of the size. That matters from 57 channels on.
        auto sum = uint8_t(body.size()); for (char x : body) sum = uint8_t(sum + uint8_t(x));
        d += char(id); putLe(d, body.size(), 2); d += body; d += char(-sum);
    };
    std::string ddp(96, '\0'); // segment 7: Dolby Digital Plus defaults, as the conversion tool writes them
    ddp[1] = 0x47; ddp[5] = 0x60; ddp[8] = ddp[9] = 0x24; ddp[14] = ddp[15] = 2;
    segment(7, ddp);
    // Segment 9 names the authoring tool and carries the frame rate. Dolby's tools refuse a file whose segment 9
    // names a non-Dolby tool, accept a file without one, and we do not claim to be a Dolby tool: so it is left out.
    std::string atmos("\xbd\x6f\x72\xf8", 4); // segment 10: trims (all automatic) and binaural modes
    putLe(atmos, s.channelCount(), 2); atmos += '\0';
    for (int i = 0; i < 9; ++i) { atmos += '\1'; atmos.append(14, '\0'); }
    atmos.append(size_t(s.channelCount()), '\0');
    for (auto b : s.bed) atmos += char(0x80 | (b == BedChannel::LFE ? 0 : 4));
    for (auto& o : s.objects) atmos += char(0x80 | kModeCodes[o.keys.empty() ? 0 : int(o.keys[0].state.binaural)]);
    segment(10, atmos);
    d.append(2, '\0');
    return d;
}

class AdmWriter final : public MasterWriter {
public:
    explicit AdmWriter(uint64_t limit) : limit_(limit) {}
    ~AdmWriter() override { abort(); }
    void open(const fs::path& p, uint32_t sampleRate, int channels) override {
        abort();
        if (channels < 1 || channels > kMaxChannels) fail("bad channel count");
        rate_ = sampleRate; channels_ = channels; frames_ = 0;
        f_.open(p); f_.write(wavHeader(0, 0, 0, rate_, channels_));
        open_ = true;
    }
    void write(const float* const* ch, int frames) override {
        if (!open_) fail("no master is open");
        if (frames <= 0) return;
        pack24(ch, channels_, frames, buf_); f_.write(buf_); frames_ += frames;
    }
    void finish(Scene s) override {
        if (!open_) fail("no master is open");
        try {
            s.sampleRate = rate_; s.lengthSamples = frames_;
            if (s.channelCount() != channels_) fail("the scene and the audio have different channel counts");
            validate(s);
            const uint64_t dataBytes = uint64_t(frames_) * uint64_t(channels_) * 3;
            if (f_.size() & 1) f_.write({"\0", 1});
            const auto axml = f_.size();
            f_.write({"axml\0\0\0\0", 8});
            writeXml(s);
            const auto bytes = f_.size() - axml - 8;
            if (bytes > kRiffLimit) fail("the metadata is too large");
            std::string size; putLe(size, bytes, 4); f_.overwrite(axml + 4, size);
            if (bytes & 1) f_.write({"\0", 1});
            chunk("chna", chna(s)); chunk("dbmd", dbmd(s));
            f_.overwrite(0, wavHeader(f_.size(), dataBytes, frames_, rate_, channels_, limit_));
            f_.close(); f_.commit();
            open_ = false;
        } catch (...) { abort(); throw; }
    }
    void abort() noexcept override { open_ = false; f_.discard(); }
private:
    void chunk(const char* id, const std::string& body) {
        std::string c = id; putLe(c, body.size(), 4); c += body; if (body.size() & 1) c += '\0';
        f_.write(c);
    }
    // Channel i (0-based) of the bed or the objects: "00011001" or "00031001".
    static std::string id(bool bed, size_t i) { return (bed ? "0001" : "0003") + hex(0x1001 + i, 4); }
    static std::string chna(const Scene& s) {
        const int n = s.channelCount(); std::string c; putLe(c, n, 2); putLe(c, n, 2);
        for (int i = 0; i < n; ++i) {
            const bool bed = i < int(s.bed.size()); const auto ch = id(bed, size_t(i) - (bed ? 0 : s.bed.size()));
            putLe(c, i + 1, 2);
            c += "ATU_" + hex(uint64_t(i) + 1, 8) + "AT_" + ch + "_01" + "AP_" + (bed ? "00011001" : ch) + '\0';
        }
        return c;
    }
    void put(int depth, const std::string& t) {
        x_.append(size_t(depth), '\t'); x_ += t; x_ += '\n';
        if (x_.size() > 1 << 20) flushXml();
    }
    void flushXml() { f_.write(x_); x_.clear(); }
    void writeXml(const Scene& s) {
        const size_t nb = s.bed.size(), no = s.objects.size();
        const auto end = timeText(ticks(s.lengthSamples, rate_));
        const auto span = " start=\"00:00:00.00000\" duration=\"" + end + "\">";
        const auto bedObject = nb ? "AO_" + hex(0x1001 + uint64_t(s.bed[0]), 4) : "";
        auto objId = [](size_t i) { return "AO_" + hex(0x100b + i, 4); };
        auto objName = [&](size_t i) { return s.objects[i].name.empty() ? "Atmos_Obj_" + std::to_string(i + 1) : xmlEscape(s.objects[i].name); };
        auto uid = [](size_t i) { return "ATU_" + hex(i + 1, 8); };
        // Calls f(isBed, index, name) for every channel.
        auto each = [&](auto f) {
            for (size_t i = 0; i < nb; ++i) f(true, i, std::string(kBedNames[int(s.bed[i])]));
            for (size_t i = 0; i < no; ++i) f(false, i, objName(i));
        };
        auto pack = [](bool bed, size_t i) { return "AP_" + (bed ? "00011001" : id(false, i)); };
        auto type = [](bool bed) { return bed ? "\" typeDefinition=\"DirectSpeakers\" typeLabel=\"0001\">" : "\" typeDefinition=\"Objects\" typeLabel=\"0003\">"; };

        x_.clear();
        put(0, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>");
        put(0, "<ebuCoreMain xmlns=\"urn:ebu:metadata-schema:ebuCore_2016\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xsi:schemaLocation=\"urn:ebu:metadata-schema:ebuCore_2016 ebucore.xsd\" xml:lang=\"en\">");
        put(1, "<coreMetadata>"); put(2, "<format>"); put(3, "<audioFormatExtended >");
        put(4, "<audioProgramme audioProgrammeID=\"APR_1001\" audioProgrammeName=\"Atmos_Master\" start=\"00:00:00.00000\" end=\"" + end + "\">");
        put(5, "<audioContentIDRef>ACO_1001</audioContentIDRef>"); put(4, "</audioProgramme>");
        put(4, "<audioContent audioContentID=\"ACO_1001\" audioContentName=\"Atmos_Master_Content\">");
        if (nb) put(5, "<audioObjectIDRef>" + bedObject + "</audioObjectIDRef>");
        for (size_t i = 0; i < no; ++i) put(5, "<audioObjectIDRef>" + objId(i) + "</audioObjectIDRef>");
        put(5, "<dialogue mixedContentKind=\"0\">2</dialogue>"); put(4, "</audioContent>");
        if (nb) {
            put(4, "<audioObject audioObjectID=\"" + bedObject + "\" audioObjectName=\"Atmos_Bed_1\"" + span);
            put(5, "<audioPackFormatIDRef>AP_00011001</audioPackFormatIDRef>");
            for (size_t i = 0; i < nb; ++i) put(5, "<audioTrackUIDRef>" + uid(i) + "</audioTrackUIDRef>");
            put(4, "</audioObject>");
        }
        for (size_t i = 0; i < no; ++i) {
            put(4, "<audioObject audioObjectID=\"" + objId(i) + "\" audioObjectName=\"" + objName(i) + "\"" + span);
            put(5, "<audioPackFormatIDRef>" + pack(false, i) + "</audioPackFormatIDRef>");
            put(5, "<audioTrackUIDRef>" + uid(nb + i) + "</audioTrackUIDRef>"); put(4, "</audioObject>");
        }
        if (nb) {
            put(4, std::string("<audioPackFormat audioPackFormatID=\"AP_00011001\" audioPackFormatName=\"AtmosCustomPackFormat1") + type(true));
            for (size_t i = 0; i < nb; ++i) put(5, "<audioChannelFormatIDRef>AC_" + id(true, i) + "</audioChannelFormatIDRef>");
            put(4, "</audioPackFormat>");
        }
        for (size_t i = 0; i < no; ++i) {
            put(4, "<audioPackFormat audioPackFormatID=\"" + pack(false, i) + "\" audioPackFormatName=\"" + objName(i) + type(false));
            put(5, "<audioChannelFormatIDRef>AC_" + id(false, i) + "</audioChannelFormatIDRef>"); put(4, "</audioPackFormat>");
        }
        each([&](bool bed, size_t i, const std::string& name) {
            put(4, "<audioChannelFormat audioChannelFormatID=\"AC_" + id(bed, i) + "\" audioChannelFormatName=\"" + name + type(bed));
            if (bed) {
                const auto p = speakerPosition(s.bed[i]);
                put(5, "<audioBlockFormat audioBlockFormatID=\"AB_" + id(true, i) + "_00000001\">");
                put(6, std::string("<speakerLabel>RC_") + damfName(s.bed[i]) + "</speakerLabel>");
                put(6, "<cartesian>1</cartesian>"); coordinate("X", p.x); coordinate("Y", p.y); coordinate("Z", p.z);
                put(5, "</audioBlockFormat>");
            } else writeBlocks(s.objects[i], id(false, i), s.lengthSamples);
            put(4, "</audioChannelFormat>");
        });
        each([&](bool bed, size_t i, const std::string& name) {
            put(4, "<audioStreamFormat audioStreamFormatID=\"AS_" + id(bed, i) + "\" audioStreamFormatName=\"PCM_" + name + "\" formatDefinition=\"PCM\" formatLabel=\"0001\">");
            put(5, "<audioChannelFormatIDRef>AC_" + id(bed, i) + "</audioChannelFormatIDRef>");
            put(5, "<audioPackFormatIDRef>" + pack(bed, i) + "</audioPackFormatIDRef>");
            put(5, "<audioTrackFormatIDRef>AT_" + id(bed, i) + "_01</audioTrackFormatIDRef>"); put(4, "</audioStreamFormat>");
        });
        each([&](bool bed, size_t i, const std::string& name) {
            put(4, "<audioTrackFormat audioTrackFormatID=\"AT_" + id(bed, i) + "_01\" audioTrackFormatName=\"PCM_" + name + "\" formatDefinition=\"PCM\" formatLabel=\"0001\">");
            put(5, "<audioStreamFormatIDRef>AS_" + id(bed, i) + "</audioStreamFormatIDRef>"); put(4, "</audioTrackFormat>");
        });
        each([&](bool bed, size_t i, const std::string&) {
            put(4, "<audioTrackUID UID=\"" + uid(bed ? i : nb + i) + "\" bitDepth=\"24\" sampleRate=\"" + std::to_string(rate_) + "\">");
            put(5, "<audioTrackFormatIDRef>AT_" + id(bed, i) + "_01</audioTrackFormatIDRef>");
            put(5, "<audioPackFormatIDRef>" + pack(bed, i) + "</audioPackFormatIDRef>"); put(4, "</audioTrackUID>");
        });
        put(3, "</audioFormatExtended>"); put(2, "</format>"); put(1, "</coreMetadata>"); put(0, "</ebuCoreMain>");
        flushXml();
    }
    void coordinate(const char* axis, double v) {
        put(6, std::string("<position coordinate=\"") + axis + "\">" + fixed(v, 10) + "</position>");
    }
    void writeBlocks(const ObjectTrack& o, const std::string& id, int64_t length) {
        const auto keys = storedKeys(o, length, rate_);
        const int64_t smooth = rate_ * int64_t(250) / 48000;
        for (size_t i = 0; i < keys.size(); ++i) {
            const auto& k = keys[i]; const auto& st = k.state;
            const int64_t until = i + 1 < keys.size() ? keys[i + 1].sample : length;
            const auto t0 = ticks(k.sample, rate_), t1 = ticks(until, rate_);
            // Dolby writes 250 samples (at 48 kHz) for a jump, to avoid a click. A ramp may not outlast its block.
            const auto ramp = i == 0 || !st.active ? 0 : std::min(std::max<int64_t>(k.ramp, smooth), until - k.sample);
            put(5, "<audioBlockFormat audioBlockFormatID=\"AB_" + id + "_" + hex(i + 1, 8) + "\" rtime=\"" + timeText(t0) + "\" duration=\"" + timeText(t1 - t0) + "\">");
            put(6, "<cartesian>1</cartesian>");
            const auto p = st.active ? st.pos : Vec3{0, 0, 0};
            const double gain = !st.active || st.gainDb <= -100 ? 0 : std::pow(10.0, st.gainDb / 20);
            coordinate("X", p.x); coordinate("Y", p.y); if (p.z != 0) coordinate("Z", p.z);
            if (gain != 1) put(6, "<gain>" + fixed(gain, 10) + "</gain>");
            if (st.size > 0 && st.active) {
                put(6, "<diffuse>1.000000</diffuse>");
                for (auto n : {"width", "height", "depth"}) put(6, std::string("<") + n + ">" + fixed(st.size, 10) + "</" + n + ">");
            }
            if (st.snap && st.active) put(6, "<channelLock>1</channelLock>");
            put(6, "<jumpPosition interpolationLength=\"" + fixed(double(ramp) / rate_, 6) + "\">1</jumpPosition>");
            if (!st.active) put(6, "<importance>0</importance>");
            put(5, "</audioBlockFormat>");
        }
    }
    uint64_t limit_; uint32_t rate_ = 0; int channels_ = 0; int64_t frames_ = 0; bool open_ = false;
    OutFile f_; std::string buf_, x_;
};

int bedChannel(std::string label) {
    if (const auto c = label.rfind(':'); c != label.npos) label.erase(0, c + 1);
    if (label.starts_with("RC_")) label.erase(0, 3);
    static const std::map<std::string, int> names = {
        {"L", 0}, {"R", 1}, {"C", 2}, {"LFE", 3}, {"Lss", 4}, {"Rss", 5}, {"Lrs", 6}, {"Rrs", 7}, {"Lts", 8}, {"Rts", 9},
        {"Ls", 4}, {"Rs", 5}, {"Ltm", 8}, {"Rtm", 9},
        {"M+030", 0}, {"M-030", 1}, {"M+000", 2}, {"LFE1", 3}, {"M+090", 4}, {"M-090", 5}, {"M+110", 4}, {"M-110", 5},
        {"M+135", 6}, {"M-135", 7}, {"U+090", 8}, {"U-090", 9}};
    const auto it = names.find(label);
    if (it == names.end()) fail("unsupported bed speaker '" + label + "'");
    return it->second;
}

struct AdmReader final : MasterReader {
    Scene s; PcmSource pcm; MasterAudio source;
    explicit AdmReader(const fs::path& path) {
        try { load(path); }
        catch (const std::exception& e) {
            const auto name = utf8(path); const std::string m = e.what();
            fail(m.find(name) == m.npos ? name + ": " + m : m);
        }
    }
    const Scene& scene() const override { return s; }
    const MasterAudio& audio() const override { return source; }
    int read(int64_t start, float* const* ch, int frames) override { return pcm.read(start, ch, frames); }
private:
    using Index = std::unordered_map<std::string, const XmlNode*>;
    void load(const fs::path& path) {
        std::ifstream f(path, std::ios::binary);
        if (!f) fail("cannot open " + utf8(path));
        const uint64_t size = fs::file_size(path);
        char h[40]; PcmLayout l; uint64_t dataBytes64 = 0; bool data = false, format = false; std::string axml, chna, dbmd;
        if (!f.read(h, 12) || std::memcmp(h + 8, "WAVE", 4)) fail("not a WAV file");
        for (uint64_t at = 12; f.seekg(std::streamoff(at)) && f.read(h, 8);) {
            uint64_t n = getLe(h + 4, 4); at += 8;
            const std::string id(h, 4);
            auto body = [&] {
                if (n > size - at) fail("the " + id + " chunk is truncated");
                std::string b(size_t(n), '\0'); if (!f.read(b.data(), std::streamsize(n))) fail("cannot read the " + id + " chunk"); return b;
            };
            if (id == "ds64") { const auto b = body(); if (b.size() < 24) fail("bad ds64 chunk"); dataBytes64 = getLe(b.data() + 8, 8); }
            else if (id == "fmt ") {
                const auto b = body(); if (b.size() < 16) fail("bad fmt chunk");
                auto tag = getLe(b.data(), 2); if (tag == 0xfffe && b.size() >= 26) tag = getLe(b.data() + 24, 2);
                if (tag != 1 && tag != 3) fail("not linear PCM");
                l.isFloat = tag == 3; l.channels = int(getLe(b.data() + 2, 2)); l.bits = int(getLe(b.data() + 14, 2));
                s.sampleRate = uint32_t(getLe(b.data() + 4, 4));
                if (l.channels < 1 || l.channels > kMaxChannels || getLe(b.data() + 12, 2) != uint64_t(l.frameBytes())) fail("unsupported sample layout");
                format = true;
            } else if (id == "data") {
                if (!format) fail("no fmt chunk before the audio");
                if (n == 0xffffffff && dataBytes64) n = dataBytes64;
                l.offset = at; l.frames = int64_t(std::min(n, size - at) / uint64_t(l.frameBytes())); data = true;
            } else if (id == "axml") axml = body();
            else if (id == "chna") chna = body();
            else if (id == "dbmd") dbmd = body();
            if (n > size - at) break;
            at += n + (n & 1);
        }
        if (!data) fail("no audio");
        if (axml.empty()) fail("no ADM metadata (axml chunk)");
        s.lengthSamples = l.frames; s.name = utf8(path.stem());

        const auto xml = parseXml(axml);
        const XmlNode* afx = find(xml, "audioFormatExtended");
        if (!afx) fail("no audioFormatExtended in the ADM metadata");
        Index byId; std::unordered_map<std::string, const XmlNode*> objectOfUid;
        for (auto& n : afx->children) {
            byId[n.attr(std::string(n.name) + (n.name == "audioTrackUID" ? "" : "ID"))] = &n;
            if (n.name == "audioTrackUID") byId[n.attr("UID")] = &n;
            if (n.name == "audioObject")
                for (auto& c : n.children) if (c.name == "audioTrackUIDRef") objectOfUid.emplace(c.text(), &n);
        }
        struct Track { int channel; std::string uid, format; };
        std::vector<Track> tracks;
        auto field = [](const char* p, size_t n) { std::string t(p, n); return t.substr(0, t.find('\0')); };
        for (size_t p = 4; p + 40 <= chna.size(); p += 40) {
            const auto index = int(getLe(chna.data() + p, 2));
            if (index) tracks.push_back({index - 1, field(chna.data() + p + 2, 12), field(chna.data() + p + 14, 14)});
        }
        if (chna.empty()) // then the order of the UIDs is all there is
            for (auto& n : afx->children) if (n.name == "audioTrackUID") {
                const auto* t = n.child("audioTrackFormatIDRef"); if (!t) t = n.child("audioChannelFormatIDRef");
                tracks.push_back({int(tracks.size()), n.attr("UID"), t ? t->text() : ""});
            }
        std::sort(tracks.begin(), tracks.end(), [](auto& a, auto& b) { return a.channel < b.channel; });
        std::vector<int> bedMap, objectMap;
        for (auto& t : tracks) {
            if (t.channel >= l.channels) fail("the ADM metadata refers to a missing audio channel");
            if (t.channel == (bedMap.empty() ? -1 : bedMap.back()) || t.channel == (objectMap.empty() ? -1 : objectMap.back()))
                fail("several ADM tracks share one audio channel, which is not supported");
            const auto& cf = channelFormat(byId, t.format);
            const auto ob = objectOfUid.find(t.uid);
            const XmlNode* object = ob == objectOfUid.end() ? nullptr : ob->second;
            const auto kind = cf.attr("typeLabel").empty() ? cf.attr("typeDefinition") : cf.attr("typeLabel");
            if (kind == "0001" || kind == "DirectSpeakers") {
                const auto* b = cf.child("audioBlockFormat"); const auto* label = b ? b->child("speakerLabel") : nullptr;
                if (!label) fail("a bed channel has no speakerLabel");
                (addBedChannel(s, BedChannel(bedChannel(label->text()))) < 0 ? bedMap : objectMap).push_back(t.channel);
            } else if (kind == "0003" || kind == "Objects") {
                s.objects.push_back(readObject(cf, object));
                objectMap.push_back(t.channel);
                setBinaural(s.objects.back(), dbmd, t.channel);
            } else fail("unsupported ADM type " + kind);
        }
        if (tracks.empty()) fail("the ADM metadata describes no tracks");
        bedMap.insert(bedMap.end(), objectMap.begin(), objectMap.end());
        validate(s);
        source = {path, l.channels, bedMap};
        pcm.open(path, l, std::move(bedMap));
    }
    static const XmlNode* find(const XmlNode& n, std::string_view name) {
        if (n.name == name) return &n;
        for (auto& c : n.children) if (const auto* r = find(c, name)) return r;
        return nullptr;
    }
    /// From a track, stream or channel format ID.
    static const XmlNode& channelFormat(const Index& byId, std::string id) {
        const auto original = id;
        for (int hop = 0; hop < 4; ++hop) {
            auto it = byId.find(id);
            if (it == byId.end() && id.starts_with("AC_")) it = byId.find(id = id.substr(0, 11)); // AC_xxxxyyyy_00
            if (it == byId.end()) {
                if (!id.starts_with("AT_")) break;
                id = "AC_" + id.substr(3, 8); continue; // files may leave the plain PCM track formats out
            }
            const auto& n = *it->second;
            if (n.name == "audioChannelFormat") return n;
            const auto* ref = n.child(n.name == "audioTrackFormat" ? "audioStreamFormatIDRef" : "audioChannelFormatIDRef");
            if (!ref) { if (!id.starts_with("AT_")) break; id = "AC_" + id.substr(3, 8); continue; }
            id = ref->text();
        }
        fail("cannot resolve the ADM track format '" + original + "'");
    }
    ObjectTrack readObject(const XmlNode& cf, const XmlNode* object) const {
        ObjectTrack t; int64_t offset = 0;
        if (object) { t.name = object->attr("audioObjectName"); offset = parseTime(object->attr("start"), s.sampleRate); }
        ObjectState prev;
        for (auto& b : cf.children) {
            if (b.name != "audioBlockFormat") continue;
            const auto* cart = b.child("cartesian");
            if (!cart || cart->text() != "1") fail("object '" + t.name + "' uses polar coordinates; only cartesian ADM is supported");
            Keyframe k; k.sample = offset + parseTime(b.attr("rtime"), s.sampleRate);
            ObjectState st; st.pos = {0, 0, 0}; bool jump = false; int64_t interpolation = 0; bool unimportant = false;
            for (auto& c : b.children) {
                if (c.name == "position") {
                    const auto axis = c.attr("coordinate"); const double v = number(c.rawText);
                    if (axis == "X") st.pos.x = v; else if (axis == "Y") st.pos.y = v; else if (axis == "Z") st.pos.z = v;
                } else if (c.name == "gain") {
                    const double v = number(c.rawText);
                    st.gainDb = std::max(-100.0, c.attr("gainUnit") == "dB" ? v : v > 0 ? 20 * std::log10(v) : -100.0);
                } else if (c.name == "width" || c.name == "height" || c.name == "depth") st.size = std::clamp(std::max(st.size, number(c.rawText)), 0.0, 1.0);
                else if (c.name == "channelLock") st.snap = c.text() == "1";
                else if (c.name == "importance") unimportant = number(c.rawText) == 0;
                else if (c.name == "jumpPosition") {
                    jump = c.text() == "1"; const auto il = c.attr("interpolationLength");
                    if (!il.empty()) interpolation = std::llround(number(il) * s.sampleRate);
                }
            }
            st.pos = clampToRoom(st.pos);
            if (unimportant && st.gainDb <= -100) { st = prev; st.active = false; } // how Dolby writes an inactive object
            // Without jumpPosition the object moves during the whole block (BS.2076).
            const auto dur = b.attr("duration");
            const auto ramp = jump ? interpolation : dur.empty() ? 0 : parseTime(dur, s.sampleRate);
            k.ramp = t.keys.empty() ? 0 : int32_t(std::clamp<int64_t>(ramp, 0, 1 << 30));
            k.state = prev = st;
            if (k.sample >= s.lengthSamples) break;
            if (!t.keys.empty() && k.sample < t.keys.back().sample) fail("object '" + t.name + "': blocks are not in time order");
            if (!t.keys.empty() && k.sample == t.keys.back().sample) t.keys.back() = k; else t.keys.push_back(k);
        }
        return t;
    }
    static void setBinaural(ObjectTrack& t, const std::string& dbmd, int channel) {
        for (size_t p = 4; p + 3 < dbmd.size() && dbmd[p];) {
            const auto n = size_t(getLe(dbmd.data() + p + 1, 2)); const auto body = std::string_view(dbmd).substr(p + 3).substr(0, n);
            if (dbmd[p] == 10 && body.size() > 7) {
                const auto count = size_t(getLe(body.data() + 4, 2)), at = 7 + 9 * 15 + count + size_t(channel);
                if (size_t(channel) < count && at < body.size())
                    for (int m = 0; m < 5; ++m) if (kModeCodes[m] == (body[at] & 7)) for (auto& k : t.keys) k.state.binaural = BinauralMode(m);
            }
            p += n + 4;
        }
    }
};
}

std::string wavHeader(uint64_t fileBytes, uint64_t dataBytes, int64_t frames, uint32_t rate, int channels, uint64_t limit) {
    const uint64_t riff = fileBytes < 8 ? 0 : fileBytes - 8;
    const bool big = riff > limit || dataBytes > limit;
    std::string h = big ? "RF64" : "RIFF"; putLe(h, big ? kRiffLimit : riff, 4); h += "WAVE";
    h += big ? "ds64" : "JUNK"; putLe(h, 64, 4);
    if (big) { putLe(h, riff, 8); putLe(h, dataBytes, 8); putLe(h, frames, 8); h.append(40, '\0'); }
    else h.append(64, '\0');
    h += "fmt "; putLe(h, 16, 4); putLe(h, 1, 2); putLe(h, channels, 2); putLe(h, rate, 4);
    putLe(h, uint64_t(rate) * uint64_t(channels) * 3, 4); putLe(h, channels * 3, 2); putLe(h, 24, 2);
    h += "data"; putLe(h, big ? kRiffLimit : dataBytes, 4);
    if (h.size() != kDataOffset) fail("internal error: WAV header size");
    return h;
}
std::unique_ptr<MasterWriter> makeAdmWriter(uint64_t limit) { return std::make_unique<AdmWriter>(limit); }
std::unique_ptr<MasterReader> openAdm(const fs::path& p) { return std::make_unique<AdmReader>(p); }
}
namespace cuboid {
std::unique_ptr<MasterWriter> makeAdmWriter() { return fmt::makeAdmWriter(fmt::kRiffLimit); }
std::unique_ptr<MasterReader> openMaster(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary); char h[4] = {};
    if (!f) fmt::fail("cannot open " + fmt::utf8(p));
    f.read(h, 4); const std::string_view tag(h, 4); f.close();
    if (tag == "RIFF" || tag == "RF64" || tag == "BW64") return fmt::openAdm(p);
    if (tag == "caff") fmt::fail(fmt::utf8(p) + ": open the .atmos file, not its audio");
    return fmt::openDamf(p);
}
}
