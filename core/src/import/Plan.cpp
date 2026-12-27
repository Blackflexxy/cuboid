#include "Trace.h"
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
namespace cuboid {
using namespace import;
namespace fs = std::filesystem;
namespace {
constexpr struct { const char* id; double lo, hi; } kParams[kSendParams] = {
    {"x", -1, 1}, {"y", -1, 1}, {"z", 0, 1}, {"size", 0, 1}, {"gain", -60, 12}, {"width", 0, 1},
    {"snap", 0, 1}, {"binaural", 0, 4}, {"assign", 0, 10}, {"output", 0, 1}};
constexpr double kMaxSenderGain = 12;

struct Zone { const char* name; Vec3 at; };
constexpr Zone kZones[] = {{"C", {0, 1, 0}}, {"L", {-1, 1, 0}}, {"R", {1, 1, 0}}, {"Ls", {-1, 0, 0}},
                           {"Rs", {1, 0, 0}}, {"Lb", {-1, -1, 0}}, {"Rb", {1, -1, 0}}, {"Top", {0, 0, 1}}};
size_t zoneOf(const Vec3& p) {
    size_t best = 0; double nearest = 1e9;
    for (size_t i = 0; i < std::size(kZones); ++i)
        if (const double d = std::hypot(p.x - kZones[i].at.x, p.y - kZones[i].at.y, p.z - kZones[i].at.z); d < nearest) { nearest = d; best = i; }
    return best;
}
std::string two(size_t n) { return (n < 10 ? "0" : "") + std::to_string(n); }
std::string utf8(const fs::path& p) { const auto s = p.u8string(); return {s.begin(), s.end()}; }
}
const char* paramId(SendParam p) noexcept { return kParams[int(p)].id; }
double toHost(SendParam p, double v) noexcept { const auto& r = kParams[int(p)]; return std::clamp((v - r.lo) / (r.hi - r.lo), 0.0, 1.0); }
double fromHost(SendParam p, double v) noexcept { const auto& r = kParams[int(p)]; return r.lo + (r.hi - r.lo) * std::clamp(v, 0.0, 1.0); }
size_t ImportPlan::items() const { size_t n = 0; for (auto& t : tracks) n += t.items.size(); return n; }
size_t ImportPlan::points() const {
    size_t n = 0;
    for (auto& t : tracks) { for (auto& c : t.curves) n += c.points.size(); for (auto& i : t.items) n += i.gainCurve.size(); }
    return n;
}

ImportPlan planImport(const MasterReader& master, const ImportOptions& opt) {
    const auto& scene = master.scene(); const auto& audio = master.audio();
    ImportPlan plan;
    plan.name = scene.name; plan.session = opt.session.empty() ? scene.name : opt.session;
    plan.sampleRate = scene.sampleRate; plan.length = scene.lengthSamples; plan.fps = scene.fps;
    plan.files.push_back({audio.file, audio.fileChannels});
    for (int c : audio.channels) if (c >= kReaperMonoChannels) plan.split.push_back(c);
    std::sort(plan.split.begin(), plan.split.end());
    if (!plan.split.empty()) {
        auto name = audio.file.filename(); name += ".ch129plus.caf";
        plan.files.push_back({(opt.splitDir.empty() ? audio.file.parent_path() : opt.splitDir) / name, int(plan.split.size())});
        plan.warnings.push_back("REAPER can play single channels only up to number 128 of a file. The " + std::to_string(plan.split.size())
            + " higher channels were copied to " + utf8(plan.files[1].path));
    }
    auto item = [&](const std::string& name, int sceneChannel, int64_t start, int64_t end) {
        ImportItem i; i.name = name; i.start = i.offset = start; i.length = end - start;
        i.channel = audio.channels[size_t(sceneChannel)];
        if (i.channel >= kReaperMonoChannels) {
            i.file = 1; i.channel = int(std::lower_bound(plan.split.begin(), plan.split.end(), i.channel) - plan.split.begin());
        }
        return i;
    };
    const int beds = int(scene.bed.size());
    for (int c = 0; c < beds; ++c) {
        ImportTrack t; t.name = std::string("Bed ") + damfName(scene.bed[size_t(c)]); t.bed = int(scene.bed[size_t(c)]);
        t.items.push_back(item(t.name, c, 0, scene.lengthSamples));
        plan.tracks.push_back(std::move(t));
    }
    std::vector<std::vector<Segment>> segs; std::vector<std::string> names;
    for (size_t o = 0; o < scene.objects.size(); ++o) {
        segs.push_back(segments(scene.objects[o], scene.lengthSamples));
        names.push_back(scene.objects[o].name.empty() ? "Object " + std::to_string(o + 1) : scene.objects[o].name);
    }
    std::set<int> loud, silent;
    for (size_t o = 0; o < segs.size(); ++o) {
        for (auto& s : segs[o]) if (s.to.active && s.to.gainDb > kMaxSenderGain) loud.insert(int(o));
        if (std::none_of(segs[o].begin(), segs[o].end(), [](auto& s) { return isOn(s.to); })) silent.insert(int(o));
    }
    if (opt.layout == ImportLayout::PerObject) {
        for (size_t o = 0; o < segs.size(); ++o) {
            ImportTrack t; t.name = names[o];
            Lanes l; l.withGain = !loud.count(int(o)); // more than the Sender's +12 dB goes to the items instead
            l.add(segs[o], 0, scene.lengthSamples); l.finish(t);
            for (auto& i : intervalsOf(int(o), segs[o])) {
                auto it = item(names[o], beds + int(o), i.start, i.end); it.object = int(o);
                if (!l.withGain) itemGain(it, segs[o], i.start, i.end);
                t.items.push_back(std::move(it));
            }
            plan.tracks.push_back(std::move(t));
        }
        if (!silent.empty()) plan.warnings.push_back(std::to_string(silent.size()) + " objects never sound. Their tracks are empty.");
    } else {
        const auto v = planVoices(segs, scene.sampleRate);
        plan.handovers = v.handovers;
        for (size_t k = 0; k < v.voices.size(); ++k) {
            ImportTrack parent; parent.folder = ImportTrack::Folder::Parent;
            Lanes l; l.withGain = false;
            ImportTrack child[2]; double weight[std::size(kZones)] = {}; bool both = false;
            for (int c : v.voices[k]) {
                const auto& chain = v.chains[size_t(c)];
                for (size_t n = 0; n < chain.size(); ++n) {
                    const auto& i = v.intervals[size_t(chain[n])]; const auto o = size_t(i.object);
                    // From its start to where the next object takes over, this object drives the voice.
                    const int64_t until = n + 1 < chain.size() ? v.intervals[size_t(chain[n + 1])].start : i.end;
                    l.add(segs[o], i.start, until);
                    for (auto& s : segs[o]) if (const auto d = std::min(s.end, until) - std::max(s.start, i.start); d > 0) weight[zoneOf(s.to.pos)] += double(d);
                    auto it = item(names[o], beds + i.object, i.start, i.end); it.object = i.object;
                    itemGain(it, segs[o], i.start, i.end);
                    child[n & 1].items.push_back(std::move(it)); // the two sides of a handover overlap
                    both = both || n > 0;
                }
            }
            l.finish(parent);
            parent.state.gainDb = 0;
            size_t zone = 0; double total = 0;
            for (size_t z = 0; z < std::size(kZones); ++z) { total += weight[z]; if (weight[z] > weight[zone]) zone = z; }
            parent.name = "Voice " + two(k + 1) + " " + kZones[zone].name + " " + std::to_string(total > 0 ? std::lround(100 * weight[zone] / total) : 0) + "%";
            plan.tracks.push_back(std::move(parent));
            for (int c = 0; c < (both ? 2 : 1); ++c) {
                child[c].sender = false; child[c].name = "Voice " + two(k + 1) + "." + std::to_string(c + 1);
                child[c].folder = c + 1 == (both ? 2 : 1) ? ImportTrack::Folder::LastChild : ImportTrack::Folder::Child;
                plan.tracks.push_back(std::move(child[c]));
            }
        }
        if (int(v.voices.size()) > kMaxObjects) plan.warnings.push_back("There are more voices than the 118 objects a master can hold. Import per object instead.");
        if (!silent.empty()) plan.warnings.push_back(std::to_string(silent.size()) + " objects never sound and were left out.");
    }
    if (!loud.empty() && opt.layout == ImportLayout::PerObject)
        plan.warnings.push_back(std::to_string(loud.size()) + " objects are louder than Cuboid Sender's +12 dB. Their gain is on the items.");
    return plan;
}

bool writeSplit(const ImportPlan& plan, MasterReader& master, const std::function<bool(double)>& progress) {
    if (plan.split.empty()) return true;
    const auto& scene = master.scene(); const auto& audio = master.audio();
    const auto& path = plan.files[1].path; auto part = path; part += ".part";
    const int out = int(plan.split.size());
    std::vector<int> from; // scene channel for each channel of the new file
    for (int c : plan.split) from.push_back(int(std::find(audio.channels.begin(), audio.channels.end(), c) - audio.channels.begin()));
    std::ofstream f(part, std::ios::binary | std::ios::trunc);
    if (!f) throw std::runtime_error("cannot create " + utf8(part));
    auto be = [](std::string& s, uint64_t v, int n) { while (n--) s += char(v >> (8 * n)); };
    std::string h = "caff"; be(h, 1, 2); be(h, 0, 2); h += "desc"; be(h, 32, 8);
    const double rate = scene.sampleRate; uint64_t bits; std::memcpy(&bits, &rate, 8); be(h, bits, 8);
    h += "lpcm"; for (int v : {2, out * 3, 1, out, 24}) be(h, uint64_t(v), 4);
    h += "data"; be(h, uint64_t(scene.lengthSamples) * uint64_t(out) * 3 + 4, 8); be(h, 0, 4);
    f.write(h.data(), std::streamsize(h.size()));
    constexpr int block = 8192;
    std::vector<std::vector<float>> buf(size_t(scene.channelCount()), std::vector<float>(block)); std::vector<float*> p;
    for (auto& b : buf) p.push_back(b.data());
    std::string bytes; bool go = true;
    for (int64_t pos = 0; go && f;) {
        const int n = master.read(pos, p.data(), block);
        if (n <= 0) break;
        bytes.resize(size_t(n) * size_t(out) * 3); size_t w = 0;
        for (int i = 0; i < n; ++i) for (int c : from) {
            const auto v = int32_t(std::lrint(std::clamp(double(p[size_t(c)][i]) * 8388608.0, -8388608.0, 8388607.0)));
            bytes[w++] = char(v); bytes[w++] = char(v >> 8); bytes[w++] = char(v >> 16);
        }
        f.write(bytes.data(), std::streamsize(bytes.size())); pos += n;
        go = !progress || progress(double(pos) / double(scene.lengthSamples));
    }
    f.close();
    std::error_code e;
    if (!go || !f) { fs::remove(part, e); if (!go) return false; throw std::runtime_error("cannot write " + utf8(part) + " (disk full?)"); }
    fs::rename(part, path);
    return true;
}

MasterDiff compareMasters(MasterReader& a, MasterReader& b, int64_t shift, int64_t slack) {
    const auto &s = a.scene(), &t = b.scene(); MasterDiff d;
    auto index = [](const Scene& q) { std::map<std::string, size_t> m; for (size_t i = 0; i < q.objects.size(); ++i) m.emplace(q.objects[i].name, i); return m; };
    const auto ia = index(s), ib = index(t); const bool byName = ia.size() == s.objects.size() && ib.size() == t.objects.size();
    std::vector<std::pair<int, int>> ch; std::vector<std::pair<size_t, size_t>> obj;
    for (size_t i = 0; i < s.objects.size(); ++i) {
        size_t j = i; if (byName) { const auto it = ib.find(s.objects[i].name); j = it == ib.end() ? t.objects.size() : it->second; }
        if (j >= t.objects.size()) { ++d.unmatched; continue; }
        obj.push_back({i, j}); ch.push_back({int(s.bed.size() + i), int(t.bed.size() + j)}); ++d.objects;
    }
    for (size_t i = 0; i < s.bed.size(); ++i)
        if (const auto it = std::find(t.bed.begin(), t.bed.end(), s.bed[i]); it != t.bed.end()) ch.push_back({int(i), int(it - t.bed.begin())}); else ++d.unmatched;
    std::vector<std::vector<Segment>> sa, sb;
    for (auto& [i, j] : obj) { sa.push_back(segments(s.objects[i], s.lengthSamples)); sb.push_back(segments(t.objects[j], t.lengthSamples)); }
    std::vector<size_t> ca(obj.size(), 0), cb(obj.size(), 0);
    auto stateOf = [](const std::vector<Segment>& v, size_t& c, int64_t at_) { while (c + 1 < v.size() && v[c + 1].start <= at_) ++c; while (c > 0 && v[c].start > at_) --c; return import::at(v[c], at_); };
    constexpr int block = 4096, step = 32;
    auto buffers = [](int n) { return std::vector<std::vector<float>>(size_t(n), std::vector<float>(block)); };
    auto ba = buffers(s.channelCount()), bb = buffers(t.channelCount()); std::vector<float*> pa, pb;
    for (auto& x : ba) pa.push_back(x.data());
    for (auto& x : bb) pb.push_back(x.data());
    auto gain = [](const ObjectState& q) { return isOn(q) ? std::pow(10.0, q.gainDb / 20) : 0.0; };
    const int64_t length = std::min(s.lengthSamples, t.lengthSamples - shift);
    for (int64_t pos = std::max<int64_t>(0, -shift); pos < length; pos += block) {
        const int n = int(std::min<int64_t>(block, length - pos));
        a.read(pos, pa.data(), n); b.read(pos + shift, pb.data(), n);
        for (int i = 0; i < n; i += step) for (size_t o = 0; o < ch.size(); ++o) {
            double ga = 1, gb = 1; const int64_t at_ = pos + i;
            if (o < obj.size()) {
                const auto x = stateOf(sa[o], ca[o], at_), y = stateOf(sb[o], cb[o], at_ + shift);
                ga = gain(x); gb = gain(y);
                if (ga > 0) {
                    double lo[4] = {x.pos.x, x.pos.y, x.pos.z, x.size}, hi[4] = {x.pos.x, x.pos.y, x.pos.z, x.size};
                    const double v[4] = {y.pos.x, y.pos.y, y.pos.z, y.size};
                    auto outside = [&](int k) { return std::max({0.0, lo[k] - v[k], v[k] - hi[k]}); };
                    if (slack > 0 && outside(0) + outside(1) + outside(2) + outside(3) > 1e-3) {
                        size_t c = ca[o];
                        for (int64_t k = std::max<int64_t>(0, at_ - slack); k <= at_ + slack && k < s.lengthSamples; k += 8) {
                            const auto q = stateOf(sa[o], c, k); const double w[4] = {q.pos.x, q.pos.y, q.pos.z, q.size};
                            for (int n_ = 0; n_ < 4; ++n_) { lo[n_] = std::min(lo[n_], w[n_]); hi[n_] = std::max(hi[n_], w[n_]); }
                        }
                    }
                    const double e = std::max({outside(0), outside(1), outside(2)}), z = outside(3);
                    if (e > d.position) { d.position = e; d.positionAt = at_; d.positionObject = int(obj[o].first); }
                    d.size = std::max(d.size, z);
                }
            }
            const int stop = std::min(n, i + step); double ga2 = ga, gb2 = gb; // gain at the end of the step
            const bool object = o < obj.size();
            if (object) { size_t c = ca[o], e = cb[o]; ga2 = gain(stateOf(sa[o], c, pos + stop - 1)); gb2 = gain(stateOf(sb[o], e, pos + stop - 1 + shift)); }
            for (int k = i; k < stop; ++k) {
                if (object && (ga != ga2 || gb != gb2)) { size_t c = ca[o], e = cb[o]; ga = gain(stateOf(sa[o], c, pos + k)); gb = gain(stateOf(sb[o], e, pos + k + shift)); }
                if (const double e = std::abs(pa[size_t(ch[o].first)][k] * ga - pb[size_t(ch[o].second)][k] * gb); e > d.audio) { d.audio = e; d.audioAt = pos + k; d.audioChannel = ch[o].first; }
            }
        }
    }
    return d;
}
}
