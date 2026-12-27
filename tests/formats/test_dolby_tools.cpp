#ifdef __APPLE__
#include <unistd.h>
// Checks our masters with Dolby's own tools, where the user has them installed. macOS paths only.
#include "../../core/src/formats/Internal.h"
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
using namespace cuboid;
namespace fs = std::filesystem;
namespace {
fs::path atmosInfo() { const char* h = std::getenv("HOME"); return fs::path(h ? h : "") / "Library/Application Support/deew/dee/atmos_info"; }
const fs::path converter = "/Applications/Dolby/Dolby Atmos Conversion Tool/cmdline_atmos_conversion_tool";

/// Runs a tool and fails the test if it returns an error or mentions a problem.
void run(const fs::path& tool, const std::string& args, const fs::path& log) {
    const int rc = std::system(("'" + tool.string() + "' " + args + " > '" + log.string() + "' 2>&1").c_str());
    std::ifstream f(log); const std::string out{std::istreambuf_iterator<char>(f), {}};
    INFO(args << "\n" << out);
    CHECK(rc == 0);
    CHECK(out.find("WARN") == out.npos); CHECK(out.find("ERROR") == out.npos);
}
ObjectState at(double x, double y, double z) { ObjectState s; s.pos = {x, y, z}; return s; }
std::vector<std::vector<float>> audioOf(MasterReader& r) {
    std::vector<std::vector<float>> a; std::vector<float*> q;
    for (int c = 0; c < r.scene().channelCount(); ++c) a.emplace_back(size_t(r.scene().lengthSamples));
    for (auto& c : a) q.push_back(c.data());
    r.read(0, q.data(), int(r.scene().lengthSamples));
    return a;
}
}
TEST_CASE("Dolby's tools read our masters as we meant them") {
    if (!fs::exists(atmosInfo()) || !fs::exists(converter)) SKIP("Dolby tools are not installed");
    const auto dir = fs::temp_directory_path() / ("cuboid-dolby-test-" + std::to_string(::getpid())); fs::remove_all(dir); fs::create_directories(dir / "out");

    Scene s; s.bed = {BedChannel::L, BedChannel::R, BedChannel::C, BedChannel::LFE, BedChannel::Lss, BedChannel::Rss};
    ObjectTrack a{"Гітара & \"x\"", {}};
    for (int k = 0; k < 8; ++k) a.keys.push_back({k * 4801, 0, at(k & 1 ? 1 : -1, k & 2 ? -1 : 1, k & 4 ? 1 : 0)});
    ObjectTrack b{"b", {{0, 0, at(-1, -1, 0)}, {5000, 20000, at(1, 1, 1)}, {30000, 0, at(0.1, 0.2, 0.3)}, {33000, 0, at(0.1, 0.2, 0.4)}, {35000, 0, at(0.1, 0.2, 0.3)}, {40000, 0, at(0, 0, 1)}, {44000, 0, at(0.5, 0, 1)}}};
    b.keys[1].state.gainDb = -12; b.keys[1].state.size = 0.7; b.keys[2].state.snap = true; b.keys[4].state.active = false; b.keys[5].state.gainDb = -100;
    // Snap goes off before the inactive event: the converter forgets a snap change that happens across one, also in
    // files that only Dolby's tools have touched.
    s.objects = {a, b, {"near", {}}, {"far", {{0, 0, {}}}}, {"off", {{0, 0, {}}}}};
    s.objects[2].keys = {{0, 0, {}}}; s.objects[2].keys[0].state.binaural = BinauralMode::Near;
    s.objects[3].keys[0].state.binaural = BinauralMode::Far; s.objects[4].keys[0].state.binaural = BinauralMode::Off;

    const int n = 48000, ch = s.channelCount();
    std::vector<std::vector<float>> audio; std::vector<float*> q;
    for (int c = 0; c < ch; ++c) { audio.emplace_back(size_t(n)); for (int i = 0; i < n; ++i) audio.back()[size_t(i)] = float((i * 7919 + c * 104729) % 16777216 - 8388608) / 8388608.0f; }
    for (auto& c : audio) q.push_back(c.data());

    struct Case { const char* name; std::unique_ptr<MasterWriter> w; };
    Case cases[] = {{"damf.atmos", makeDamfWriter()}, {"adm.wav", makeAdmWriter()}, {"rf64.wav", fmt::makeAdmWriter(1000)}};
    for (auto& [name, w] : cases) for (std::string to : {"wav", "atmos"}) {
        INFO(name << " to " << to);
        const auto in = dir / name, log = dir / "log", out = dir / "out" / ("output." + to);
        w->open(in, 48000, ch); w->write(q.data(), n); w->finish(s);
        run(atmosInfo(), "-i '" + in.string() + "'", log);
        run(converter, "-i '" + in.string() + "' -o '" + (dir / "out").string() + "' -f " + to, log);
        const auto ours = openMaster(in), theirs = openMaster(out);
        CHECK(theirs->scene().bed == s.bed);
        CHECK(audioOf(*theirs) == audio);
        REQUIRE(theirs->scene().objects.size() == s.objects.size());
        for (size_t o = 0; o < s.objects.size(); ++o) {
            const auto& x = ours->scene().objects[o].keys; const auto& y = theirs->scene().objects[o].keys;
            REQUIRE(x.size() == y.size());
            for (size_t k = 0; k < x.size(); ++k) {
                INFO("object " << o << " event " << k);
                const auto &u = x[k].state, &v = y[k].state;
                CHECK(x[k].sample == y[k].sample); CHECK(u.binaural == v.binaural);
                // The converter calls a silent event after an inactive one inactive too.
                const auto silent = [](const ObjectState& q) { return !q.active || q.gainDb <= -100; };
                CHECK(silent(u) == silent(v));
                if (silent(u)) continue;
                CHECK(std::abs(u.pos.x - v.pos.x) < 2e-7); CHECK(std::abs(u.pos.y - v.pos.y) < 2e-7); CHECK(std::abs(u.pos.z - v.pos.z) < 2e-7);
                CHECK(std::abs(u.size - v.size) < 2e-6); CHECK(std::abs(u.gainDb - v.gainDb) < 1e-3); CHECK(u.snap == v.snap);
            }
        }
        for (auto& e : fs::directory_iterator(dir / "out")) fs::remove(e);
    }
    // The full 128 channels, with every mode that a scene can hold.
    Scene full; for (int i = 0; i < kMaxBedChannels; ++i) full.bed.push_back(BedChannel(i));
    for (int i = 0; i < kMaxObjects; ++i) { full.objects.push_back({"", {{0, 0, {}}}}); full.objects.back().keys[0].state.binaural = BinauralMode(i % 5); }
    const std::vector<float> silence(4800); const std::vector<const float*> sq(kMaxChannels, silence.data());
    for (auto& [name, w] : cases) {
        w->open(dir / name, 48000, kMaxChannels); w->write(sq.data(), 4800); w->finish(full);
        run(atmosInfo(), "-i '" + (dir / name).string() + "'", dir / "log");
        run(converter, "-i '" + (dir / name).string() + "' -o '" + (dir / "out").string() + "' -f wav", dir / "log");
        CHECK(openMaster(dir / "out/output.wav")->scene().channelCount() == kMaxChannels);
    }
    fs::remove_all(dir);
}
#endif
