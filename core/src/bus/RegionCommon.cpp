#include "Region.h"
#include <cstdio>
#include <iterator>
namespace cuboid::bus {
std::string sessionHash(const std::string& s) {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
    char id[24];
    std::snprintf(id, sizeof id, "%016llx", static_cast<unsigned long long>(h));
    return id;
}
bool anyLiveMember(Header& h) {
    bool live = false;
    for (auto& m : h.members) {
        auto id = m.load();
        if (!id) continue;
        if (isAlive(id)) live = true;
        else m.compare_exchange_strong(id, 0);
    }
    return live;
}
int join(Header& h) {
    const auto me = selfId();
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < int(std::size(h.members)); ++i) {
            uint64_t none = 0;
            if (h.members[i].compare_exchange_strong(none, me)) return i;
        }
        anyLiveMember(h);
    }
    return -1;
}
std::string otherVersion(uint64_t word) {
    return "another Cuboid plugin with bus layout version " + std::to_string(word & 0xffffffff) + " is running, this one has version "
        + std::to_string(kVersion) + "; update all Cuboid plugins and reopen the project";
}
}
