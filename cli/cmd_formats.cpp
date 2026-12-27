#include "Commands.h"
#include "cuboid/Master.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <stdexcept>
using namespace cuboid;
namespace {
std::unique_ptr<MasterWriter> writerFor(const std::filesystem::path& p) {
    auto ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (ext == ".atmos") return makeDamfWriter();
    if (ext == ".wav") return makeAdmWriter();
    throw std::runtime_error("the output must end in .atmos or .wav");
}
int usage(const char* t) { std::fprintf(stderr, "usage: cuboid %s\n", t); return 2; }

int testMaster(const Args& a) {
    if (a.size() != 1) return usage("test-master <out.atmos|out.wav>");
    constexpr int sr = 48000, length = 8 * sr, block = 4096;
    Scene s;
    for (int i = 0; i < kMaxBedChannels; ++i) s.bed.push_back(BedChannel(i));
    auto at = [](double x, double y, double z) { ObjectState o; o.pos = {x, y, z}; return o; };
    // Two objects visit every corner a second apart; the second is three corners ahead.
    for (int o = 0; o < 2; ++o) {
        ObjectTrack t{o ? "Corners B" : "Corners A", {}};
        for (int k = 0; k < 8; ++k) {
            const int c = (k + 3 * o) % 8;
            t.keys.push_back({int64_t(k) * sr, 0, at(c & 1 ? 1 : -1, c & 2 ? -1 : 1, c & 4 ? 1 : 0)});
        }
        s.objects.push_back(t);
    }
    s.objects.push_back({"Through the centre", {{0, 0, at(-1, -1, 0)}, {sr, 6 * sr, at(1, 1, 1)}}});
    ObjectState big = at(0, 1, 0); big.size = 1;
    s.objects.push_back({"Size", {{0, 0, at(0, 1, 0)}, {2 * sr, 2 * sr, big}, {6 * sr, 0, at(0, 1, 0)}}});

    const int n = s.channelCount();
    auto w = writerFor(a[0]); w->open(a[0], sr, n);
    std::vector<std::vector<float>> audio{size_t(n), std::vector<float>(block)}; std::vector<float*> p;
    for (auto& c : audio) p.push_back(c.data());
    for (int pos = 0; pos < length; pos += block) {
        const int frames = std::min(block, length - pos);
        for (int c = 0; c < n; ++c) for (int i = 0; i < frames; ++i) {
            const double t = double(pos + i) / sr;
            const int bed = kMaxBedChannels;
            // Each bed channel sounds in its own 0.8 s slot; each object has its own steady pitch.
            const bool on = c >= bed || int(t / 0.8) == c;
            const double hz = c == int(BedChannel::LFE) ? 50 : c < bed ? 300 : 440 * (1 + 0.25 * (c - bed));
            p[size_t(c)][i] = on ? float(0.1 * std::sin(2 * 3.14159265358979 * hz * t)) : 0.0f;
        }
        w->write(p.data(), frames);
    }
    w->finish(s);
    return 0;
}
int convert(const Args& a) {
    if (a.size() != 2) return usage("convert <in.atmos|in.wav> <out.atmos|out.wav>");
    auto r = openMaster(a[0]); const auto& s = r->scene();
    auto w = writerFor(a[1]); w->open(a[1], s.sampleRate, s.channelCount());
    constexpr int block = 8192;
    std::vector<std::vector<float>> audio{size_t(s.channelCount()), std::vector<float>(block)}; std::vector<float*> p;
    for (auto& c : audio) p.push_back(c.data());
    for (int64_t pos = 0; const int n = r->read(pos, p.data(), block); pos += n) w->write(p.data(), n);
    w->finish(s);
    return 0;
}
int info(const Args& a) {
    if (a.size() != 1) return usage("info <in.atmos|in.wav>");
    const auto r = openMaster(a[0]); const auto& s = r->scene();
    std::printf("%s: %u Hz, %.3f s (%lld samples), %g fps, %d channels\nbed:", s.name.c_str(), s.sampleRate,
                double(s.lengthSamples) / s.sampleRate, (long long)s.lengthSamples, s.fps, s.channelCount());
    for (auto b : s.bed) std::printf(" %s", damfName(b));
    std::printf("%s\n", s.bed.empty() ? " none" : "");
    static constexpr const char* modes[] = {"undefined", "off", "near", "mid", "far"};
    for (size_t i = 0; i < s.objects.size(); ++i) {
        const auto& o = s.objects[i];
        std::printf("object %zu '%s': %zu events", i + 1, o.name.c_str(), o.keys.size());
        if (!o.keys.empty()) {
            auto lo = o.keys[0].state.pos, hi = lo;
            for (auto& k : o.keys) {
                const auto& q = k.state.pos;
                lo = {std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)};
                hi = {std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)};
            }
            std::printf(", x %.3g..%.3g, y %.3g..%.3g, z %.3g..%.3g, binaural %s", lo.x, hi.x, lo.y, hi.y, lo.z, hi.z, modes[int(o.keys[0].state.binaural)]);
        }
        std::printf("\n");
    }
    return 0;
}
Register r1("test-master", {"<out.atmos|out.wav>  write a test master that visits every room corner", testMaster});
Register r2("convert", {"<in> <out>  convert between .atmos and ADM .wav", convert});
Register r3("info", {"<in>  describe a master", info});
}
