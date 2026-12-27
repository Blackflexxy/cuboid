#include "../../core/src/import/Trace.h"
#include "cuboid/Import.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <fstream>
#include <random>
#include <sstream>
using namespace cuboid;
using namespace cuboid::import;
namespace fs = std::filesystem;
namespace {
constexpr int kRate = 48000;
ObjectState st(double x, double y, double z, double db = 0, bool on = true) { ObjectState s; s.pos = {x, y, z}; s.gainDb = db; s.active = on; return s; }
/// A master that exists only in memory. Channel c of the file holds the constant (c + 1) / 1000.
struct Memory final : MasterReader {
    Scene s; MasterAudio a;
    explicit Memory(std::vector<ObjectTrack> objects, int64_t length, std::vector<BedChannel> bed = {}, std::vector<int> map = {}) {
        s.name = "mem"; s.lengthSamples = length; s.objects = std::move(objects); s.bed = std::move(bed); validate(s);
        a.file = fs::temp_directory_path() / "mem.atmos.audio"; a.fileChannels = s.channelCount();
        for (int i = 0; i < s.channelCount(); ++i) a.channels.push_back(map.empty() ? i : map[size_t(i)]);
    }
    const Scene& scene() const override { return s; }
    const MasterAudio& audio() const override { return a; }
    int read(int64_t at, float* const* c, int n) override {
        n = int(std::clamp<int64_t>(s.lengthSamples - at, 0, n));
        for (int k = 0; k < s.channelCount(); ++k) std::fill(c[k], c[k] + n, float(a.channels[size_t(k)] + 1) / 1000);
        return n;
    }
};
const ImportCurve* curve(const ImportTrack& t, SendParam p) { for (auto& c : t.curves) if (c.param == p) return &c; return nullptr; }
double at(const ImportTrack& t, SendParam p, double sample, double still) { const auto* c = curve(t, p); return c ? valueAt(c->points, sample) : still; }
Vec3 posAt(const ImportTrack& t, int64_t s) { const double q = double(s); return {at(t, SendParam::X, q, t.state.pos.x), at(t, SendParam::Y, q, t.state.pos.y), at(t, SendParam::Z, q, t.state.pos.z)}; }
double distance(const Vec3& a, const Vec3& b) { return std::max({std::abs(a.x - b.x), std::abs(a.y - b.y), std::abs(a.z - b.z)}); }
int64_t sec(double s) { return std::llround(s * kRate); }
}
TEST_CASE("the curves are the master's path, corners exact") {
    std::mt19937 g(7); std::uniform_real_distribution<double> u(-1.3, 1.3); std::uniform_int_distribution<int> step(1, 6000), ramp(0, 9000), kind(0, 3);
    for (int round = 0; round < 40; ++round) {
        ObjectTrack t; int64_t s = round % 3 ? 0 : 500;
        for (int i = 0; i < 60; ++i, s += step(g)) {
            auto o = st(0, 0, 0); o.pos = clampToRoom({u(g), u(g), u(g)}); o.size = std::clamp(u(g), 0.0, 1.0); // often exactly on a wall
            o.gainDb = std::clamp(u(g) * 40, -100.0, 12.0); o.snap = kind(g) == 0; o.binaural = BinauralMode(kind(g));
            t.keys.push_back({s, kind(g) ? ramp(g) : 0, o});
        }
        Memory m({t}, s + 1000); const auto p = planImport(m, {}); const auto& k = p.tracks.at(0);
        double pos = 0, size = 0, gain = 0; int wrong = 0, corners = 0;
        for (int64_t i = 0; i < s + 1000; ++i) {
            const auto want = stateAt(t, i); const double q = double(i); const auto got = posAt(k, i);
            // The sample before a jump is where a jump is drawn, so it is the old value there and the new one here.
            pos = std::max(pos, distance(got, want.pos)); size = std::max(size, std::abs(at(k, SendParam::Size, q, k.state.size) - want.size));
            if (want.gainDb > -59) gain = std::max(gain, std::abs(at(k, SendParam::Gain, q, k.state.gainDb) - want.gainDb));
            wrong += (at(k, SendParam::Snap, q, k.state.snap) > 0.5) != want.snap; wrong += std::lround(at(k, SendParam::Binaural, q, int(k.state.binaural))) != int(want.binaural);
        }
        for (auto& key : t.keys) if (key.ramp == 0) for (auto [v, w] : {std::pair{posAt(k, key.sample).x, key.state.pos.x}, {posAt(k, key.sample).y, key.state.pos.y}, {posAt(k, key.sample).z, key.state.pos.z}})
            if (std::abs(w) == 1) { ++corners; wrong += v != w; }
        CHECK(pos < 1e-4); CHECK(size < 1e-4); CHECK(gain < 2e-3); CHECK(wrong == 0); CHECK(corners > 0);
    }
}
TEST_CASE("many small steps on a line become two points") {
    ObjectTrack t; for (int i = 0; i < 200; ++i) t.keys.push_back({1000 + i * 480, 480, st(-1 + 2 * (i + 1) / 200.0, 1, 0)});
    t.keys.insert(t.keys.begin(), {0, 0, st(-1, 1, 0)});
    Memory m({t}, sec(4)); const auto p = planImport(m, {});
    REQUIRE(p.tracks[0].curves.size() == 1);
    CHECK(p.tracks[0].curves[0].points == std::vector<ImportPoint>{{0, -1}, {1000, -1}, {97000, 1}});
}
TEST_CASE("a jump is two points one sample apart") {
    Memory m({{"o", {{0, 0, st(-1, 0, 0)}, {5000, 0, st(1, 0, 0)}}}}, 9000);
    CHECK(curve(planImport(m, {}).tracks[0], SendParam::X)->points == std::vector<ImportPoint>{{0, -1}, {4999, -1}, {5000, 1}});
}
TEST_CASE("host values keep walls and the centre exact") {
    for (auto p : {SendParam::X, SendParam::Y}) { CHECK(toHost(p, -1) == 0); CHECK(toHost(p, 0) == 0.5); CHECK(toHost(p, 1) == 1); }
    for (auto p : {SendParam::Z, SendParam::Size}) { CHECK(toHost(p, 0) == 0); CHECK(toHost(p, 1) == 1); }
    CHECK(fromHost(SendParam::X, toHost(SendParam::X, 1)) == 1);
}
TEST_CASE("items cover what sounds, and gain is applied in one place") {
    Memory m({{"a", {{0, 0, st(0, 0, 0, 0, false)}, {1000, 0, st(0, 0, 0, -6)}, {3000, 200, st(0, 0, 0, -6, false)}, {6000, 0, st(0, 0, 0, -12)}}},
              {"loud", {{0, 0, st(0, 0, 0, 15)}}}, {"never", {{0, 0, st(0, 0, 0, 0, false)}}}}, 8000, {BedChannel::LFE});
    const auto p = planImport(m, {});
    REQUIRE(p.tracks.size() == 4); CHECK(p.tracks[0].bed == int(BedChannel::LFE)); CHECK(p.tracks[0].items[0].channel == 0);
    const auto& a = p.tracks[1]; REQUIRE(a.items.size() == 2);
    CHECK((a.items[0].start == 1000 && a.items[0].length == 2200 && a.items[0].offset == 1000 && a.items[0].channel == 1)); CHECK((a.items[1].start == 6000 && a.items[1].length == 2000));
    CHECK(a.items[0].gain == 1); CHECK(at(a, SendParam::Gain, 2000, 0) == -6); CHECK(at(a, SendParam::Gain, 7000, 0) == -12);
    const auto& loud = p.tracks[2]; CHECK(loud.state.gainDb == 0); CHECK(!curve(loud, SendParam::Gain)); CHECK(std::abs(loud.items[0].gain - std::pow(10, 15 / 20.0)) < 1e-9);
    CHECK(p.tracks[3].items.empty()); CHECK(p.warnings.size() == 2);
}
TEST_CASE("channels past 128 are split off, and only those") {
    std::vector<ObjectTrack> o; for (int i = 0; i < 70; ++i) o.push_back({"", {{0, 0, st(0, 0, 0)}}});
    std::vector<int> map; for (int i = 0; i < 70; ++i) map.push_back(133 - i); // object 0 is the file's last channel
    Memory m(o, 20000, {}, map); ImportOptions opt; opt.splitDir = fs::temp_directory_path();
    const auto p = planImport(m, opt);
    REQUIRE(p.files.size() == 2); CHECK(p.files[1].channels == 6); CHECK(p.warnings.size() == 1);
    CHECK((p.tracks[0].items[0].file == 1 && p.tracks[0].items[0].channel == 5)); CHECK((p.tracks[6].items[0].file == 0 && p.tracks[6].items[0].channel == 127)); CHECK(p.tracks[69].items[0].channel == 64);
    CHECK((reaperMonoMode(0) == 3 && reaperMonoMode(63) == 66 && reaperMonoMode(64) == 131 && reaperMonoMode(127) == 194));
    REQUIRE(writeSplit(p, m));
    CHECK(fs::file_size(p.files[1].path) == 68 + 20000 * 6 * 3);
    std::ifstream f(p.files[1].path, std::ios::binary); f.seekg(68 + 5 * 3); uint8_t b[3]; f.read(reinterpret_cast<char*>(b), 3); f.close();
    CHECK(std::abs((b[0] | b[1] << 8 | b[2] << 16) / 8388608.0 - 0.134) < 1e-6);
    CHECK_FALSE(writeSplit(p, m, [](double) { return false; })); fs::remove(p.files[1].path);
    Memory small({o.begin(), o.begin() + 64}, 20000); CHECK(planImport(small, opt).files.size() == 1);
}
TEST_CASE("project text: names, structure, session") {
    Memory m({{"Say \"hi\" <b> & 'x'", {{0, 0, st(-1, -1, 1)}, {5000, 0, st(1, 1, 0)}}}}, 9000);
    ImportOptions o; o.session = "A & B"; const auto t = reaperProject(planImport(m, o), {});
    CHECK_THAT(t, Catch::Matchers::ContainsSubstring("NAME `Say \"hi\" <b> & 'x'`")); CHECK_THAT(t, Catch::Matchers::ContainsSubstring("SAMPLERATE 48000 1 0"));
    CHECK_THAT(t, Catch::Matchers::ContainsSubstring("<VST \"VST3: Cuboid Sender (Cuboid)\" \"Cuboid Sender.vst3\" 0 \"\" 1760420891{ABCDEF019182FAEB4375626443736E64} \"\""));
    CHECK_THAT(t, Catch::Matchers::ContainsSubstring("PT 0.104145833333 0 0")); CHECK_THAT(t, Catch::Matchers::ContainsSubstring("PT 0.104166666667 1 0"));
    int depth = 0; std::istringstream in(t); for (std::string l; std::getline(in, l);) { l.erase(0, l.find_first_not_of(' ')); depth += l[0] == '<' ? 1 : l == ">" ? -1 : 0; }
    CHECK(depth == 0);
}
TEST_CASE("a missing audio file is named") {
    const auto dir = fs::temp_directory_path() / "cuboid-import-missing"; fs::create_directories(dir);
    std::ofstream(dir / "x.atmos") << "version: 0.5.1\npresentations:\n  - type: home\n    metadata: x.atmos.metadata\n    audio: x.atmos.audio\n    objects:\n      - ID: 10\n";
    std::ofstream(dir / "x.atmos.metadata") << "sampleRate: 48000\nevents:\n  - ID: 10\n    samplePos: 0\n    pos: [0, 1, 0]\n";
    CHECK_THROWS_WITH(importToReaper(dir / "x.atmos", dir / "x.rpp", {}), Catch::Matchers::ContainsSubstring("missing") && Catch::Matchers::ContainsSubstring("x.atmos.audio"));
    CHECK_FALSE(fs::exists(dir / "x.rpp")); fs::remove_all(dir);
}
// The cases of atmos-rpp's voices.rs.
namespace {
const ObjectState C = st(0, 1, 0), L = st(-1, 0, 0), C0 = st(0, 1, 0, 0, false), L0 = st(-1, 0, 0, 0, false);
constexpr double kHand = 3072.0 / kRate;
ObjectTrack obj(std::vector<std::pair<double, ObjectState>> v) { ObjectTrack t; for (auto& [s, o] : v) t.keys.push_back({sec(s), 0, o}); return t; }
VoicePlan voices(std::vector<ObjectTrack> t, double length) { std::vector<std::vector<Segment>> s; for (auto& o : t) s.push_back(segments(o, sec(length))); return planVoices(s, kRate); }
}
TEST_CASE("voices: a handover keeps one voice") {
    const auto v = voices({obj({{0, C}, {1 + kHand, C0}}), obj({{0, C0}, {1, C}})}, 2);
    CHECK(v.handovers == 1); CHECK(v.voices.size() == 1); CHECK(v.chains.size() == 1);
}
TEST_CASE("voices: the same state without switching off is no handover") {
    const auto v = voices({obj({{0, C}}), obj({{0, C0}, {1, C}})}, 2); CHECK(v.handovers == 0); CHECK(v.voices.size() == 2);
}
TEST_CASE("voices: the partner that switches off is the one linked") {
    ObjectTrack a = obj({{0, C}}), b = obj({{0, C}}), c = obj({{0, C0}});
    for (int k = 1; k < 8; ++k) { (k % 2 ? c : b).keys.push_back({sec(k), 0, C}); (k % 2 ? b : c).keys.push_back({sec(k + kHand), 0, C0}); }
    const auto v = voices({a, b, c}, 9); CHECK(v.handovers == 7); CHECK(v.voices.size() == 2); CHECK(v.chains.size() == 2);
    for (auto& i : v.intervals) { if (i.object == 0) { CHECK(i.pred < 0); CHECK(i.succ < 0); } if (i.pred >= 0) { CHECK(v.intervals[size_t(i.pred)].object != 0); CHECK(v.intervals[size_t(i.pred)].object != i.object); } }
}
TEST_CASE("voices: switching off after the window is no handover") {
    const auto v = voices({obj({{0, C}, {1.16, C0}}), obj({{0, C0}, {1, C}})}, 2); CHECK(v.handovers == 0); CHECK(v.voices.size() == 2);
}
TEST_CASE("voices: a later sound at the centre reuses the centre voice") {
    const auto v = voices({obj({{0, L}, {0.5, L0}}), obj({{0, C}, {1, C0}}), obj({{0, C0}, {2, C}, {3, C0}})}, 4);
    REQUIRE(v.voices.size() == 2); CHECK(v.voices[1].size() == 2);
}
