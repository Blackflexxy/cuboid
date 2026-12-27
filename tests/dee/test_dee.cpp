#include <algorithm>
#include "../../core/src/dee/Internal.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <thread>
#ifdef _WIN32
#include <process.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif
using namespace cuboid;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;
namespace fs = std::filesystem;
namespace {
std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
void spit(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }
#ifdef _WIN32
int openFds() { return 0; } // the C++ runtime opens handles of its own
int processId() { return _getpid(); }
bool running(int pid) {
    const HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, DWORD(pid));
    const bool r = p && WaitForSingleObject(p, 0) != WAIT_OBJECT_0;
    if (p) CloseHandle(p);
    return r;
}
void setEnv(const char* k, const fs::path& v) { _wputenv_s(std::wstring(k, k + strlen(k)).c_str(), v.c_str()); }
#else
int processId() { return ::getpid(); }
bool running(int pid) { return ::kill(pid, 0) == 0; }
void setEnv(const char* k, const fs::path& v) { if (v.empty()) ::unsetenv(k); else ::setenv(k, v.c_str(), 1); }
int openFds() { int n = 0; for (int i = 0; i < 1024; ++i) n += ::fcntl(i, F_GETFD) != -1; return n; }
#endif
fs::path program(const char* name) { return std::string(name) + fs::path(CUBOID_FAKE_DEE).extension().string(); }

struct Dir {
    fs::path p;
    explicit Dir(const std::string& name = "cuboid dee тест") {
        static int n = 0;
        p = fs::temp_directory_path() / (name + " " + std::to_string(processId()) + "-" + std::to_string(n++));
        fs::create_directories(p);
    }
    ~Dir() { std::error_code e; fs::remove_all(p, e); }
};
using F = DeeFormat;
struct Fake : Dir {
    DeeOptions o;
    explicit Fake(const std::string& mode, std::vector<F> formats = {F::DdpStreaming}, bool shim = true, const std::string& name = "cuboid dee тест") : Dir(name) {
        o.toolsDir = p / "my tools";
        fs::create_directories(o.toolsDir);
        fs::create_directories(p / "out");
        for (auto t : {"dee_measure_loudness", "dee_ddpjoc_encoder", "dee_dthd_encoder", "dee_ac4ajoc_encoder", "dee_ac4ims_encoder", "dee_shim"}) {
            if (!shim && t == std::string("dee_shim")) continue;
            fs::copy_file(CUBOID_FAKE_DEE, o.toolsDir / program(t));
        }
        o.input = p / "in $(touch x).atmos";
        for (size_t i = 0; i < formats.size(); ++i) o.outputs.push_back({formats[i], deeOutputPath(p / "out" / "o ut", formats, i)});
        spit(o.input, mode + "\n");
    }
    const fs::path& out(size_t i = 0) const { return o.outputs[i].file; }
    size_t outputs() const { return size_t(std::distance(fs::directory_iterator(p / "out"), {})); }
    std::string args(const std::string& tool) const { return slurp(o.toolsDir / (tool + ".args")); }
    int pid(const std::string& tool = "dee_ddpjoc_encoder") const { return std::atoi(slurp(o.toolsDir / (tool + ".pid")).c_str()); }
};
[[maybe_unused]] dee::Command command(const DeeOptions& o, F f, int rate = 0) { return dee::encodeCommand(o, {f, "/o", rate}, "/t", "/s/dee_shim", o.input, "/m.json", -19, "/w", "/w/out"); }
}

