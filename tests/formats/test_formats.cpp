#include "../../core/src/formats/Internal.h"
#include "../../core/src/formats/Xml.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <clocale>
#include <cmath>
#include <random>
using namespace cuboid;
namespace fs = std::filesystem;
using Catch::Approx;
namespace {
struct TempDir {
    fs::path p;
    TempDir() { p = fs::temp_directory_path() / ("cuboid-" + std::to_string(std::random_device{}())); fs::create_directories(p); }
    ~TempDir() { std::error_code e; fs::remove_all(p, e); }
    size_t count() const { return size_t(std::distance(fs::directory_iterator(p), fs::directory_iterator())); }
};
ObjectState at(double x, double y, double z) { ObjectState s; s.pos = {x, y, z}; return s; }

Scene testScene(uint32_t sr = 48000) {
    Scene s; s.sampleRate = sr;
    s.bed = {BedChannel::L, BedChannel::R, BedChannel::LFE, BedChannel::Lts};
    ObjectTrack corners{"Corners <&\"> Ї", {}};
    for (int k = 0; k < 8; ++k) corners.keys.push_back({k * 4801, 0, at(k & 1 ? 1 : -1, k & 2 ? -1 : 1, k & 4 ? 1 : 0)});
    s.objects.push_back(corners);
    ObjectTrack m{"Move", {{0, 0, at(-1, -1, 0)}, {5000, 20000, at(1, 1, 1)}, {30001, 9000, at(-1, 0.123456789, 0.5)}}};
    m.keys[1].state.gainDb = -12; m.keys[2].state.size = 0.7; m.keys[0].state.binaural = m.keys[1].state.binaural = m.keys[2].state.binaural = BinauralMode::Far;
    s.objects.push_back(m);
    ObjectTrack f{"Flags", {{0, 0, at(0, 0, 0)}, {100, 0, at(0.25, 0, 0)}, {101, 0, at(0.5, 0, 0)}, {20000, 0, at(0.5, 0, 0)}, {30000, 0, at(0.5, 0, 0)}, {40000, 0, at(0, 0, 1)}}};
    f.keys[2].state.snap = true; f.keys[3].state.active = false; f.keys[3].state.snap = true; f.keys[4].state.gainDb = -100; f.keys[5].state.gainDb = 3;
    s.objects.push_back(f);
    return s;
}
std::vector<std::vector<float>> noise(int channels, int frames) {
    std::mt19937 g(1); std::uniform_int_distribution<int> d(-8388608, 8388607);
    std::vector<std::vector<float>> a{size_t(channels), std::vector<float>(size_t(frames))};
    for (auto& c : a) for (auto& v : c) v = float(d(g)) / 8388608.0f;
    return a;
}
std::vector<std::vector<float>> save(MasterWriter& w, const fs::path& p, const Scene& s, int frames) {
    auto a = noise(s.channelCount(), frames);
    w.open(p, s.sampleRate, s.channelCount());
    for (int pos = 0; pos < frames; pos += 1000) {
        std::vector<float*> q; for (auto& c : a) q.push_back(c.data() + pos);
        w.write(q.data(), std::min(1000, frames - pos));
    }
    w.finish(s);
    return a;
}
void checkAudio(MasterReader& r, const std::vector<std::vector<float>>& a) {
    const auto n = a[0].size(); REQUIRE(r.scene().lengthSamples == int64_t(n)); REQUIRE(r.scene().channelCount() == int(a.size()));
    std::vector<std::vector<float>> b{a.size(), std::vector<float>(n)}; std::vector<float*> q; for (auto& c : b) q.push_back(c.data());
    REQUIRE(r.read(0, q.data(), int(n) + 5) == int(n));
    CHECK(a == b);
    CHECK(r.read(int64_t(n), q.data(), 5) == 0);
    REQUIRE(r.read(int64_t(n) - 3, q.data(), 5) == 3);
    CHECK(b[a.size() - 1][0] == a[a.size() - 1][n - 3]);
}
/// Compares trajectories, not keyframes. `skip` ignores that many samples after each original keyframe.
void checkMotion(const ObjectTrack& a, const ObjectTrack& b, int64_t length, int64_t skip, double tol) {
    for (int64_t s = 0; s < length; s += 7) {
        bool near = false;
        for (auto& k : a.keys) near |= k.sample > 0 && s >= k.sample - 1 && s < k.sample + skip;
        if (near) continue;
        const auto x = stateAt(a, s), y = stateAt(b, s);
        INFO(a.name << " at " << s);
        REQUIRE(x.active == y.active);
        if (!x.active) continue;
        REQUIRE(std::abs(x.pos.x - y.pos.x) < tol); REQUIRE(std::abs(x.pos.y - y.pos.y) < tol); REQUIRE(std::abs(x.pos.z - y.pos.z) < tol);
        REQUIRE(std::abs(x.size - y.size) < tol); REQUIRE(std::abs(x.gainDb - y.gainDb) < 0.02);
        REQUIRE(x.snap == y.snap); REQUIRE(x.binaural == y.binaural);
    }
}
std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
std::string chunk(const std::string& wav, const std::string& id) {
    for (size_t p = 12; p + 8 <= wav.size();) {
        const auto n = size_t(fmt::getLe(wav.data() + p + 4, 4));
        if (wav.compare(p, 4, id) == 0) return wav.substr(p + 8, n);
        p += 8 + n + (n & 1);
    }
    return {};
}
}

