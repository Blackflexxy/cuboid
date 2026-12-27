// The Windows side of Region.h. A named section lives exactly as long as somebody has it open, so unlike on POSIX there
// is no name to clean up, nothing is left behind by a crash, and the file backend is not needed.
#include "Region.h"
#ifdef _WIN32
#include <chrono>
#include <map>
#include <random>
#include <thread>
#include <windows.h>
namespace cuboid::bus {
namespace {
/// 24-bit tag of the creation time; 0 = unknown.
uint64_t startTag(HANDLE process) noexcept {
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) return 0;
    const uint64_t h = ((uint64_t(created.dwHighDateTime) << 32 | created.dwLowDateTime) * 0x9E3779B97F4A7C15ull) >> 40;
    return h ? h : 1;
}
std::string sys(const char* what, DWORD e) { return std::string(what) + ": error " + std::to_string(e); }
}
uint64_t selfId() noexcept {
    // Process ids are multiples of 4.
    return uint64_t(GetCurrentProcessId() >> 2 & 0xffffff) << 40 | (startTag(GetCurrentProcess()) & 0xffffff) << 16;
}
bool isAlive(uint64_t id) noexcept {
    const auto pid = DWORD(id >> 40) << 2;
    const uint64_t tag = id >> 16 & 0xffffff;
    if (!pid) return false;
    const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!p) return GetLastError() != ERROR_INVALID_PARAMETER; // that one means no such process
    // An exited process can still be opened while somebody holds a handle to it.
    const bool exited = WaitForSingleObject(p, 0) == WAIT_OBJECT_0;
    const auto now = startTag(p);
    CloseHandle(p);
    return !exited && (!now || !tag || now == tag);
}
std::string shmName(const std::string& session) { return "Local\\cuboid-" + sessionHash(session); }

std::shared_ptr<Region> Region::open(Backend b, const std::string& name, std::string& why, bool& fatal) {
    fatal = false;
    if (b != Backend::Shm) { why = "not used on Windows"; return nullptr; }
    for (int attempt = 0; attempt < 1000; ++attempt) {
        if (attempt) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        // An existing section keeps its size, whatever is asked for here. Unused pages cost no memory.
        const HANDLE h = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, DWORD(sizeof(Layout)), name.c_str());
        if (!h) { why = sys("CreateFileMapping", GetLastError()); return nullptr; }
        auto* head = static_cast<Header*>(MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, kPage));
        if (!head) { why = sys("MapViewOfFile", GetLastError()); fatal = true; CloseHandle(h); return nullptr; }
        uint64_t word = 0;
        if (head->magicVersion.compare_exchange_strong(word, kMagic | kVersion)) word = kMagic | kVersion;
        if (word != (kMagic | kVersion)) {
            const bool ours = (word >> 32) == (kMagic >> 32), used = ours && anyLiveMember(*head);
            UnmapViewOfFile(head);
            CloseHandle(h);
            if (!ours) { why = "existing region is not a Cuboid bus"; fatal = true; return nullptr; }
            if (used) { why = otherVersion(word); fatal = true; return nullptr; }
            continue; // it goes away with its last user
        }
        UnmapViewOfFile(head);
        auto* all = static_cast<Layout*>(MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Layout)));
        if (!all) { why = sys("MapViewOfFile", GetLastError()); CloseHandle(h); return nullptr; }
        if (!all->header.uid.load()) {
            std::random_device rd;
            uint64_t none = 0;
            all->header.uid.compare_exchange_strong(none, (uint64_t(rd()) << 32 | rd()) | 1);
        }
        const int member = join(all->header);
        if (member < 0) { why = "too many processes in this session"; fatal = true; UnmapViewOfFile(all); CloseHandle(h); return nullptr; }
        std::shared_ptr<Region> r(new Region);
        r->backend_ = b;
        r->name_ = name;
        r->map_ = all;
        r->member_ = member;
        r->handle_ = h; // the name disappears with the last handle, even while views remain
        return r;
    }
    why = "timed out while a previous session was closing";
    fatal = true;
    return nullptr;
}
Region::~Region() {
    if (!map_) return;
    header().members[member_].store(0);
    UnmapViewOfFile(map_);
    CloseHandle(handle_);
}
std::shared_ptr<Session> Session::open(const std::string& session, std::string* error) {
    static std::mutex mutex;
    static std::map<std::string, std::weak_ptr<Session>> open;
    std::lock_guard lock(mutex);
    std::erase_if(open, [](auto& e) { return e.second.expired(); });
    if (auto s = open[session].lock()) return s;
    auto s = std::make_shared<Session>();
    std::string why;
    bool fatal = false;
    s->shm = Region::open(Backend::Shm, shmName(session), why, fatal);
    if (!s->shm) {
        if (error) *error = "Cannot open the Cuboid bus. Shared memory: " + why + ".";
        return nullptr;
    }
    open[session] = s;
    return s;
}
}
#endif
