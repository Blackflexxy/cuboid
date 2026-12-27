#include "Commands.h"
#include <cstdio>
#include <exception>
#ifdef _WIN32
#include <windows.h>
#endif
std::map<std::string, Command>& commands() { static std::map<std::string, Command> c; return c; }
int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    const Args a(argv + 1, argv + argc);
    if (auto it = a.empty() ? commands().end() : commands().find(a[0]); it != commands().end()) {
        try { return it->second.run({a.begin() + 1, a.end()}); }
        catch (const std::exception& e) { std::fprintf(stderr, "error: %s\n", e.what()); return 1; }
    }
    std::puts("usage: cuboid <command> [args]");
    for (auto& [n, c] : commands()) std::printf("  %-14s %s\n", n.c_str(), c.help.c_str());
    return a.empty() ? 0 : 2;
}