TEST_CASE("numbers do not depend on the locale") {
    std::setlocale(LC_ALL, "uk_UA.UTF-8");
    CHECK(fmt::fixed(-1, 10) == "-1.0000000000"); CHECK(fmt::fixed(-1e-12, 10) == "0.0000000000");
    CHECK(fmt::fixed(0.0052083, 6) == "0.005208"); CHECK(fmt::compact(0.5, 10) == "0.5"); CHECK(fmt::compact(-0.0, 10) == "0");
    CHECK(fmt::number(" -0.1234567891 ") == -0.1234567891); CHECK(fmt::number("1e-3") == Approx(0.001)); CHECK(fmt::number("-.inf") < -1e300);
    for (auto s : {"", "-", "1x", "a", "1e", "."}) CHECK_THROWS(fmt::number(s));
    std::setlocale(LC_ALL, "C");
}
TEST_CASE("long ramps are stored as small steps on the same line") {
    ObjectTrack t{"t", {{0, 0, at(-1, 0, 0)}, {1000, 48000, at(1, 0, 0)}, {30000, 96000, at(1, 1, 1)}}};
    const auto k = fmt::storedKeys(t, 60000, 48000);
    CHECK(k.size() > 90); CHECK(k.size() < 250);
    for (size_t i = 1; i < k.size(); ++i) { CHECK(k[i].sample > k[i - 1].sample); CHECK(k[i].sample + k[i].ramp <= 60000); }
    checkMotion(t, {"t", k}, 60000, 0, 1e-9);
    CHECK(fmt::storedKeys({"t", k}, 60000, 48000).size() == k.size()); // storing it again adds nothing
    CHECK(fmt::storedKeys({"empty", {}}, 10, 48000).size() == 1);
    CHECK(fmt::storedKeys({"late", {{5, 9, at(1, 1, 1)}}}, 10, 48000)[0].sample == 0);
}
TEST_CASE("masters survive a round trip") {
#ifdef _WIN32
    const char* kName = "Мій 'mix' #1"; // no double quotes in file names there
#else
    const char* kName = "Мій \"mix\" #1";
#endif
    TempDir d;
    for (uint32_t sr : {48000u, 96000u}) for (bool adm : {false, true}) {
        const auto s = testScene(sr); const int n = 48000;
        const auto p = d.p / fmt::fromUtf8(std::string(kName) + (adm ? ".wav" : ".atmos"));
        const auto w = adm ? makeAdmWriter() : makeDamfWriter();
        const auto a = save(*w, p, s, n);
        const auto r = openMaster(p);
        checkAudio(*r, a);
        CHECK(r->scene().bed == s.bed); CHECK(r->scene().sampleRate == sr);
        for (size_t i = 0; i < s.objects.size(); ++i)
            // ADM turns a jump into a 250-sample (5.2 ms) slide, as Dolby's converter does, and rounds times to 10 us.
            checkMotion(s.objects[i], r->scene().objects[i], n, adm ? sr / 192 + 2 : 0, adm ? 2e-4 : 1e-7);
        if (adm) {
            CHECK(r->scene().objects[0].name == s.objects[0].name);
            for (size_t k = 0; k < 8; ++k) CHECK(r->scene().objects[0].keys[k].sample == int64_t(k) * 4801);
        }
    }
    CHECK(d.count() == 4);
}
TEST_CASE("corners are exact") {
    TempDir d; const auto s = testScene();
    for (auto name : {"c.wav", "c.atmos"}) {
        save(*(std::string(name) == "c.wav" ? makeAdmWriter() : makeDamfWriter()), d.p / name, s, 48000);
        const auto r = openMaster(d.p / name);
        for (size_t k = 0; k < 8; ++k) CHECK(r->scene().objects[0].keys[k].state.pos == s.objects[0].keys[k].state.pos);
    }
}
TEST_CASE("samples are clipped, not wrapped") {
    std::string b; const float in[] = {1, 2, -1, -2, NAN, INFINITY, 0.5f}; const float* c = in;
    fmt::pack24(&c, 1, 7, b);
    const int want[] = {8388607, 8388607, -8388608, -8388608, 0, 8388607, 4194304};
    for (size_t i = 0; i < 7; ++i) CHECK(int32_t(uint32_t(fmt::getLe(b.data() + i * 3, 3)) << 8) >> 8 == want[i]);
}
TEST_CASE("an unfinished master leaves nothing and spares the old file") {
    TempDir d; const auto s = testScene(); const auto a = noise(s.channelCount(), 100);
    std::vector<const float*> q; for (auto& c : a) q.push_back(c.data());
    for (auto name : {"x.wav", "x.atmos"}) {
        const auto make = [&] { return std::string(name) == "x.wav" ? makeAdmWriter() : makeDamfWriter(); };
        { auto w = make(); w->open(d.p / name, 48000, s.channelCount()); w->write(q.data(), 100); CHECK(d.count() == 1); }
        CHECK(d.count() == 0);
        auto w = make(); w->open(d.p / name, 48000, s.channelCount()); w->write(q.data(), 100); w->abort(); CHECK(d.count() == 0);
        w->open(d.p / name, 48000, s.channelCount()); w->write(q.data(), 100);
        CHECK_THROWS(w->finish(s)); // keyframes past the end
        CHECK(d.count() == 0); CHECK_THROWS(w->write(q.data(), 100));
        save(*w, d.p / name, s, 48000); const auto files = d.count(); const auto before = slurp(d.p / name);
        w->open(d.p / name, 48000, s.channelCount()); w->abort();
        CHECK(d.count() == files); CHECK(slurp(d.p / name) == before);
        for (auto& e : fs::directory_iterator(d.p)) fs::remove(e);
    }
}
TEST_CASE("our axml matches the structure of Dolby's") {
    TempDir d; Scene s; for (int i = 0; i < 10; ++i) s.bed.push_back(BedChannel(i));
    const Vec3 c[] = {{-1, 1, 0}, {1, 1, 0}, {-1, -1, 0}, {1, -1, 0}, {-1, 1, 1}, {1, 1, 1}, {-1, -1, 1}, {1, -1, 1}};
    for (int o = 0; o < 2; ++o) { ObjectTrack t; for (int k = 0; k < 8; ++k) t.keys.push_back({k * 96000, 0, {c[(k + o * 3) % 8]}}); s.objects.push_back(t); }
    save(*makeAdmWriter(), d.p / "t.wav", s, 960000);
    const auto wav = slurp(d.p / "t.wav");
    // Byte for byte what Dolby's converter makes of the same scene. That file is not ours to publish, so only its FNV-1a is here.
    const auto axml = chunk(wav, "axml");
    uint64_t h = 14695981039346656037ull;
    for (char x : axml) h = (h ^ uint8_t(x)) * 1099511628211ull;
    CHECK(axml.size() == 24919); CHECK(h == 8542733237363492766ull);
    CHECK(wav.find("Dolby") == wav.npos);
    // Segment 7 and its checksum as in Dolby's file, then segment 10 (166 bytes, checksum 0x83).
    const auto d1 = chunk(wav, "dbmd"); REQUIRE(d1.size() == 4 + 100 + 170 + 2);
    CHECK(uint8_t(d1[103]) == 0xad); CHECK(d1[104] == 10); CHECK(uint8_t(d1[273]) == 0x83);
}
TEST_CASE("the dbmd checksum of a large segment") {
    TempDir d; Scene s; s.objects.resize(118);
    save(*makeAdmWriter(), d.p / "t.wav", s, 10);
    const auto b = chunk(slurp(d.p / "t.wav"), "dbmd"); REQUIRE(b.size() == 488);
    CHECK(uint8_t(b[485]) == 153); // from a file by Dolby's converter
}
TEST_CASE("binaural mid: kept in ADM, undefined in DAMF") {
    TempDir d; Scene s; s.objects = {{"", {{0, 0, {}}}}}; s.objects[0].keys[0].state.binaural = BinauralMode::Mid;
    save(*makeAdmWriter(), d.p / "t.wav", s, 10); save(*makeDamfWriter(), d.p / "t.atmos", s, 10);
    CHECK(openMaster(d.p / "t.wav")->scene().objects[0].keys[0].state.binaural == BinauralMode::Mid);
    CHECK(openMaster(d.p / "t.atmos")->scene().objects[0].keys[0].state.binaural == BinauralMode::Undefined);
}
TEST_CASE("WAV headers switch to RF64 when a size needs it") {
    using fmt::getLe;
    const auto a = fmt::wavHeader(0xffffffffull + 8, 0xfffffff0, 1, 48000, 128), b = fmt::wavHeader(0x100000000ull + 8, 0xfffffff0, 1, 48000, 128);
    CHECK(a.substr(0, 4) == "RIFF"); CHECK(a.substr(12, 4) == "JUNK"); CHECK(getLe(a.data() + 4, 4) == 0xffffffff); CHECK(getLe(a.data() + 112, 4) == 0xfffffff0);
    CHECK(b.substr(0, 4) == "RF64"); CHECK(b.substr(12, 4) == "ds64"); CHECK(a.size() == b.size());
    CHECK(getLe(b.data() + 20, 8) == 0x100000000ull); CHECK(getLe(b.data() + 28, 8) == 0xfffffff0); CHECK(getLe(b.data() + 112, 4) == 0xffffffff);
}
TEST_CASE("audio past 4 GB is reachable") {
    TempDir d; const auto s = testScene(); const int ch = s.channelCount(); const auto p = d.p / "big.wav";
    save(*fmt::makeAdmWriter(1000), p, s, 48000); // small, but already RF64
    auto wav = slurp(p); REQUIRE(wav.substr(0, 4) == "RF64");
    const auto dataBytes = size_t(48000 * ch * 3);
    const int64_t frames = 250'000'000; const uint64_t bytes = uint64_t(frames) * uint64_t(ch) * 3; // about 5 GB, sparse
    const auto tail = wav.substr(116 + dataBytes);
    { std::ofstream f(p, std::ios::binary | std::ios::trunc);
      const auto h = fmt::wavHeader(116 + bytes + tail.size(), bytes, frames, 48000, ch); f.write(h.data(), 116);
      f.seekp(std::streamoff(116 + bytes - uint64_t(ch) * 3)); f.write("\0\0\x40", 3);
      f.seekp(std::streamoff(116 + bytes)); f.write(tail.data(), std::streamsize(tail.size())); REQUIRE(f.good()); }
    const auto r = openMaster(p); CHECK(r->scene().lengthSamples == frames);
    std::vector<float> v(size_t(ch), 9.f); std::vector<float*> q; for (auto& x : v) q.push_back(&x);
    REQUIRE(r->read(frames - 1, q.data(), 1) == 1); CHECK(v[0] == 0.5f); CHECK(v[1] == 0.f);
}
TEST_CASE("DAMF fields carry over per ID") {
    TempDir d; Scene s; s.objects = {{"", {}}, {"", {}}};
    save(*makeDamfWriter(), d.p / "a.atmos", s, 1000);
    { std::ofstream f(d.p / "a.atmos.metadata", std::ios::trunc);
      f << "sampleRate: 48000\nevents:\n  - ID: 10\n    samplePos: 0\n    active: true\n    pos: [0.5, -0, 0]\n    gain: -3\n  - ID: 11\n    pos: [-1, 1, 1]\n"
           "    size: 0.5\n    gain: -.inf\n    binauralRenderMode: mid\n  - ID: 10\n    samplePos: 100\n    active: false\n  - samplePos: 200\n    active: true\n  - ID: 11\n    gain: 0"; }
    const auto r = openMaster(d.p / "a.atmos"); const auto& o = r->scene().objects;
    REQUIRE(o[0].keys.size() == 3); REQUIRE(o[1].keys.size() == 2);
    CHECK(o[0].keys[2].state.gainDb == -3); CHECK(o[0].keys[2].state.pos.x == 0.5); CHECK(!o[0].keys[1].state.active);
    CHECK(o[1].keys[0].sample == 0); CHECK(o[1].keys[0].state.gainDb == -100); CHECK(o[1].keys[1].sample == 200);
    CHECK(o[1].keys[1].state.size == 0.5); CHECK(o[1].keys[1].state.binaural == BinauralMode::Mid);
}
TEST_CASE("bad files are refused with a reason") {
    TempDir d; const auto w = [&](const char* n, const std::string& t) { std::ofstream(d.p / n, std::ios::binary) << t; return d.p / n; };
    CHECK_THROWS(openMaster(d.p / "none.wav")); CHECK_THROWS(openMaster(w("e", ""))); CHECK_THROWS(openMaster(w("t", "hello: 1\n")));
    CHECK_THROWS(openMaster(w("r.wav", "RIFF"))); CHECK_THROWS(openMaster(w("p.wav", fmt::wavHeader(0, 0, 0, 48000, 2))));
    for (auto x : {"<a>", "<a></b>", "</a>", "<a", "<a b='>"}) CHECK_THROWS(fmt::parseXml(x));
    CHECK(fmt::parseXml("<?xml?><!-- <x> --><n:a k='1>2'><b/>&amp;</n:a>").child("a")->attr("k") == "1>2");
}
