// runTool() for Windows. The tool runs in a job, so stopping it also stops what it started.
#ifdef _WIN32
#include "Internal.h"
#include "cuboid/Path.h"
#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <windows.h>
namespace cuboid::dee {
namespace {
struct Handle {
    HANDLE h = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { reset(); }
    void reset() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); h = nullptr; }
};
[[noreturn]] void failWin(const std::string& what) {
    const DWORD e = GetLastError();
    wchar_t text[512];
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0, text, 512, nullptr);
    while (n && (text[n - 1] == L'\n' || text[n - 1] == L'\r' || text[n - 1] == L' ')) --n;
    throw std::runtime_error(what + ": " + (n ? utf8(std::wstring(text, n)) : "error " + std::to_string(e)));
}
/// Quotes one argument the way CommandLineToArgvW and the C runtime read it back.
void append(std::wstring& line, const std::wstring& a) {
    if (!line.empty()) line += L' ';
    line += L'"';
    size_t slashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') { ++slashes; continue; }
        line.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        slashes = 0;
        line += c;
    }
    line.append(2 * slashes, L'\\');
    line += L'"';
}
struct Child {
    Handle job, process;
    ~Child() { stop(); }
    void stop() {
        if (!job.h) return;
        TerminateJobObject(job.h, 1);
        // Termination is asynchronous, and the tools' temporary files are deleted next.
        for (int i = 0; i < 1000; ++i) {
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
            if (!QueryInformationJobObject(job.h, JobObjectBasicAccountingInformation, &info, sizeof info, nullptr) || !info.ActiveProcesses) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (process.h) WaitForSingleObject(process.h, 5000);
        job.reset();
    }
};
void spawn(Child& child, const std::filesystem::path& exe, const Args& args, HANDLE out) {
    child.job.h = CreateJobObjectW(nullptr, nullptr);
    if (!child.job.h) failWin("job object");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE; // also when the host crashes
    if (!SetInformationJobObject(child.job.h, JobObjectExtendedLimitInformation, &limits, sizeof limits)) failWin("job object");

    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    Handle null;
    null.h = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
    if (null.h == INVALID_HANDLE_VALUE) failWin("NUL");

    std::wstring line;
    append(line, exe.wstring());
    for (auto& a : args) append(line, fromUtf8(a).wstring());

    // Only these two handles go to the child; the host's own stay in the host.
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> memory(size);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(memory.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) failWin("cannot run " + utf8(exe));
    HANDLE handles[] = {null.h, out};
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = null.h;
    si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = out;
    si.lpAttributeList = list;
    PROCESS_INFORMATION pi{};
    const bool ok = UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof handles, nullptr, nullptr)
        && CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                          nullptr, nullptr, &si.StartupInfo, &pi);
    const DWORD e = GetLastError();
    DeleteProcThreadAttributeList(list);
    if (!ok) { SetLastError(e); failWin("cannot run " + utf8(exe)); }
    child.process.h = pi.hProcess;
    Handle thread;
    thread.h = pi.hThread;
    if (!AssignProcessToJobObject(child.job.h, pi.hProcess)) {
        const DWORD why = GetLastError();
        TerminateProcess(pi.hProcess, 1);
        SetLastError(why);
        failWin("job object");
    }
    ResumeThread(pi.hThread);
}
}

Args runTool(const Command& command, const std::string& what, const std::function<void(double)>& progress, const std::atomic<bool>* cancel) {
    const auto checkCancel = [&] { if (cancel && cancel->load()) throw std::runtime_error(what + " cancelled"); };
    checkCancel();
    Handle r, w;
    if (!CreatePipe(&r.h, &w.h, nullptr, 1 << 16) || !SetHandleInformation(w.h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) failWin("pipe");
    Child child;
    spawn(child, command.exe, command.args, w.h);
    w.reset();
    Output out;
    const auto drain = [&] {
        char buf[4096];
        for (DWORD ready = 0, n = 0; PeekNamedPipe(r.h, nullptr, 0, nullptr, &ready, nullptr) && ready;) {
            if (!ReadFile(r.h, buf, DWORD(std::min<size_t>(ready, sizeof buf)), &n, nullptr) || !n) return;
            if (out.feed(buf, n) && progress) progress(out.fraction);
        }
    };
    for (bool gone = false; !gone;) {
        checkCancel();
        gone = WaitForSingleObject(child.process.h, 10) == WAIT_OBJECT_0; // before draining, so nothing printed last is missed
        drain();
    }
    out.finish();
    checkCancel();
    DWORD code = 1;
    GetExitCodeProcess(child.process.h, &code);
    if (code != 0) throw std::runtime_error(what + " failed (exit code " + std::to_string(int32_t(code)) + "):" + out.errors());
    if (progress && out.fraction < 1) progress(1);
    return out.warnings;
}
}
#endif
