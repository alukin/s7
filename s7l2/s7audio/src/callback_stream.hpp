// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include <s7/hardware.hpp>
#include <s7/realtime.hpp>
#include <algorithm>
#include <cstring>
#include <limits>
#include <stop_token>
#include <thread>
#if defined(__linux__)
// sem_post-backed: release() never blocks, so callbacks may signal it.
#include <semaphore>
#define S7_AUDIO_WAKE_SEMAPHORE 1
#endif

namespace s7::audio::detail {
using namespace hardware;
// One producer, one consumer. Producer publishes complete interleaved frames.
// No mutex, allocation, logging or graph calls on either callback path.
class Ring {
public:
    explicit Ring(const Request& r) : bytes_(r.queue_frames*r.frame_bytes()), capacity_(r.queue_frames), stride_(r.frame_bytes()) {}
    std::size_t push(const std::byte* data,std::size_t frames) noexcept {
        auto w=write_.load(std::memory_order_relaxed);
        const auto rd=read_.load(std::memory_order_acquire);
        const auto n=std::min<std::uint64_t>(frames,capacity_-(w-rd));
        copy_in(data,w,n); write_.store(w+n,std::memory_order_release); return n;
    }
    std::size_t pop(std::byte* data,std::size_t frames) noexcept {
        auto rd=read_.load(std::memory_order_relaxed);
        const auto w=write_.load(std::memory_order_acquire);
        const auto n=std::min<std::uint64_t>(frames,w-rd);
        const auto first=std::min<std::uint64_t>(n,capacity_-rd%capacity_);
        std::memcpy(data,bytes_.data()+(rd%capacity_)*stride_,first*stride_);
        std::memcpy(data+first*stride_,bytes_.data(),(n-first)*stride_);
        read_.store(rd+n,std::memory_order_release); return n;
    }
    // Only the consumer calls this. Its read position cannot change under it.
    std::uint64_t readable() const noexcept {
        return write_.load(std::memory_order_acquire)-read_.load(std::memory_order_relaxed);
    }
private:
    void copy_in(const std::byte* d,std::uint64_t w,std::size_t n) noexcept {
        const auto first=std::min<std::uint64_t>(n,capacity_-w%capacity_);
        if (d) {
            std::memcpy(bytes_.data()+(w%capacity_)*stride_,d,first*stride_);
            std::memcpy(bytes_.data(),d+first*stride_,(n-first)*stride_);
        } else {
            std::memset(bytes_.data()+(w%capacity_)*stride_,0,first*stride_);
            std::memset(bytes_.data(),0,(n-first)*stride_);
        }
    }
    std::vector<std::byte> bytes_;
    std::uint64_t capacity_,stride_;
    alignas(64) std::atomic<std::uint64_t> write_{};
    alignas(64) std::atomic<std::uint64_t> read_{};
};
static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
static_assert(std::atomic<Status>::is_always_lock_free);

inline std::size_t playback_refill_frames(const Request& request) {
    const auto policy=request.options.find("underrun");
    if (policy==request.options.end()) return 0;
    if (request.direction!=Direction::Playback || (policy->second!="fault" && policy->second!="rebuffer"))
        throw std::invalid_argument("Audio underrun must be fault or rebuffer on playback");
    return policy->second=="rebuffer" ? std::max(request.block_frames,request.queue_frames/2) : 0;
}

class CallbackStream : public Stream {
public:
    explicit CallbackStream(Descriptor d) : Stream(std::move(d)),
        refill_frames_(playback_refill_frames(descriptor().actual)), ring_(descriptor().actual) {}
    std::uint64_t emergency_output_frames() const noexcept override { return emergency_.load(); }
    void fault(Status s,int native_error=0) noexcept {
        std::uint64_t expected=0;
        const auto event=(static_cast<std::uint64_t>(static_cast<std::uint32_t>(native_error))<<32)|static_cast<std::uint32_t>(s);
        fault_.compare_exchange_strong(expected,event,std::memory_order_release);
        wake();
    }
    void cancel() noexcept override { Stream::cancel(); wake(); }
    Status callback_status() const noexcept { return static_cast<Status>(fault_.load(std::memory_order_acquire)&0xffffffffu); }
    int callback_error() const noexcept { return static_cast<std::int32_t>(fault_.load(std::memory_order_acquire)>>32); }
    void capture(const void* p,std::size_t n) noexcept {
        if (callback_status()!=Status::Ok || cancelled()) return;
        if (!p) { fault(Status::ContinuityLost); return; }
        if (ring_.push(static_cast<const std::byte*>(p),n)!=n) fault(Status::Overflow);
        wake();
    }
    void capture_silence(std::size_t n) noexcept {
        if (callback_status()!=Status::Ok || cancelled()) return;
        if (ring_.push(nullptr,n)!=n) fault(Status::Overflow);
        wake();
    }
    void playback_underflow() noexcept {
        // A native underflow can describe a previous device period. With
        // recovery enabled, play queued PCM if it is available now.
        if (!refill_frames_) fault(Status::Underflow);
    }
    void limit_playback(std::uint64_t frames) {
        if (!frames || state() != State::Prepared || descriptor().actual.direction != Direction::Playback)
            throw std::logic_error("Set a positive playback limit before starting playback");
        playback_left_ = frames;
    }
    // True once the entire finite prefix has reached a native callback.
    bool playback(void* p,std::size_t n) noexcept {
        if (!p) { fault(Status::BackendError); return false; }
        const auto& request=descriptor().actual;
        const auto stride=request.frame_bytes();
        if (n>std::numeric_limits<std::size_t>::max()/stride) { fault(Status::BackendError); return false; }
        const auto needed = playback_left_ ? std::min<std::uint64_t>(n, *playback_left_) : n;
        std::size_t count=0;
        if (callback_status()==Status::Ok && !cancelled()) {
            const auto refill = std::min(request.queue_frames,std::max(refill_frames_,n));
            if (refilling_ && ring_.readable() >= (playback_left_ ? std::min<std::uint64_t>(refill, *playback_left_) : refill))
                refilling_=false;
            if (!refilling_) count=ring_.pop(static_cast<std::byte*>(p),needed);
            if (count) wake(); // space for a waiting writer
        }
        if (count<n) {
            std::memset(static_cast<std::byte*>(p)+count*stride,0,(n-count)*stride);
        }
        if (count < needed) {
            emergency_.fetch_add(needed-count,std::memory_order_relaxed);
            if (!cancelled()) {
                playback_underflow();
                refilling_=refill_frames_!=0;
            }
        }
        if (!playback_left_) return false;
        *playback_left_ -= count;
        return *playback_left_ == 0;
    }
    template<class NativeStatus>
    DrainResult wait_for_drain(Deadline deadline, std::stop_token stop, NativeStatus native_status) {
        for (;;) {
            if (cancelled() || stop.stop_requested()) return {Status::Cancelled};
            if (const auto status = callback_status(); status != Status::Ok) return {status, callback_error()};
            if (auto result = native_status()) return *result;
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) return {Status::Timeout};
            std::this_thread::sleep_until(std::min(deadline, now + std::chrono::milliseconds(1)));
        }
    }
protected:
    Transfer do_read(std::span<std::byte> b,std::size_t n,Deadline d,std::stop_token st) override {
        return transfer(b.data(),nullptr,n,d,st);
    }
    Transfer do_write(std::span<const std::byte> b,std::size_t n,Deadline d,std::stop_token st) override {
        return transfer(nullptr,b.data(),n,d,st);
    }
private:
    Transfer transfer(std::byte* dst,const std::byte* src,std::size_t n,Deadline d,std::stop_token st) {
        std::stop_callback on_stop(st,[this]() noexcept { wake(); });
        std::size_t done=0;
        const auto stride=descriptor().actual.frame_bytes();
        while (done<n) {
            if (cancelled() || st.stop_requested()) return {done,Status::Cancelled,0,{}};
            auto status=callback_status();
            // Capture drains its trustworthy queued prefix before terminal.
            if (src && status!=Status::Ok) return {done,status,0,{},callback_error()};
            const auto count=dst?ring_.pop(dst+done*stride,n-done):ring_.push(src+done*stride,n-done);
            done+=count;
            if (done==n) break;
            status=callback_status();
            if (status!=Status::Ok) {
                // The fault may have been published just after pop observed an
                // older write index. Acquire the terminal first, then drain its
                // preceding complete-frame prefix before returning the fault.
                if (dst) done+=ring_.pop(dst+done*stride,n-done);
                if (dst && done==n) return {done,Status::Ok,0,{}};
                return {done,status,0,{},callback_error()};
            }
            const auto now=std::chrono::steady_clock::now();
            if (now>=d) return {done,Status::Timeout,0,{}};
            wait_for_progress(now,d);
        }
        // A capture terminal is returned on the next read after queued prefix;
        // never hide queued frames just because the producer failed later.
        return {done,src?callback_status():Status::Ok,0,{},src?callback_error():0};
    }
    // Wakes a transfer waiting for data, space, a fault or cancellation.
    // Callback-safe: one atomic exchange, and at most one non-blocking
    // sem_post while no earlier wake is pending (so the count stays <= 1).
    void wake() noexcept {
#if defined(S7_AUDIO_WAKE_SEMAPHORE)
        if (!wake_pending_.exchange(true,std::memory_order_acq_rel)) wake_.release();
#endif
    }
    void wait_for_progress(std::chrono::steady_clock::time_point now,Deadline d) {
#if defined(S7_AUDIO_WAKE_SEMAPHORE)
        // Bounded even if a wake were missed: deadlines and cancellation are
        // also rechecked at least every 50 ms.
        // Re-arm only after consuming the release: clearing the flag on a
        // timeout could let a second release exceed the semaphore's maximum.
        // The exchange also acquires every ring update made before a wake
        // that found the flag already set.
        if (wake_.try_acquire_until(std::min<Deadline>(d,now+std::chrono::milliseconds(50))))
            wake_pending_.exchange(false,std::memory_order_acq_rel);
#else
        static_cast<void>(now); static_cast<void>(d);
        std::this_thread::sleep_for(std::chrono::microseconds(200));
#endif
    }
    std::optional<std::uint64_t> playback_left_; // Owned by the callback after start.
    const std::size_t refill_frames_;
    Ring ring_;
#if defined(S7_AUDIO_WAKE_SEMAPHORE)
    std::binary_semaphore wake_{0};
    std::atomic<bool> wake_pending_{false};
#endif
    bool refilling_{}; // Only the playback callback changes this state.
    std::atomic<std::uint64_t> fault_{}; // Status and native code published together.
    std::atomic<std::uint64_t> emergency_{};
};

