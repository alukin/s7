// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <s7/realtime.hpp>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <type_traits>
#include <utility>
#if defined(__linux__)
#include <cerrno>
#include <csignal>
#include <dlfcn.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(_WIN32)
#include <windows.h>
#include <avrt.h>
#endif

namespace s7::hardware::realtime {

const char* to_string(Method m) noexcept {
    switch (m) {
    case Method::None: return "none";
    case Method::Disabled: return "disabled";
    case Method::AlreadyRealtime: return "already real-time";
    case Method::SchedFifo: return "SCHED_FIFO";
    case Method::RealtimeKit: return "RealtimeKit";
    case Method::Portal: return "realtime portal";
    case Method::Mmcss: return "MMCSS Pro Audio";
    case Method::ThreadPriority: return "thread priority";
    }
    return "unknown";
}

int requested_priority(Role role) noexcept { return role == Role::DeviceIo ? 18 : 15; }

bool disabled_by_environment() noexcept {
    const char* v = std::getenv("S7_REALTIME");
    if (!v) return false;
    const std::string_view s(v);
    return s == "off" || s == "0" || s == "no" || s == "false";
}

void report(std::string_view label, const Result& r) {
    if (r.method == Method::Disabled || r.method == Method::AlreadyRealtime) return;
    if (r.granted())
        std::fprintf(stderr, "s7 realtime: %.*s: %s%s%s\n", static_cast<int>(label.size()), label.data(),
                     to_string(r.method), r.priority ? " priority " : "",
                     r.priority ? std::to_string(r.priority).c_str() : "");
    else
        std::fprintf(stderr, "s7 realtime: %.*s: not granted (%s); running at normal priority\n",
                     static_cast<int>(label.size()), label.data(), r.detail.c_str());
}

#if defined(__linux__)
namespace {

// Threads this file promoted, for the SIGXCPU handler. Lock-free slots.
constexpr std::size_t slot_count = 64;
std::atomic<long> promoted[slot_count];
std::atomic<bool> revoked_flag{false};

void remember(long tid) noexcept {
    for (auto& s : promoted) {
        long empty = 0;
        if (s.compare_exchange_strong(empty, tid)) return;
    }
}
void forget(long tid) noexcept {
    for (auto& s : promoted) {
        long expected = tid;
        s.compare_exchange_strong(expected, 0);
    }
}

extern "C" void on_sigxcpu(int) {
    const int saved = errno;
    for (auto& s : promoted) {
        if (const long tid = s.load(std::memory_order_relaxed)) {
            sched_param p{};
            syscall(SYS_sched_setscheduler, tid, SCHED_OTHER | SCHED_RESET_ON_FORK, &p);
        }
    }
    revoked_flag.store(true, std::memory_order_relaxed);
    errno = saved;
}

// RealtimeKit needs RLIMIT_RTTIME no larger than its RTTimeUSecMax. The soft
// limit is at most half the hard one: SIGXCPU then drops our threads before
// the hard limit's SIGKILL (with equal limits the kernel sends SIGKILL first).
bool limit_rttime(std::int64_t max_us, std::string& why) {
    rlimit rl{};
    if (getrlimit(RLIMIT_RTTIME, &rl) != 0) { why = "getrlimit RLIMIT_RTTIME failed"; return false; }
    rlimit want = rl;
    if (want.rlim_max == RLIM_INFINITY || want.rlim_max > static_cast<rlim_t>(max_us))
        want.rlim_max = static_cast<rlim_t>(max_us);
    if (want.rlim_cur == RLIM_INFINITY || want.rlim_cur > want.rlim_max / 2) want.rlim_cur = want.rlim_max / 2;
    if ((want.rlim_cur != rl.rlim_cur || want.rlim_max != rl.rlim_max) && setrlimit(RLIMIT_RTTIME, &want) != 0) {
        why = "setrlimit RLIMIT_RTTIME failed";
        return false;
    }
    static std::once_flag handler;
    std::call_once(handler, [] {
        struct sigaction old{};
        if (sigaction(SIGXCPU, nullptr, &old) == 0 && old.sa_handler == SIG_DFL &&
            !(old.sa_flags & SA_SIGINFO)) {
            struct sigaction act{};
            act.sa_handler = on_sigxcpu;
            sigemptyset(&act.sa_mask);
            act.sa_flags = SA_RESTART;
            sigaction(SIGXCPU, &act, nullptr);
        }
    });
    return true;
}

// The few libdbus-1 calls needed, loaded at run time.
struct DBusError {
    const char* name;
    const char* message;
    unsigned dummy1 : 1, dummy2 : 1, dummy3 : 1, dummy4 : 1, dummy5 : 1;
    void* padding1;
};
// Larger than libdbus's DBusMessageIter; libdbus writes only its own size.
struct alignas(void*) DBusMessageIter { unsigned char storage[128]; };
using Conn = void;
using Msg = void;

struct DBus {
    void (*error_init)(DBusError*);
    void (*error_free)(DBusError*);
    unsigned (*error_is_set)(const DBusError*);
    Conn* (*bus_get_private)(int, DBusError*);
    void (*set_exit_on_disconnect)(Conn*, unsigned);
    void (*connection_close)(Conn*);
    void (*connection_unref)(Conn*);
    Msg* (*message_new_method_call)(const char*, const char*, const char*, const char*);
    unsigned (*message_append_args)(Msg*, int, ...);
    Msg* (*send_with_reply_and_block)(Conn*, Msg*, int, DBusError*);
    void (*message_unref)(Msg*);
    unsigned (*iter_init)(Msg*, DBusMessageIter*);
    int (*iter_get_arg_type)(DBusMessageIter*);
    void (*iter_recurse)(DBusMessageIter*, DBusMessageIter*);
    void (*iter_get_basic)(DBusMessageIter*, void*);
    bool loaded{};
};

const DBus& dbus() {
    static DBus d = [] {
        DBus x{};
        void* lib = dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return x;
        bool ok = true;
        auto load = [&](auto& fn, const char* name) {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(lib, name));
            ok = ok && fn;
        };
        load(x.error_init, "dbus_error_init");
        load(x.error_free, "dbus_error_free");
        load(x.error_is_set, "dbus_error_is_set");
        load(x.bus_get_private, "dbus_bus_get_private");
        load(x.set_exit_on_disconnect, "dbus_connection_set_exit_on_disconnect");
        load(x.connection_close, "dbus_connection_close");
        load(x.connection_unref, "dbus_connection_unref");
        load(x.message_new_method_call, "dbus_message_new_method_call");
        load(x.message_append_args, "dbus_message_append_args");
        load(x.send_with_reply_and_block, "dbus_connection_send_with_reply_and_block");
        load(x.message_unref, "dbus_message_unref");
        load(x.iter_init, "dbus_message_iter_init");
        load(x.iter_get_arg_type, "dbus_message_iter_get_arg_type");
        load(x.iter_recurse, "dbus_message_iter_recurse");
        load(x.iter_get_basic, "dbus_message_iter_get_basic");
        x.loaded = ok;
        return x;
    }();
    return d;
}

constexpr int bus_session = 0, bus_system = 1;
constexpr int type_invalid = 0, type_int32 = 'i', type_uint32 = 'u', type_int64 = 'x', type_uint64 = 't',
              type_string = 's', type_variant = 'v';
constexpr int call_timeout_ms = 1000;

struct Service { int bus; const char* name; const char* path; const char* interface; Method method; };
constexpr Service rtkit{bus_system, "org.freedesktop.RealtimeKit1", "/org/freedesktop/RealtimeKit1",
                        "org.freedesktop.RealtimeKit1", Method::RealtimeKit};
constexpr Service portal{bus_session, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                         "org.freedesktop.portal.Realtime", Method::Portal};

class Connection {
public:
    Connection(const DBus& d, int bus, std::string& why) : d_(d) {
        DBusError e; d_.error_init(&e);
        conn_ = d_.bus_get_private(bus, &e);
        if (d_.error_is_set(&e)) { why = e.message ? e.message : "D-Bus connection failed"; d_.error_free(&e); }
        if (conn_) d_.set_exit_on_disconnect(conn_, 0);
    }
    ~Connection() { if (conn_) { d_.connection_close(conn_); d_.connection_unref(conn_); } }
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;
    explicit operator bool() const noexcept { return conn_ != nullptr; }
    Msg* call(Msg* m, std::string& why) {
        DBusError e; d_.error_init(&e);
        Msg* reply = d_.send_with_reply_and_block(conn_, m, call_timeout_ms, &e);
        if (d_.error_is_set(&e)) { why = e.message ? e.message : "D-Bus call failed"; d_.error_free(&e); }
        return reply;
    }
private:
    const DBus& d_;
    Conn* conn_{};
};

bool get_property(const DBus& d, Connection& c, const Service& s, const char* name, std::int64_t& out,
                  std::string& why) {
    Msg* m = d.message_new_method_call(s.name, s.path, "org.freedesktop.DBus.Properties", "Get");
    if (!m) { why = "out of memory"; return false; }
    const char* iface = s.interface;
    d.message_append_args(m, type_string, &iface, type_string, &name, type_invalid);
    Msg* reply = c.call(m, why);
    d.message_unref(m);
    if (!reply) return false;
    bool ok = false;
    DBusMessageIter it{}, v{};
    if (d.iter_init(reply, &it) && d.iter_get_arg_type(&it) == type_variant) {
        d.iter_recurse(&it, &v);
        const int t = d.iter_get_arg_type(&v);
        if (t == type_int32) { std::int32_t x{}; d.iter_get_basic(&v, &x); out = x; ok = true; }
        else if (t == type_int64) { std::int64_t x{}; d.iter_get_basic(&v, &x); out = x; ok = true; }
    }
    d.message_unref(reply);
    if (!ok && why.empty()) why = std::string("unexpected ") + name + " reply";
    return ok;
}

bool make_realtime(const Service& s, long tid, int& priority, std::string& why) {
    const DBus& d = dbus();
    if (!d.loaded) { why = "libdbus-1.so.3 is not available"; return false; }
    Connection c(d, s.bus, why);
    if (!c) return false;
    std::int64_t max_priority = 0, max_rttime = 0;
    if (!get_property(d, c, s, "MaxRealtimePriority", max_priority, why)) return false;
    if (!get_property(d, c, s, "RTTimeUSecMax", max_rttime, why)) return false;
    if (max_priority < 1 || max_rttime < 1) { why = s.name + std::string(" grants no real-time priority"); return false; }
    if (!limit_rttime(max_rttime, why)) return false;
    priority = static_cast<int>(std::min<std::int64_t>(priority, max_priority));
    Msg* m = d.message_new_method_call(s.name, s.path, s.interface, "MakeThreadRealtimeWithPID");
    if (!m) { why = "out of memory"; return false; }
    const std::uint64_t pid = static_cast<std::uint64_t>(getpid()), thread = static_cast<std::uint64_t>(tid);
    const std::uint32_t prio = static_cast<std::uint32_t>(priority);
    d.message_append_args(m, type_uint64, &pid, type_uint64, &thread, type_uint32, &prio, type_invalid);
    Msg* reply = c.call(m, why);
    d.message_unref(m);
    if (!reply) return false;
    d.message_unref(reply);
    return true;
}

} // namespace

