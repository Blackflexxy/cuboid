#pragma once
// The shared memory object behind the bus: layout, naming, membership, clean-up.
// Everything in it may be written by another process at any time, so every access is atomic
// and every index is masked. All-zero memory is the valid initial state, so there is no "creator".
#include "cuboid/Bus.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
namespace cuboid::bus {
using U64 = std::atomic<uint64_t>;
static_assert(U64::is_always_lock_free && std::atomic<float>::is_always_lock_free);

inline constexpr uint64_t kMagic = 0x43554230'00000000ull, kVersion = 1; // "CUB0" | layout version
inline constexpr uint64_t kRing = 1u << 18;    // audio samples per slot: 5.4 s at 48 kHz
inline constexpr uint64_t kRecords = 1u << 12; // publish() calls remembered per slot
inline constexpr uint64_t kMaxChunk = 1u << 15; // larger publishes are split
#ifdef _WIN32
inline constexpr size_t kPage = 8192; // the largest alignment MSVC knows
#else
inline constexpr size_t kPage = 16384;
#endif
inline constexpr size_t kTouch = 4096; // stride that reaches every page on any of our systems

// Identity of a process: pid:24 | hash of its start time:24 | generation:16. pid 0 = nobody.
inline constexpr uint64_t kGenMask = 0xffff;
uint64_t selfId() noexcept;
bool isAlive(uint64_t id) noexcept; ///< syscalls; true when it cannot be told
constexpr bool owned(uint64_t id) noexcept { return id >> 40; }

/// One publish(). Audio lives in a per-slot stream; `timeline - pos` maps it to the host timeline.
/// Consecutive records with an unbroken timeline form a run.
struct Record {
    enum { Pos, Frames, Timeline, RunPos, RunRecord, Begin, End = Begin + 5, Flags = End + 5 };
    U64 w[16];
};
static_assert(sizeof(Record) == 128);
struct alignas(kPage) Slot {
    U64 owner;
    // Written before (reserve) and after (head) the payload: a seqlock per ring.
    alignas(128) U64 reservePos;
    U64 reserveRecord;
    U64 headRecord;
    alignas(128) U64 infoSeq;
    U64 info[20]; // instanceId, bedChannel | colour << 32, name length, name
    alignas(kPage) Record records[kRecords];
    alignas(kPage) std::atomic<float> audio[kRing];
};
struct alignas(kPage) Header {
    // This prefix must never change, whatever the version: it lets any build judge and retire any region.
    U64 magicVersion, uid, closing; // closing: id of the process retiring the region, or kGone
    U64 members[256];
    // Versioned from here.
    U64 mirror; // file region only: somebody cannot use shm, so writers must publish here too
};
struct Layout { Header header; Slot slots[kBusSlots]; };
static_assert(sizeof(Header) == kPage);

std::string sessionHash(const std::string&); ///< 16 hex digits
std::string shmName(const std::string& session);
bool anyLiveMember(Header&);  ///< drops the dead ones
int join(Header&);            ///< index in `members`, -1 when full
std::string otherVersion(uint64_t magicVersion);

enum class Backend { Shm, File };
class Region {
public:
    ~Region();
    Header& header() { return map_->header; }
    Slot& slot(int i) { return map_->slots[i]; }
    /// Null with a reason when refused; `fatal` when falling back to the other backend would split the session.
    static std::shared_ptr<Region> open(Backend, const std::string& name, std::string& why, bool& fatal);
private:
    Region() = default;
    Backend backend_{};
    std::string name_;
    Layout* map_ = nullptr;
    int member_ = -1;
    [[maybe_unused]] void* handle_ = nullptr; ///< Windows
};
/// Both backends of a session, shared by all plugins of this binary in this process.
struct Session {
    std::shared_ptr<Region> shm, file; // at least one is set; never `file` on Windows
    static std::shared_ptr<Session> open(const std::string& session, std::string* error);
};
}
