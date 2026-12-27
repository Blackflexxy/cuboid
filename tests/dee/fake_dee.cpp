// Stands in for the DEE tools and for dee_shim. The first line of the input file picks the behaviour.
#include "cuboid/Path.h"
#include <chrono>
#include <csignal>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <process.h>
#include <windows.h>
#include <shellapi.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif
namespace fs = std::filesystem;
using cuboid::fromUtf8, cuboid::utf8;
static void spit(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }
static fs::path plus(const fs::path& p, const char* suffix) { auto r = p; r += suffix; return r; }
/// Like the real dee_shim: DEE runs as a child, and a signal to dee_shim does not reach it.
static int runChild(const fs::path& exe, const std::vector<std::string>& args) {
#ifdef _WIN32
    (void) args;
    std::wstring tail = GetCommandLineW();
    tail = L"\"" + exe.wstring() + L"\"" + tail.substr(tail.find(L"\"--\" ") + 4);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), tail.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) return 1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    return int(code);
#else
    std::vector<char*> argv{const_cast<char*>(exe.c_str())};
    for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    const pid_t pid = fork();
    if (pid == 0) { execv(exe.c_str(), argv.data()); _exit(127); }
    int st = 0;
    waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
#endif
}
static int run(const fs::path& self, const std::vector<std::string>& args) {
    const auto here = self.parent_path();
    const auto tool = utf8(self.stem());
    std::string all, in, out, work, prev;
    for (auto& a : args) all += a + "\n";
    spit(here / (tool + ".args"), all);
    if (tool == "dee_shim") {
        fs::path binary;
        size_t i = 0;
        for (; i < args.size() && args[i] != "--"; ++i) if (args[i] == "--binary" && i + 1 < args.size()) binary = fromUtf8(args[i + 1]);
        if (!fs::exists(binary)) { std::printf("dee_shim ERROR: %s: No such file\n", utf8(binary).c_str()); return 1; }
        return runChild(binary, {args.begin() + std::ptrdiff_t(std::min(i + 1, args.size())), args.end()});
    }
    const bool measure = tool == "dee_measure_loudness";
    for (auto& a : args) {
        if (prev == "-i") in = a;
        else if (prev == "-o" || (prev == "--output-manifest" && measure)) out = a;
        else if (prev == "--temp-dir") work = a;
        else if (prev == "--input-manifest") fs::copy_file(fromUtf8(a), here / "seen.json", fs::copy_options::overwrite_existing);
        prev = a;
    }
#ifdef _WIN32
    spit(here / (tool + ".pid"), std::to_string(_getpid()));
#else
    spit(here / (tool + ".pid"), std::to_string(getpid()));
#endif
    if (!work.empty()) spit(fromUtf8(work) / "element.wav", "big\n");
    std::string mode;
    { std::ifstream f(fromUtf8(in), std::ios::binary); std::getline(f, mode); }
    const auto target = fromUtf8(out);
    // Before any output: the test cancels on the first progress it sees.
    if (!measure && mode == "stubborn") std::signal(SIGTERM, SIG_IGN);
    std::printf("\n[2026-12-27 19:35:39.200] Step 1/1 : Working\n\n\r[>      ] 0 %%\r[==>    ] 40 %%");
    std::fflush(stdout);
    if (measure && mode == "badjson") { spit(target, "{\"loudness_manifest\": \n"); return 0; }
    if ((tool == "dee_ddpjoc_encoder" && mode == "fail") || (!measure && mode == "failall")) {
        spit(target, "partial\n");
        std::printf("\n[2026-12-27 19:35:39.296] ERROR: Unsupported thing.\n\n---- Summary of errors and warnings ----\nERROR: Unsupported thing.\n----\nExecution time: 1 seconds\nExit code: 1\n");
        return 1;
    }
    if (!measure) {
        if (mode == "hang" || mode == "stubborn") { spit(target, "partial\n"); std::this_thread::sleep_for(std::chrono::seconds(60)); return 0; }
#ifdef _WIN32
        if (mode == "crash") TerminateProcess(GetCurrentProcess(), 0xC0000005);
#else
        if (mode == "crash") ::kill(getpid(), SIGKILL);
#endif
        if (mode == "nothing") return 0;
    }
    if (measure) spit(target, R"({"loudness_manifest": {"version": "2.0.0", "tracks": [{"id": "a \"b\" {", "atmos_loudness": {
 "binaural": {"integrated_loudness": -10.5, "true_peaks": [-0.5, -1.0]},
 "multichannel": {"integrated_loudness": -18.51, "gated": null, "true_peaks": [-15.0, -3.25, -120.0], "duration": 96000}}}]}}
)");
    else {
        spit(target, tool + "\n");
        if (tool == "dee_dthd_encoder") {
            spit(plus(target, ".log.html"), "log\n");
            spit(plus(target, ".mll"), "job\n");
            std::printf("\n[2026-12-27 19:35:39.296] WARNING: Odd ramps.\n");
        }
    }
    std::printf("\r[======>] 100 %%\n\nExecution time: 1 seconds\nExit code: 0\n");
    return 0;
}
int main(int argc, char** argv) {
    std::vector<std::string> args;
#ifdef _WIN32
    (void) argc; (void) argv;
    wchar_t self[4096];
    GetModuleFileNameW(nullptr, self, 4096);
    int n = 0;
    auto** w = CommandLineToArgvW(GetCommandLineW(), &n);
    for (int i = 1; i < n; ++i) args.push_back(utf8(fs::path(w[i])));
    return run(self, args);
#else
    for (int i = 1; i < argc; ++i) args.push_back(argv[i]);
    return run(argv[0], args);
#endif
}