std::uint64_t current_thread_id() noexcept { return static_cast<std::uint64_t>(syscall(SYS_gettid)); }

bool revoked() noexcept { return revoked_flag.load(std::memory_order_relaxed); }

Result promote(std::uint64_t thread_id, Role role) {
    Result r;
    if (disabled_by_environment()) { r.method = Method::Disabled; return r; }
    const auto tid = static_cast<pid_t>(thread_id);
    const int policy = sched_getscheduler(tid);
    if (policy < 0) { r.detail = std::string("thread not found: ") + std::strerror(errno); return r; }
    if ((policy & ~SCHED_RESET_ON_FORK) == SCHED_FIFO || (policy & ~SCHED_RESET_ON_FORK) == SCHED_RR) {
        r.method = Method::AlreadyRealtime;
        return r;
    }
    int priority = requested_priority(role);
    rlimit rl{};
    if (getrlimit(RLIMIT_RTPRIO, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY && rl.rlim_cur > 0)
        priority = std::min(priority, static_cast<int>(rl.rlim_cur));
    sched_param p{};
    p.sched_priority = priority;
    const int fifo_error = sched_setscheduler(tid, SCHED_FIFO | SCHED_RESET_ON_FORK, &p) == 0 ? 0 : errno;
    if (!fifo_error) {
        remember(tid);
        r.method = Method::SchedFifo;
        r.priority = priority;
        return r;
    }
    std::string why_rtkit, why_portal;
    for (const Service* s : {&rtkit, &portal}) {
        int prio = requested_priority(role);
        std::string& why = s == &rtkit ? why_rtkit : why_portal;
        if (make_realtime(*s, tid, prio, why)) {
            remember(tid);
            r.method = s->method;
            r.priority = prio;
            return r;
        }
    }
    r.detail = "SCHED_FIFO: " + std::string(std::strerror(fifo_error)) + "; RealtimeKit: " + why_rtkit +
               "; portal: " + why_portal;
    return r;
}

void restore(std::uint64_t thread_id, const Result& r) noexcept {
    if (!r.granted()) return;
    const auto tid = static_cast<pid_t>(thread_id);
    forget(tid);
    // Unprivileged threads may not clear SCHED_RESET_ON_FORK, which every
    // grant here sets; keeping it lets the drop to normal scheduling succeed.
    sched_param p{};
    sched_setscheduler(tid, SCHED_OTHER | SCHED_RESET_ON_FORK, &p);
}

#elif defined(_WIN32)

std::uint64_t current_thread_id() noexcept { return GetCurrentThreadId(); }
bool revoked() noexcept { return false; }

Result promote(std::uint64_t thread_id, Role role) {
    Result r;
    if (disabled_by_environment()) { r.method = Method::Disabled; return r; }
    if (thread_id != GetCurrentThreadId()) { r.detail = "Windows promotes only the calling thread"; return r; }
    DWORD task = 0;
    if (HANDLE h = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task)) {
        AvSetMmThreadPriority(h, role == Role::DeviceIo ? AVRT_PRIORITY_HIGH : AVRT_PRIORITY_NORMAL);
        r.method = Method::Mmcss;
        r.token = reinterpret_cast<std::intptr_t>(h);
        return r;
    }
    const int old = GetThreadPriority(GetCurrentThread());
    if (SetThreadPriority(GetCurrentThread(),
                          role == Role::DeviceIo ? THREAD_PRIORITY_TIME_CRITICAL : THREAD_PRIORITY_HIGHEST)) {
        r.method = Method::ThreadPriority;
        r.token = old;
        return r;
    }
    r.detail = "MMCSS and SetThreadPriority refused (error " + std::to_string(GetLastError()) + ")";
    return r;
}