#ifndef _WIN32 // the expected paths are POSIX ones
TEST_CASE("arguments") {
    DeeOptions o;
    o.input = "/a b/in.atmos";
    auto c = dee::measureCommand(o, "/t", o.input, "/m.json");
    CHECK(c.exe == "/t/dee_measure_loudness");
    CHECK(c.args == dee::Args{"--input-format", "atmos_mezz", "-i", "/a b/in.atmos", "--progress", "1", "--start", "0", "--loudness-management", "measure_only:dialogue_intelligence=0", "--output-manifest", "/m.json"});

    // Each against what deew 5.10 prints with --long-argument, but for loudness, which it lets the encoder measure.
    c = command(o, F::DdpStreaming);
    CHECK(c.exe == "/s/dee_shim");
    CHECK(c.args == dee::Args{"ddpjoc_encoder", "--binary", "/t/dee_ddpjoc_encoder", "--layout", "5.1", "--bitrate", "1024", "--oamd-as-is", "on", "--", "--input-format", "atmos_mezz", "-i", "/a b/in.atmos",
        "--progress", "1", "--loudness-management", "measure_only:dialogue_intelligence=0", "--input-manifest", "/m.json", "--encoder", "ddpjoc:drc_profile=none", "--start", "0.005333", "-o", "/w/out"});
    c = command(o, F::TrueHd);
    CHECK(c.args == dee::Args{"dthd_encoder", "--binary", "/t/dee_dthd_encoder", "--oamd-as-is", "on", "--as-is", "on", "--drc", "none", "--", "--presentation", "atmos:number_of_elements=16:legacy_authoring=0",
        "--input-format", "atmos_mezz", "-i", "/a b/in.atmos", "--progress", "1", "--loudness-management", "skip:dialnorm=-19", "--temp-dir", "/w", "--start", "0", "-o", "/w/out"});
    c = command(o, F::Ac4Atmos);
    CHECK(c.exe == "/t/dee_ac4ajoc_encoder");
    CHECK(c.args == dee::Args{"-i", "/a b/in.atmos", "--progress", "1", "--loudness-management", "measure_only:dialogue_intelligence=0", "--input-manifest", "/m.json", "--encoder", "drc_profile=none",
        "--data-rate", "448", "--level", "3", "--output-manifest", "/w/mux.json", "--start", "0.042667", "-o", "/w/out"});

    const auto has = [](const dee::Command& k, const std::string& a, const std::string& b) {
        for (size_t i = 0; i + 1 < k.args.size(); ++i) if (k.args[i] == a && k.args[i + 1] == b) return true;
        return false;
    };
    o.phaseShift = false; o.delayMs = 100;
    c = command(o, F::DdpStandard, 768);
    CHECK((has(c, "--layout", "7.1/eac3") && has(c, "--bitrate", "768") && has(c, "--phase90", "off") && has(c, "--encoder", "bluray:drc_profile=none") && has(c, "--add-silence", "0.094667:0") && has(c, "--start", "0")));
    CHECK(has(command(o, F::DdpBluray), "--layout", "7.1"));
    o.delayMs = -20; o.imsMusic = true; o.music = false;
    c = command(o, F::Ac4Ims);
    CHECK((has(c, "--encoder", "mode=music:drc_profile=music_light") && has(c, "--loudness-management", "measure_only:dialogue_intelligence=0") && has(c, "--start", "0.062667")));
    o.cutCodecDelay = false; o.noiseShaping = true; o.elements = 12; o.legacyAuthoring = true;
    c = command(o, F::TrueHd);
    CHECK((has(c, "--noise-shaping", "on") && has(c, "--presentation", "atmos:number_of_elements=12:legacy_authoring=1") && has(c, "--start", "0.020000")));

    // Nothing that needs dee_shim: DEE is run directly.
    o = withoutShimExtras({}); o.input = "/in.atmos"; o.cutCodecDelay = false;
    c = command(o, F::DdpStreaming, 768);
    CHECK(c.exe == "/t/dee_ddpjoc_encoder");
    CHECK((has(c, "--data-rate", "768") && has(c, "--encoder", "drc_profile=none") && has(c, "--start", "0")));
    CHECK(command(o, F::TrueHd).exe == "/s/dee_shim"); // DRC none
    o.drc = "film_light";
    c = command(o, F::TrueHd);
    CHECK(c.exe == "/t/dee_dthd_encoder");
    CHECK(has(c, "--presentation", "atmos:number_of_elements=16:legacy_authoring=0:drc_profile=film_light"));
}
#endif

TEST_CASE("output names") {
    const std::vector<F> all{F::DdpStreaming, F::DdpStandard, F::DdpBluray, F::TrueHd, F::Ac4Atmos, F::Ac4Ims}, one{F::DdpStandard};
    std::vector<std::string> names;
    for (size_t i = 0; i < all.size(); ++i) names.push_back(deeOutputPath("/x/Mix v1.2", all, i).filename().string());
    CHECK(names == std::vector<std::string>{"Mix v1.2.ec3", "Mix v1.2.ddp71.ec3", "Mix v1.2.eb3", "Mix v1.2.thd", "Mix v1.2.ac4", "Mix v1.2.ims.ac4"});
    CHECK(deeOutputPath("/x/a", one, 0) == "/x/a.ec3");
}

