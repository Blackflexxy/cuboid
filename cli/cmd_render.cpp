#include "Commands.h"
#include "cuboid/Render.h"
#include <array>
#include <cstdio>
#include <iostream>
#include <stdexcept>
namespace {
using namespace cuboid;
Layout parse(const std::string& s) {
    static const std::map<std::string, Layout> names {{"stereo", Layout::Stereo}, {"5.1", Layout::L5_1}, {"7.1", Layout::L7_1},
        {"5.1.4", Layout::L5_1_4}, {"7.1.4", Layout::L7_1_4}, {"9.1.6", Layout::L9_1_6}};
    const auto it = names.find(s);
    if (it == names.end()) throw std::runtime_error("unknown layout " + s);
    return it->second;
}
Register gains("gains", {"LAYOUT, then \"x y z size snap\" lines on stdin: print the gain of every speaker", [](const Args& a) {
    if (a.empty()) throw std::runtime_error("which layout?");
    const Layout l = parse(a[0]);
    auto r = makeRenderer(l);
    std::array<float, 32> out {};
    std::array<float*, 32> ch;
    for (size_t i = 0; i < ch.size(); ++i) ch[i] = &out[i];
    const float one = 1;
    ObjectState s;
    while (std::cin >> s.pos.x >> s.pos.y >> s.pos.z >> s.size >> s.snap) {
        r->reset();
        const BlockObject o {&one, s, s};
        r->process({.objects = {&o, 1}}, ch.data(), 1);
        for (int c = 0; c < channelCount(l); ++c) std::printf("%.5f ", double(out[size_t(c)]));
        std::puts("");
    }
    return 0;
}});
}