inline void validate_audio(const Request& r) {
    r.validate();
    if (r.type!=SignalType::F32 && r.type!=SignalType::I16 && r.type!=SignalType::I32)
        throw std::invalid_argument("audio supports F32, I16 and I32 application PCM");
    // v1 contiguous audio positions, explicitly named, no silent channel map.
    for (std::size_t i=0;i<r.channels.size();++i) if (r.channels[i]!=std::to_string(i))
        throw std::invalid_argument("audio v1 channels must be ordered contiguous IDs starting at 0");
    if (r.rate.denominator!=1 || r.rate.numerator>768000) throw std::invalid_argument("audio requires an integer nominal rate <= 768000");
}
inline Descriptor audio_descriptor(const Request& r) {
    Descriptor d; d.actual=r;
    if (r.direction==Direction::Playback) d.startup_prefill_frames=r.queue_frames;
    d.amplitude=r.type==SignalType::F32?"normalized application PCM, nominal [-1,1]":"signed full-scale application PCM";
    if (r.backend=="pipewire") d.backend_details["target_selection"]=r.device=="default"?
        "PipeWire policy-selected; physical target identity unobserved":"explicit PipeWire node/object selector; physical identity unverified";
    if (r.backend=="pipewire" || r.backend=="portaudio")
        d.backend_details[std::string(hardware::realtime::device_detail_key)]="device";
    // Neither API proves physical converter format, rate or identity here.
    return d;
}
} // namespace s7::audio::detail