TEST_CASE("manual dialnorm in the manifest") {
    const std::string m = R"({"loudness_manifest":{"tracks":[{"atmos_loudness":{"binaural":{"integrated_loudness":-10.5},"multichannel":{"duration":48000,"integrated_loudness": -18.51,"true_peaks":[-1.0]}}}]}})";
    const auto n = dee::withDialnorm(m, -24);
    CHECK(dee::parseManifest(n).dialnorm == -24);
    CHECK(dee::parseManifest(m).seconds == 1);
    CHECK_THAT(n, ContainsSubstring("-10.5") && ContainsSubstring("-24.0"));
}

TEST_CASE("stand-in master") {
    Dir d;
    spit(d.p / "it's.atmos.audio", "a"); spit(d.p / "it's.atmos.metadata", "m");
    spit(d.p / "x.atmos", "version: 0.5.1\npresentations:\n  - type: home\n    metadata: 'it''s.atmos.metadata'\n    audio: \"it's.atmos.audio\"\n    warpMode: normal\n    fps: 24\n");
    fs::create_directory(d.p / "w");
    const auto r = dee::linkMaster(d.p / "x.atmos", "loro", d.p / "w");
    CHECK(slurp(r) == "version: 0.5.1\npresentations:\n  - type: home\n    metadata: master.atmos.metadata\n    audio: master.atmos.audio\n    warpMode: LoRo\n    fps: 24\n");
    CHECK(slurp(d.p / "w/master.atmos.audio") == "a");
    CHECK(slurp(d.p / "w/master.atmos.metadata") == "m");
    fs::remove_all(d.p / "w"); fs::create_directory(d.p / "w");
    CHECK_THAT(slurp(dee::linkMaster(d.p / "x.atmos", "", d.p / "w")), ContainsSubstring("warpMode: normal"));
    spit(d.p / "x.wav", "RIFF....WAVE");
    CHECK(slurp(dee::linkMaster(d.p / "x.wav", "", d.p / "w")) == "RIFF....WAVE");
    CHECK_THROWS_WITH(dee::linkMaster(d.p / "x.wav", "loro", d.p / "w"), ContainsSubstring("only be set for a DAMF"));
}

TEST_CASE("dialnorm rounds and clamps as the encoder does") { // each value checked against a real bitstream
    CHECK(dee::dialnormFor(-24.49) == -24);
    CHECK(dee::dialnormFor(-24.5) == -25);
    CHECK(dee::dialnormFor(-25.5) == -26);
    CHECK(dee::dialnormFor(-120) == -31);
    CHECK(dee::dialnormFor(-0.4) == -1);
    CHECK(dee::dialnormFor(3) == -1);
}

TEST_CASE("manifest errors") {
    for (auto s : {"", "{", "[1,]", "{\"a\":1}x", "{\"loudness_manifest\":{\"tracks\":[]}}", "{\"loudness_manifest\":{\"tracks\":[{\"id\":\"x\"}]}}", "nul"})
        CHECK_THROWS_WITH(dee::parseManifest(s), ContainsSubstring("loudness manifest"));
}

TEST_CASE("output parsing survives any chunking") {
    const std::string s = "\n[2026-12-27 19:35:39.200] Step 1/2 : A\n\r[>  ] 0 %\r[=> ] 50 %\r[==>] 100 %\n[2026-12-27 19:35:39.200] Step 2/2 : B\n\r[=> ] 50 %";
    dee::Output o;
    std::vector<double> f;
    for (char c : s) if (o.feed(&c, 1)) f.push_back(o.fraction);
    CHECK(f == std::vector<double>{0.25, 0.5, 0.75});
}