void restore(std::uint64_t thread_id, const Result& r) noexcept {
    if (thread_id != GetCurrentThreadId()) return;
    if (r.method == Method::Mmcss) AvRevertMmThreadCharacteristics(reinterpret_cast<HANDLE>(r.token));
    else if (r.method == Method::ThreadPriority) SetThreadPriority(GetCurrentThread(), static_cast<int>(r.token));
}

#else

std::uint64_t current_thread_id() noexcept { return 0; }
bool revoked() noexcept { return false; }
Result promote(std::uint64_t, Role) {
    Result r;
    if (disabled_by_environment()) r.method = Method::Disabled;
    else r.detail = "not supported on this platform";
    return r;
}
void restore(std::uint64_t, const Result&) noexcept {}

#endif

ThreadScope::ThreadScope(Role role, std::string label)
    : thread_(current_thread_id()), label_(std::move(label)), result_(promote(thread_, role)) {
    report(label_, result_);
}

ThreadScope::~ThreadScope() {
    restore(thread_, result_);
    if (result_.granted() && revoked())
        std::fprintf(stderr, "s7 realtime: %s: priority was dropped after a thread ran too long without "
                             "blocking (SIGXCPU)\n", label_.c_str());
}

Promoter::Promoter(Role role, std::string label) : role_(role), label_(std::move(label)) {
#if defined(__linux__)
    enabled_ = !disabled_by_environment();
    if (enabled_) helper_ = std::thread([this] { work(); });
#endif
}

