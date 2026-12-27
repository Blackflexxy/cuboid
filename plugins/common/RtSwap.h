#pragma once
// Hands an object to one audio thread without locks. set() is for other threads and returns
// only when the audio thread can no longer see the old object, which it then destroys.
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
namespace cuboid {
template <class T> class RtSwap {
public:
    ~RtSwap() { set(nullptr); }
    /// Audio thread. The pointer (may be null) stays valid for the lifetime of the Use.
    class Use {
    public:
        explicit Use(RtSwap& s) noexcept : s_(s) {
            do { p_ = s.cur_.load(); s.hazard_.store(p_); } while (s.cur_.load() != p_);
        }
        ~Use() { s_.hazard_.store(nullptr); }
        Use(const Use&) = delete;
        Use& operator=(const Use&) = delete;
        T* get() const noexcept { return p_; }
        T* operator->() const noexcept { return p_; }
        explicit operator bool() const noexcept { return p_ != nullptr; }
    private:
        RtSwap& s_; T* p_;
    };
    /// Callers must serialise set() and get() among themselves.
    void set(std::unique_ptr<T> next) {
        T* old = cur_.exchange(next.get());
        while (old && hazard_.load() == old) std::this_thread::sleep_for(std::chrono::microseconds(100));
        owned_ = std::move(next);
    }
    T* get() const noexcept { return owned_.get(); }
private:
    std::atomic<T*> cur_{nullptr}, hazard_{nullptr};
    std::unique_ptr<T> owned_;
};
}
