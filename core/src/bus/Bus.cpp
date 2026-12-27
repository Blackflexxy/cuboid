// The audio side of the bus. See docs/bus.md.
#include "Region.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <thread>
#ifdef _WIN32
namespace cuboid {
static const char* kNoWindows = "The Cuboid bus is not implemented on Windows yet.";
std::unique_ptr<BusWriter> joinBus(const std::string&, const SourceInfo&, std::string* e) { if (e) *e = kNoWindows; return nullptr; }
std::unique_ptr<BusReader> openBus(const std::string&, std::string* e) { if (e) *e = kNoWindows; return nullptr; }
}
#else
namespace cuboid {
namespace {
using namespace bus;
constexpr auto relaxed = std::memory_order_relaxed;
constexpr auto acquire = std::memory_order_acquire;
constexpr auto release = std::memory_order_release;
constexpr int64_t kJitter = 2; // hosts that derive the position from beats can be a sample off
constexpr uint64_t kLive = 1u << 16; // Flags: generation:16 | live:1 | begin:8 | end:8

uint64_t packSwitches(const ObjectState& s) noexcept { return uint64_t(s.active) | uint64_t(s.snap) << 1 | (uint64_t(s.binaural) & 7) << 2; }
void unpackSwitches(uint64_t v, ObjectState& s) noexcept {
    s.active = v & 1;
    s.snap = v >> 1 & 1;
    const auto b = v >> 2 & 7;
    s.binaural = b <= uint64_t(BinauralMode::Far) ? BinauralMode(b) : BinauralMode::Undefined;
}
ObjectState mix(const ObjectState& a, const ObjectState& b, uint64_t at, uint64_t of) noexcept {
    if (at >= of) return b;
    if (at == 0) return a;
    const double f = double(at) / double(of);
    auto m = [f](double x, double y) { return x == y ? x : x + (y - x) * f; };
    ObjectState s = a;
    s.pos = {m(a.pos.x, b.pos.x), m(a.pos.y, b.pos.y), m(a.pos.z, b.pos.z)};
    s.size = m(a.size, b.size);
    s.gainDb = m(a.gainDb, b.gainDb);
    return s;
}

/// The writing end of one slot in one region.
class Track {
public:
    bool claim(Slot& s, uint64_t me, bool faultIn) noexcept {
        auto cur = s.owner.load();
        if (owned(cur) && isAlive(cur)) return false;
        const auto mine = (me & ~kGenMask) | ((cur + 1) & kGenMask);
        if (!s.owner.compare_exchange_strong(cur, mine)) return false;
        slot_ = &s;
        id_ = mine;
        // Carry on from where the last owner got to; its records are told apart by generation.
        record_ = s.headRecord.load();
        pos_ = s.reservePos.load();
        s.infoSeq.store(s.infoSeq.load() | 1); // unreadable until setInfo()
        // Fault the pages in now rather than on the audio thread.
        auto touch = [](auto& x) { auto v = x.load(); x.compare_exchange_strong(v, v); };
        for (size_t i = 0; faultIn && i < kRecords; i += kPage / sizeof(Record)) touch(s.records[i].w[0]);
        for (size_t i = 0; faultIn && i < kRing; i += kPage / sizeof(float)) touch(s.audio[i]);
        return true;
    }
    void drop() noexcept {
        if (!slot_) return;
        auto mine = id_;
        slot_->owner.compare_exchange_strong(mine, id_ & kGenMask);
        slot_ = nullptr;
    }
    explicit operator bool() const noexcept { return slot_; }
    void setInfo(const SourceInfo& i) noexcept {
        uint64_t w[20]{};
        size_t n = std::min(i.name.size(), sizeof w - 24);
        while (n && n < i.name.size() && (static_cast<unsigned char>(i.name[n]) & 0xC0) == 0x80) --n; // whole UTF-8 characters
        w[0] = i.instanceId;
        w[1] = uint32_t(i.bedChannel) | uint64_t(i.colour) << 32;
        w[2] = n;
        std::memcpy(w + 3, i.name.data(), n);
        const auto odd = slot_->infoSeq.load(relaxed) | 1;
        slot_->infoSeq.store(odd, relaxed);
        std::atomic_thread_fence(release);
        for (int k = 0; k < 20; ++k) slot_->info[k].store(w[k], relaxed);
        slot_->infoSeq.store(odd + 1, release);
    }
    void publish(int64_t timeline, bool playing, const float* audio, uint64_t n, const ObjectState& a, const ObjectState& b) noexcept {
        auto& s = *slot_;
        if (s.owner.load(relaxed) != id_) return;
        const int64_t expected = int64_t(uint64_t(runTimeline_) + (pos_ - runPos_));
        const bool same = inRun_ && live_ != playing && (!playing || std::abs(double(timeline) - double(expected)) <= kJitter);
        if (!same) {
            runPos_ = pos_;
            runRecord_ = record_;
            runTimeline_ = playing ? timeline : 0;
            live_ = !playing;
            inRun_ = true;
        } else timeline = expected;
        s.reservePos.store(pos_ + n, relaxed);
        s.reserveRecord.store(record_ + 1, relaxed);
        std::atomic_thread_fence(release); // whoever sees any of the payload below also sees the reservation
        const uint64_t at = pos_ % kRing, first = std::min(n, kRing - at);
        for (uint64_t i = 0; i < first; ++i) s.audio[at + i].store(audio[i], relaxed);
        for (uint64_t i = first; i < n; ++i) s.audio[i - first].store(audio[i], relaxed);
        auto& w = s.records[record_ % kRecords].w;
        w[Record::Pos].store(pos_, relaxed);
        w[Record::Frames].store(n, relaxed);
        w[Record::Timeline].store(uint64_t(playing ? timeline : 0), relaxed);
        w[Record::RunPos].store(runPos_, relaxed);
        w[Record::RunRecord].store(runRecord_, relaxed);
        const ObjectState* st[2] = {&a, &b};
        for (int e = 0; e < 2; ++e) {
            const double v[5] = {st[e]->pos.x, st[e]->pos.y, st[e]->pos.z, st[e]->size, st[e]->gainDb};
            for (int k = 0; k < 5; ++k) w[Record::Begin + 5 * e + k].store(std::bit_cast<uint64_t>(v[k]), relaxed);
        }
        w[Record::Flags].store((id_ & kGenMask) | (playing ? 0 : kLive) | packSwitches(a) << 17 | packSwitches(b) << 25, relaxed);
        pos_ += n;
        s.headRecord.store(++record_, release);
    }
private:
    Slot* slot_ = nullptr;
    uint64_t id_ = 0, pos_ = 0, record_ = 0, runPos_ = 0, runRecord_ = 0;
    int64_t runTimeline_ = 0;
    bool inRun_ = false, live_ = false;
};

class Writer final : public BusWriter {
public:
    explicit Writer(std::shared_ptr<Session> s) : session_(std::move(s)) {}
    ~Writer() override { main_.drop(); mirror_.drop(); }
    bool claim() {
        // The same index in both regions, so slot numbers mean the same to everyone.
        const auto me = selfId();
        auto& first = session_->shm ? session_->shm : session_->file;
        const bool mirrored = session_->file && session_->file->header().mirror.load(); // else leave the disk alone
        for (int i = 0; i < kBusSlots; ++i) {
            if (!main_.claim(first->slot(i), me, true)) continue;
            if (session_->shm && session_->file && !mirror_.claim(session_->file->slot(i), me, mirrored)) { main_.drop(); continue; }
            slot_ = i;
            return true;
        }
        return false;
    }
    int slot() const noexcept override { return slot_; }
    void setInfo(const SourceInfo& i) override {
        std::lock_guard lock(infoMutex_);
        main_.setInfo(i);
        if (mirror_) mirror_.setInfo(i);
    }
    void publish(int64_t t, bool playing, const float* audio, int frames, const ObjectState& a, const ObjectState& b) noexcept override {
        if (!audio || frames <= 0) return;
        const bool both = mirror_ && session_->file->header().mirror.load(relaxed);
        for (uint64_t done = 0, n = uint64_t(frames); done < n;) {
            const auto m = std::min(n - done, kMaxChunk);
            const auto from = mix(a, b, done, n), to = mix(a, b, done + m, n);
            main_.publish(t + int64_t(done), playing, audio + done, m, from, to);
            if (both) mirror_.publish(t + int64_t(done), playing, audio + done, m, from, to);
            done += m;
        }
    }
private:
    std::shared_ptr<Session> session_;
    Track main_, mirror_;
    std::mutex infoMutex_;
    int slot_ = -1;
};

struct Rec {
    uint64_t pos, frames, timeline, runPos, runRecord, flags;
    uint64_t end() const noexcept { return pos + frames; }
    bool live() const noexcept { return flags & kLive; }
};

/// The reading end of one slot in one region. A stream sample is consumed at most once and never after a
/// later one, which is what keeps audio of an earlier pass out after a loop, seek or restart.
class Cursor {
public:
    enum Result { Done, NotYet, Lost };
    Result read(Slot& s, uint64_t owner, int64_t t, bool playing, float* out, uint64_t n, ObjectState& a, ObjectState& b) noexcept {
        if (owner != owner_) { *this = {}; owner_ = owner; }
        head_ = s.headRecord.load(acquire);
        const auto result = playing ? timelineRead(s, t, out, n, a, b) : liveRead(s, out, n, a, b);
        wasPlaying_ = playing;
        return result;
    }
private:
    bool load(Slot& s, uint64_t i, Rec& r) const noexcept {
        if (i >= head_ || head_ - i > kRecords) return false;
        auto& w = s.records[i % kRecords].w;
        r = {w[Record::Pos].load(relaxed), w[Record::Frames].load(relaxed), w[Record::Timeline].load(relaxed),
             w[Record::RunPos].load(relaxed), w[Record::RunRecord].load(relaxed), w[Record::Flags].load(relaxed)};
        return (r.flags & kGenMask) == (owner_ & kGenMask) && r.frames - 1 < kMaxChunk;
    }
    static ObjectState stateIn(Slot& s, uint64_t i, uint64_t at, uint64_t frames) noexcept {
        auto& w = s.records[i % kRecords].w;
        ObjectState st[2];
        const auto flags = w[Record::Flags].load(relaxed);
        for (int e = 0; e < 2; ++e) {
            double v[5];
            for (int k = 0; k < 5; ++k) v[k] = std::bit_cast<double>(w[Record::Begin + 5 * e + k].load(relaxed));
            st[e].pos = {v[0], v[1], v[2]};
            st[e].size = v[3];
            st[e].gainDb = v[4];
            unpackSwitches(flags >> (17 + 8 * e) & 0xff, st[e]);
        }
        return mix(st[0], st[1], at, frames);
    }
    /// The record of the run ending in record `last` that holds stream position p.
    bool locate(Slot& s, uint64_t p, uint64_t first, uint64_t last, uint64_t& i, Rec& r) const noexcept {
        if (head_ > kRecords) first = std::max(first, head_ - kRecords);
        while (first < last) {
            const auto mid = first + (last - first) / 2;
            if (!load(s, mid, r)) return false;
            if (r.end() <= p) first = mid + 1; else last = mid;
        }
        i = first;
        return load(s, i, r) && p - r.pos < r.frames;
    }
    /// The newest run that has timeline t and was not consumed yet.
    bool find(Slot& s, uint64_t t, uint64_t notBefore, uint64_t& i, Rec& r) const noexcept {
        uint64_t last = head_ - 1;
        for (int runs = 0; runs < 256 && load(s, last, r); ++runs) {
            if (r.end() <= notBefore) return false;
            const uint64_t p = r.pos + (t - r.timeline), low = std::max({r.runPos, notBefore, r.end() > kRing ? r.end() - kRing : 0});
            if (!r.live() && low < r.end() && p - low < r.end() - low) return locate(s, p, r.runRecord, last, i, r);
            if (r.runRecord == 0 || r.runRecord > last) return false;
            last = r.runRecord - 1;
        }
        return false;
    }
    static void copy(Slot& s, uint64_t p, float* out, uint64_t n) noexcept {
        const uint64_t at = p % kRing, first = std::min(n, kRing - at);
        for (uint64_t i = 0; i < first; ++i) out[i] = s.audio[at + i].load(relaxed);
        for (uint64_t i = first; i < n; ++i) out[i] = s.audio[i - first].load(relaxed);
    }
    /// True when nothing we copied can have been overwritten meanwhile.
    bool intact(Slot& s, uint64_t firstPos, uint64_t firstRecord) const noexcept {
        std::atomic_thread_fence(acquire);
        return s.reservePos.load(relaxed) - firstPos <= kRing && s.reserveRecord.load(relaxed) - firstRecord <= kRecords
            && s.owner.load(relaxed) == owner_;
    }
    Result timelineRead(Slot& s, int64_t timeline, float* out, uint64_t n, ObjectState& a, ObjectState& b) noexcept {
        if (hasNext_ && timeline != next_ && std::abs(double(timeline) - double(next_)) <= kJitter) timeline = next_;
        uint64_t t = uint64_t(timeline), pos = pos_, i = record_, firstPos = 0, firstRecord = 0;
        for (uint64_t done = 0; done < n;) {
            // Usually the next record: the timeline goes on, or both sides wrapped at the end of a loop.
            Rec r;
            bool ok = load(s, i, r) && !r.live() && t - r.timeline < r.frames && r.pos + (t - r.timeline) >= pos;
            if (!ok) ok = head_ && find(s, t, pos, i, r);
            if (!ok) return NotYet;
            const uint64_t offset = t - r.timeline, m = std::min(n - done, r.frames - offset);
            if (!done) {
                a = stateIn(s, i, offset, r.frames);
                firstPos = r.pos + offset;
                firstRecord = i;
            }
            copy(s, r.pos + offset, out + done, m);
            done += m;
            t += m;
            pos = r.pos + offset + m;
            if (done == n) b = stateIn(s, i, offset + m, r.frames);
            if (offset + m == r.frames) ++i;
        }
        if (!intact(s, firstPos, firstRecord)) return Lost;
        pos_ = pos;
        record_ = i;
        next_ = int64_t(t);
        hasNext_ = true;
        return Done;
    }
    /// Stopped transport: a small FIFO that starts one block behind the writer.
    Result liveRead(Slot& s, float* out, uint64_t n, ObjectState& a, ObjectState& b) noexcept {
        Rec r;
        const bool any = head_ && load(s, head_ - 1, r);
        if (wasPlaying_) { // whatever was rendered ahead before the stop is void
            if (any) { pos_ = r.end(); record_ = head_; }
            hasNext_ = false;
        }
        if (!any || !r.live()) return NotYet;
        const uint64_t end = r.end(), want = std::max(n, r.frames), last = head_ - 1, runRecord = r.runRecord, runPos = r.runPos;
        if (livePos_ < runPos || livePos_ > end || end - livePos_ > 4 * want) livePos_ = end - runPos > want ? end - want : runPos;
        if (end - livePos_ < n) return NotYet; // the next try finds more, so the FIFO grows by itself when threads are uneven
        uint64_t i, j;
        if (!locate(s, livePos_, runRecord, last, i, r)) return Lost;
        a = stateIn(s, i, livePos_ - r.pos, r.frames);
        if (!locate(s, livePos_ + n - 1, i, last, j, r)) return Lost;
        b = stateIn(s, j, livePos_ + n - r.pos, r.frames);
        copy(s, livePos_, out, n);
        if (!intact(s, livePos_, i)) { livePos_ = end; return Lost; }
        livePos_ += n;
        return Done;
    }
    uint64_t owner_ = 0, head_ = 0;
    uint64_t pos_ = 0, record_ = 0; // first stream position, and its record, not consumed yet
    int64_t next_ = 0;              // timeline position after the last read
    uint64_t livePos_ = ~0ull;
    bool hasNext_ = false, wasPlaying_ = false;
};

class Reader final : public BusReader {
public:
    explicit Reader(std::shared_ptr<Session> s) : session_(std::move(s)), regions_{session_->shm.get(), session_->file.get()} {}
    std::optional<SourceInfo> source(int slot) const override {
        if (slot < 0 || slot >= kBusSlots) return {};
        for (int g = 0; g < 2; ++g) {
            if (!regions_[g]) continue;
            auto& s = regions_[g]->slot(slot);
            auto owner = s.owner.load();
            if (!owned(owner)) continue;
            if (!isAlive(owner)) { s.owner.compare_exchange_strong(owner, owner & kGenMask); continue; }
            if (touched_[g][slot].exchange(owner) != owner) { // map the pages before the audio thread needs them
                [[maybe_unused]] volatile double sink;
                for (size_t i = 0; i < kRecords; i += kPage / sizeof(Record)) sink = double(s.records[i].w[0].load(relaxed));
                for (size_t i = 0; i < kRing; i += kPage / sizeof(float)) sink = s.audio[i].load(relaxed);
            }
            for (int tries = 0; tries < 1000; ++tries) {
                const auto seq = s.infoSeq.load(acquire);
                uint64_t w[20];
                for (int k = 0; k < 20; ++k) w[k] = s.info[k].load(relaxed);
                std::atomic_thread_fence(acquire);
                if (seq & 1 || s.infoSeq.load(relaxed) != seq) { std::this_thread::yield(); continue; }
                SourceInfo i;
                i.instanceId = w[0];
                i.bedChannel = int32_t(uint32_t(w[1]));
                if (i.bedChannel < -1 || i.bedChannel >= kMaxBedChannels) i.bedChannel = -1;
                i.colour = uint32_t(w[1] >> 32);
                i.name.assign(reinterpret_cast<const char*>(w + 3), std::min<uint64_t>(w[2], sizeof w - 24));
                return i;
            }
        }
        return {};
    }
    bool isLive(int slot) const noexcept override { return slot >= 0 && slot < kBusSlots && pick(slot) >= 0; }
    BusRead read(int slot, int64_t timeline, bool playing, float* audio, int frames, ObjectState& a, ObjectState& b, std::chrono::microseconds wait) noexcept override {
        if (!audio || frames <= 0) return BusRead::Missing;
        if (slot >= 0 && slot < kBusSlots && uint64_t(frames) <= kRing) {
            const bool mayWait = wait.count() > 0;
            const auto start = mayWait ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
            for (unsigned tries = 0;; ++tries) {
                const int g = pick(slot);
                if (g < 0) break;
                auto& s = regions_[g]->slot(slot);
                const auto owner = s.owner.load(acquire);
                const auto got = cursors_[g][slot].read(s, owner, timeline, playing, audio, uint64_t(frames), a, b);
                if (got == Cursor::Done) return BusRead::Ok;
                if (got == Cursor::Lost || !mayWait || std::chrono::steady_clock::now() - start >= wait) break;
                if (tries % 64 == 63 && !isAlive(owner)) break; // no point in waiting for a crashed sender
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
        }
        std::fill_n(audio, frames, 0.0f);
        a = b = {};
        return BusRead::Missing;
    }
private:
    int pick(int slot) const noexcept {
        for (int g = 0; g < 2; ++g)
            if (regions_[g] && owned(regions_[g]->slot(slot).owner.load(acquire))) return g;
        return -1;
    }
    std::shared_ptr<Session> session_;
    Region* regions_[2];
    Cursor cursors_[2][kBusSlots];
    mutable std::atomic<uint64_t> touched_[2][kBusSlots]{};
};
}
std::unique_ptr<BusWriter> joinBus(const std::string& session, const SourceInfo& info, std::string* error) {
    auto s = Session::open(session, error);
    if (!s) return nullptr;
    auto w = std::make_unique<Writer>(std::move(s));
    if (!w->claim()) { if (error) *error = "All " + std::to_string(kBusSlots) + " sources of this session are in use."; return nullptr; }
    w->setInfo(info);
    return w;
}
std::unique_ptr<BusReader> openBus(const std::string& session, std::string* error) {
    auto s = Session::open(session, error);
    return s ? std::make_unique<Reader>(std::move(s)) : nullptr;
}
}
#endif
