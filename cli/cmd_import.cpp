#include "Commands.h"
#include "cuboid/Import.h"
#include <cstdio>
#include <stdexcept>
using namespace cuboid;
namespace {
int import_(const Args& a) {
    std::vector<std::string> files; ImportOptions o;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i] == "--voices") o.layout = ImportLayout::Voices;
        else if (a[i] == "--per-object") o.layout = ImportLayout::PerObject;
        else if (a[i] == "--session" && i + 1 < a.size()) o.session = a[++i];
        else if (a[i].starts_with("--")) throw std::runtime_error("unknown option " + a[i]);
        else files.push_back(a[i]);
    }
    if (files.size() != 2 || !files[1].ends_with(".rpp")) { std::fprintf(stderr, "usage: cuboid import <in.atmos|in.wav> <out.rpp> [--per-object|--voices] [--session NAME]\n"); return 2; }
    const auto p = importToReaper(files[0], files[1], o);
    std::printf("%s: %u Hz, %.3f s, session '%s'\n%zu tracks, %zu items, %zu automation points", files[1].c_str(), p.sampleRate,
                double(p.length) / p.sampleRate, p.session.c_str(), p.tracks.size(), p.items(), p.points());
    if (o.layout == ImportLayout::Voices) std::printf(", %d handovers", p.handovers);
    std::puts("");
    for (auto& w : p.warnings) std::printf("note: %s\n", w.c_str());
    return 0;
}
int compare(const Args& a) {
    if (a.size() < 2 || a.size() > 4) { std::fprintf(stderr, "usage: cuboid compare <original> <re-export> [samples the second is late] [slack in samples]\n"); return 2; }
    auto x = openMaster(a[0]), y = openMaster(a[1]); const double rate = x->scene().sampleRate;
    const auto d = compareMasters(*x, *y, a.size() > 2 ? std::stoll(a[2]) : 0, a.size() > 3 ? std::stoll(a[3]) : 0);
    std::printf("length: %lld and %lld samples\n%d objects compared, %d channels without a partner\n", (long long)x->scene().lengthSamples, (long long)y->scene().lengthSamples, d.objects, d.unmatched);
    std::printf("largest difference: position %.6f at %.4f s, size %.6f, audio with gain %.6f at %.4f s\n", d.position, double(d.positionAt) / rate, d.size, d.audio, double(d.audioAt) / rate);
    return 0;
}
Register r1("import", {"<in> <out.rpp> [--voices|--per-object] [--session NAME]  make a REAPER project of a master", import_});
Register r2("compare", {"<a> <b> [late] [slack]  compare two masters object by object (not for voice layouts)", compare});
}