TEST_CASE("fake tools: one measurement, every format") {
    Fake t("ok", {F::DdpStreaming, F::DdpStandard, F::DdpBluray, F::TrueHd, F::Ac4Atmos, F::Ac4Ims});
    spit(t.out(), "old");
    std::vector<std::vector<double>> seen;
    const int fds = openFds();
    const auto r = deeRun(t.o, [&](DeeProgress p) { seen.push_back({double(p.stage), double(p.output), p.fraction}); });
    CHECK(openFds() == fds);
    CHECK(r.loudness.integrated == Catch::Approx(-18.51));
    CHECK(r.loudness.truePeak == Catch::Approx(-3.25));
    CHECK(r.loudness.dialnorm == -19);
    CHECK(r.loudness.seconds == 2);
    CHECK(r.failed.empty());
    CHECK(r.written.size() == 6);
    CHECK(r.warnings == std::vector<std::string>{"TrueHD Atmos: Odd ramps."});
    // Steps that arrive in one read are merged, so only order and the end of each stage are certain.
    CHECK(std::is_sorted(seen.begin(), seen.end()));
    CHECK(std::count(seen.begin(), seen.end(), std::vector<double>{0, 0, 1}) == 1);
    for (double i = 0; i < 6; ++i) CHECK(std::count(seen.begin(), seen.end(), std::vector<double>{1, i, 1}) == 1);
    CHECK(slurp(t.out(0)) == "dee_ddpjoc_encoder\n");
    CHECK(slurp(t.out(3)) == "dee_dthd_encoder\n");
    CHECK(slurp(t.out(5)) == "dee_ac4ims_encoder\n");
    CHECK(t.outputs() == 6); // no log, job file or temporary folder
    const auto args = t.args("dee_ddpjoc_encoder");
    CHECK_THAT(args, ContainsSubstring("\n" + t.o.input.string() + "\n"));
    const auto manifest = args.substr(args.find("--input-manifest\n") + 17);
    CHECK_FALSE(fs::exists(manifest.substr(0, manifest.find('\n'))));
}

TEST_CASE("fake tools: manual dialnorm and log") {
    Fake t("ok", {F::DdpStreaming, F::TrueHd});
    t.o.dialnorm = -27;
    t.o.keepLog = true;
    deeRun(t.o);
    CHECK_THAT(slurp(t.o.toolsDir / "seen.json"), ContainsSubstring("-27.0") && ContainsSubstring("-10.5"));
    CHECK_THAT(t.args("dee_dthd_encoder"), ContainsSubstring("skip:dialnorm=-27\n"));
    CHECK(slurp(t.out(1).string() + ".log.html") == "log\n");
    CHECK(t.outputs() == 3);
    t.o.outputs = {{F::Ac4Atmos, t.p / "out/a.ac4"}};
    deeRun(t.o);
    CHECK_THAT(slurp(t.o.toolsDir / "seen.json"), ContainsSubstring("-18.51")); // AC-4 keeps the measured one
}

TEST_CASE("fake tools: failures keep the old output and leave nothing behind") {
    const auto [mode, message] = GENERATE(table<std::string, std::string>({
        {"fail", "exit code 1):\nUnsupported thing."}, {"crash", "failed"}, {"nothing", "wrote no bitstream"}, {"badjson", "invalid JSON"}}));
    const bool shim = GENERATE(true, false);
    Fake t(mode, {F::DdpStreaming}, shim);
    if (!shim) t.o = withoutShimExtras(t.o);
    spit(t.out(), "old");
    const int fds = openFds();
    CHECK_THROWS_MATCHES(deeRun(t.o), std::runtime_error, MessageMatches(ContainsSubstring(message)));
    CHECK(openFds() == fds);
    CHECK(slurp(t.out()) == "old");
    CHECK(t.outputs() == 1);
}

TEST_CASE("fake tools: one failed format does not stop the others") {
    Fake t("fail", {F::DdpStreaming, F::TrueHd});
    const auto r = deeRun(t.o);
    REQUIRE(r.failed.size() == 1);
    CHECK_THAT(r.failed[0], ContainsSubstring("DD+ Atmos 5.1") && ContainsSubstring("Unsupported thing."));
    CHECK(r.written == std::vector<fs::path>{t.out(1)});
    CHECK(t.outputs() == 1);
}

TEST_CASE("fake tools: cancel stops the child, and DEE behind dee_shim") {
    const auto mode = GENERATE("hang", "stubborn");
    const auto format = GENERATE(F::DdpStreaming, F::TrueHd, F::Ac4Ims); // the last one runs without dee_shim
    Fake t(mode, {format});
    std::atomic<bool> cancel{false};
    const auto start = std::chrono::steady_clock::now();
    CHECK_THROWS_WITH(deeRun(t.o, [&](DeeProgress p) { if (p.stage == DeeProgress::Encode) cancel = true; }, &cancel), ContainsSubstring("cancelled"));
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(5));
    const int pid = t.pid(format == F::TrueHd ? "dee_dthd_encoder" : format == F::Ac4Ims ? "dee_ac4ims_encoder" : "dee_ddpjoc_encoder");
    REQUIRE(pid > 0);
    CHECK_FALSE(running(pid));
    CHECK(t.outputs() == 0);
}