Promoter::~Promoter() {
    stopping_.store(true, std::memory_order_release);
    if (helper_.joinable()) {
        // The first callback or teardown wakes the one-shot helper.
        if (!wake_requested_.exchange(true, std::memory_order_relaxed)) wake_.release();
        helper_.join();
    }
#if defined(__linux__)
    // The backend thread ends with its stream; its id may be reused later.
    if (result_.granted()) forget(static_cast<long>(thread_.load(std::memory_order_acquire)));
#endif
}

void Promoter::note_current_thread() noexcept {
#if defined(__linux__)
    if (!enabled_ || wake_requested_.load(std::memory_order_relaxed)) return;
    if (wake_requested_.exchange(true, std::memory_order_relaxed)) return;
    thread_.store(current_thread_id(), std::memory_order_release);
    wake_.release();
#endif
}

void Promoter::work() {
    wake_.acquire();
    if (!stopping_.load(std::memory_order_acquire)) {
        if (const auto tid = thread_.load(std::memory_order_acquire)) {
            result_ = promote(tid, role_);
            report(label_, result_);
        }
    }
    finished_.release();
}

Result Promoter::wait_for_result(std::uint32_t timeout_ms) {
    if (!enabled_ || !finished_.try_acquire_for(std::chrono::milliseconds(timeout_ms))) return {};
    // Leave the completion token available for subsequent readers.
    finished_.release();
    return result_;
}

} // namespace s7::hardware::realtime
