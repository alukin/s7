// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include <semaphore>
#include <string>
#include <string_view>
#include <thread>

// Real-time scheduling for threads that move data to or from a device.
//
// Only hardware work asks for it: the owner thread of a hardware run whose
// provider marks a stream as device I/O, and backend threads that carry device
// data (PortAudio callbacks, GStreamer streaming threads of live pipelines).
// Offline graphs never ask.
//
// Linux: SCHED_FIFO directly when RLIMIT_RTPRIO or CAP_SYS_NICE allows it,
// else RealtimeKit on the system bus, else the desktop portal (Flatpak). The
// D-Bus library is loaded at run time, so it is not a build dependency. A
// RealtimeKit grant needs RLIMIT_RTTIME; when this code sets that limit it
// also installs a SIGXCPU handler that drops every thread it promoted back to
// normal scheduling, so a thread that stops blocking loses its priority
// instead of the process being killed.
// Windows: MMCSS "Pro Audio" for the calling thread, else a raised thread
// priority. Other platforms: not supported; the run continues.
//
// A refusal is never an error: the run continues at normal priority and the
// refusal is reported once. S7_REALTIME=off disables all requests.
namespace s7::hardware::realtime {

enum class Role { DeviceIo, RunOwner };
enum class Method { None, Disabled, AlreadyRealtime, SchedFifo, RealtimeKit, Portal, Mmcss, ThreadPriority };
const char* to_string(Method) noexcept;

struct Result {
    Method method{Method::None};
    int priority{};             // SCHED_FIFO priority on Linux, 0 elsewhere
    std::string detail;         // why nothing was granted, or what was
    std::intptr_t token{};      // Windows: MMCSS handle or previous priority
    bool granted() const noexcept {
        return method == Method::SchedFifo || method == Method::RealtimeKit || method == Method::Portal ||
               method == Method::Mmcss || method == Method::ThreadPriority;
    }
};

// Stream descriptors of providers that drive a real device carry this
// backend detail with the value "device". A hardware run promotes its owner
// thread only then, so fake and file-backed providers never ask.
inline constexpr std::string_view device_detail_key = "s7.realtime";

std::uint64_t current_thread_id() noexcept;
// SCHED_FIFO priority asked for a role before clamping to what is allowed.
// Both stay below the PipeWire and JACK servers' own threads.
int requested_priority(Role) noexcept;
bool disabled_by_environment() noexcept;

// Blocking: may make a D-Bus call. Never call it from an audio callback.
// Linux promotes any thread of this process; Windows only the calling thread.
// A thread that already runs a real-time policy is left as it is.
Result promote(std::uint64_t thread_id, Role);
// Undoes what promote() granted. Lowering a priority needs no privilege.
void restore(std::uint64_t thread_id, const Result&) noexcept;
// True once the SIGXCPU handler has dropped promoted threads.
bool revoked() noexcept;
// One line on stderr: what a thread was granted or why not.
void report(std::string_view label, const Result&);

// Promotes the calling thread for the scope's lifetime and reports the result.
class ThreadScope {
public:
    ThreadScope(Role, std::string label);
    ~ThreadScope();
    ThreadScope(const ThreadScope&) = delete;
    ThreadScope& operator=(const ThreadScope&) = delete;
    const Result& result() const noexcept { return result_; }
private:
    std::uint64_t thread_{};
    std::string label_;
    Result result_;
};

// Promotes a thread S7 does not own, such as a backend callback thread, from a
// helper thread. note_current_thread() costs one gettid and one semaphore
// release the first time and one atomic load after that; call it from the
// callback. Windows backends set their own thread priorities, so there it does
// nothing.
class Promoter {
public:
    Promoter(Role, std::string label);
    ~Promoter();
    Promoter(const Promoter&) = delete;
    Promoter& operator=(const Promoter&) = delete;
    void note_current_thread() noexcept;
    // For tests: the result once the helper has run, else Method::None.
    Result wait_for_result(std::uint32_t timeout_ms);
private:
    void work();
    Role role_;
    std::string label_;
    bool enabled_{};
    std::atomic<bool> wake_requested_{false}, stopping_{false};
    std::atomic<std::uint64_t> thread_{0};
    std::binary_semaphore wake_{0}, finished_{0};
    Result result_;
    std::thread helper_;
};

} // namespace s7::hardware::realtime