TEST_CASE("fake tools: a throwing progress callback stops the child") {
    Fake t("hang");
    CHECK_THROWS_WITH(deeRun(t.o, [](DeeProgress p) { if (p.stage == DeeProgress::Encode) throw std::runtime_error("ui"); }), "ui");
    CHECK_FALSE(running(t.pid()));
    CHECK(t.outputs() == 0);
}

#ifndef _WIN32
TEST_CASE("fake tools: a host that ignores SIGCHLD") {
    const auto old = std::signal(SIGCHLD, SIG_IGN);
    Fake good("ok"), bad("fail");
    CHECK_NOTHROW(deeRun(good.o));
    CHECK_THROWS_WITH(deeRun(bad.o), ContainsSubstring("Unsupported thing."));
    std::signal(SIGCHLD, old);
}
#endif

TEST_CASE("bad options fail before anything runs") {
    Fake t("ok");
    auto o = t.o;
    SECTION("rate") { o.outputs[0].dataRate = 700; }
    SECTION("rate of another format") { o.outputs[0].dataRate = 1536; }
    SECTION("rate for TrueHD") { o.outputs = {{F::TrueHd, t.p / "out/a.thd", 1536}}; }
    SECTION("input") { o.input = "/nope.atmos"; }
    SECTION("folder") { o.outputs[0].file = "/nope/x.ec3"; }
    SECTION("same file") { o.outputs[0].file = o.input; }
    SECTION("same output twice") { o.outputs.push_back({F::TrueHd, t.p / "out/../out/o ut.ec3"}); }
    SECTION("tools") { o.toolsDir = "/nope"; }
    SECTION("shim") { o.shim = "/nope"; }
    SECTION("drc") { o.drc = "none:drc_profile_rf=speech"; }
    SECTION("drc, not a profile here") { o.drc = "not_indicated"; }
    SECTION("warp mode") { o.warpMode = "normal\n    fps: 25"; }
    SECTION("warp mode of an odd file") { o.warpMode = "normal"; }
    SECTION("dialnorm") { o.dialnorm = 1; }
    SECTION("dialnorm, low") { o.dialnorm = -32; }
    SECTION("delay") { o.delayMs = std::numeric_limits<double>::quiet_NaN(); }
    SECTION("elements") { o.elements = 13; o.outputs = {{F::TrueHd, t.p / "out/a.thd"}}; }
    CHECK_THROWS_AS(deeRun(o), std::runtime_error);
    CHECK_FALSE(fs::exists(t.o.toolsDir / "dee_measure_loudness.args"));
}

TEST_CASE("without dee_shim") {
    Fake t("ok", {F::DdpStreaming, F::Ac4Atmos}, false);
    CHECK_THAT(deeProblem(t.o, F::DdpStreaming), ContainsSubstring("needs dee_shim"));
    CHECK_THROWS_WITH(deeRun(t.o), ContainsSubstring("needs dee_shim"));
    t.o = withoutShimExtras(t.o);
    CHECK(deeProblem(t.o, F::DdpStreaming).empty());
    CHECK(deeProblem(t.o, F::Ac4Ims).empty());
    CHECK_THAT(deeProblem(t.o, F::DdpStandard), ContainsSubstring("This format needs dee_shim"));
    CHECK_THAT(deeProblem(t.o, F::DdpBluray), ContainsSubstring("This format needs dee_shim"));
    CHECK_THAT(deeProblem(t.o, F::TrueHd), ContainsSubstring("without DRC needs dee_shim"));
    t.o.drc = "film_light";
    CHECK(deeProblem(t.o, F::TrueHd).empty());
    CHECK(deeRun(t.o).written.size() == 2);
    t.o.phaseShift = false;
    CHECK_THAT(deeProblem(t.o, F::DdpStreaming), ContainsSubstring("phase shift"));
    // Above the tools folder counts too, and the variable goes first.
    const auto shim = t.p / program("dee_shim"), other = t.o.toolsDir / program("dee_ddpjoc_encoder");
    fs::copy_file(CUBOID_FAKE_DEE, shim);
    CHECK(findDeeShim(t.o.toolsDir) == shim);
    setEnv("CUBOID_DEE_SHIM", other);
    CHECK(findDeeShim(t.o.toolsDir) == other);
    setEnv("CUBOID_DEE_SHIM", {});
}

namespace {
/// The 5-bit dialnorm of the first E-AC-3 or AC-3 frame.
int dialnormOf(const std::string& b) {
    const bool ac3 = (uint8_t(b[5]) >> 3) <= 10;
    // E-AC-3: sync 16, strmtyp 2, substreamid 3, frmsiz 11, fscod 2, numblkscod 2, acmod 3, lfeon 1, bsid 5.
    // AC-3 at 5.1: sync 16, crc 16, fscod 2, frmsizecod 6, bsid 5, bsmod 3, acmod 3, cmixlev 2, surmixlev 2, lfeon 1.
    return ac3 ? -(uint8_t(b[7]) >> 3) : -(((b[5] & 7) << 2) | ((b[6] >> 6) & 3));
}
}
TEST_CASE("real DEE", "[real]") {
    if (findDeeTools().empty()) SKIP("DEE is not installed");
    const bool shim = !findDeeShim(findDeeTools()).empty();
    Dir d(GENERATE("cuboid real тест", "cuboid 3:4")); // most encoders mishandle ':' in -o
    if (std::system(("python3 '" CUBOID_FIXTURES "/gen_corner_master.py' '" + d.p.string() + "'").c_str()) != 0) SKIP("python3 is not available");
    DeeOptions o;
    if (!shim) o = withoutShimExtras(o);
    o.input = d.p / "t.atmos";
    std::vector<F> formats{F::DdpStreaming, F::Ac4Atmos, F::Ac4Ims};
    if (shim) formats.insert(formats.end(), {F::TrueHd, F::DdpStandard, F::DdpBluray});
    for (size_t i = 0; i < formats.size(); ++i) o.outputs.push_back({formats[i], deeOutputPath(d.p / "o", formats, i)});
    int calls = 0;
    const auto r = deeRun(o, [&](DeeProgress) { ++calls; });
    CHECK(calls > 20);
    for (auto& f : r.failed) FAIL_CHECK(f);
    CHECK(r.loudness.integrated == Catch::Approx(-18.06).margin(0.1));
    CHECK(r.loudness.seconds == Catch::Approx(20));
    const auto b = slurp(o.outputs[0].file);
    REQUIRE(b.size() == 1024000 / 8 * 20);
    CHECK((b[0] == '\x0b' && b[1] == '\x77'));
    CHECK(dialnormOf(b) == r.loudness.dialnorm);
    CHECK(fs::file_size(o.outputs[1].file) / 20 == Catch::Approx(448000 / 8).epsilon(0.05));
    CHECK(fs::file_size(o.outputs[2].file) / 20 == Catch::Approx(256000 / 8).epsilon(0.05));
    if (shim) {
        CHECK(slurp(o.outputs[3].file).substr(4, 4) == "\xf8\x72\x6f\xba");
        for (size_t i : {4, 5}) {
            const auto x = slurp(o.outputs[i].file);
            CHECK(x.size() == 1536000 / 8 * 20);
            CHECK(dialnormOf(x) == r.loudness.dialnorm);
        }
    }
    const auto files = std::distance(fs::directory_iterator(d.p), {});
    CHECK(files == 3 + int(formats.size()));

    // A fixed dialnorm, silence in front and another warp mode.
    auto k = o;
    k.outputs = {{F::DdpStreaming, d.p / "k.ec3", 768}};
    k.dialnorm = -27; k.delayMs = 500; k.warpMode = "normal";
    deeRun(k);
    CHECK(dialnormOf(slurp(d.p / "k.ec3")) == -27);
    CHECK(fs::file_size(d.p / "k.ec3") == Catch::Approx(768000 / 8 * 20.5).epsilon(0.005));
    fs::remove(d.p / "k.ec3");

    const auto last = shim ? F::TrueHd : F::DdpStreaming;
    std::atomic<bool> cancel{false};
    o.outputs = {{last, d.p / "o.ec3"}};
    CHECK_THROWS_WITH(deeRun(o, [&](DeeProgress p) { cancel = p.stage == DeeProgress::Encode && p.fraction > 0.3; }, &cancel), ContainsSubstring("cancelled"));
    CHECK(slurp(d.p / "o.ec3") == b);
    spit(o.input, "junk");
    CHECK_THROWS_WITH(deeRun(o), ContainsSubstring("nsupported or corrupted input file"));
    CHECK(std::distance(fs::directory_iterator(d.p), {}) == files);
}
