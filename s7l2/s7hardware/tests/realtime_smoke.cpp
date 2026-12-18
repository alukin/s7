// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
// Real-time requests on the host this runs on. Where nothing can be granted
// (no RealtimeKit, no RLIMIT_RTPRIO) the checks reduce to "refused with a
// reason, thread unchanged"; where it can, they check the policy the kernel
// reports, the restore, and the SIGXCPU safety net.
#include <s7/realtime.hpp>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#if defined(__linux__)
#include <sched.h>
#include <sys/resource.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

namespace rt = s7::hardware::realtime;
namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
}
void set_variable(const char* name, const char* value) {
#if defined(_WIN32)
    _putenv_s(name, value ? value : "");
#else
    if (value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}
#if defined(__linux__)
int policy_of(std::uint64_t tid) { return sched_getscheduler(static_cast<pid_t>(tid)) & ~SCHED_RESET_ON_FORK; }
bool realtime_policy(int p) { return p == SCHED_FIFO || p == SCHED_RR; }
#endif
} // namespace

int main() {
    // Disabled by the environment: nothing is asked, nothing changes.
    set_variable("S7_REALTIME", "off");
    check(rt::promote(rt::current_thread_id(), rt::Role::DeviceIo).method == rt::Method::Disabled, "S7_REALTIME=off disables");
    {
        rt::Promoter off(rt::Role::DeviceIo, "disabled promoter");
        off.note_current_thread();
        check(off.wait_for_result(10).method == rt::Method::None, "a disabled promoter runs no helper");
    }
    set_variable("S7_REALTIME", nullptr);
    check(rt::requested_priority(rt::Role::DeviceIo) > rt::requested_priority(rt::Role::RunOwner),
          "device I/O threads rank above the run owner");

#if defined(__linux__)
    const auto self = rt::current_thread_id();
    check(policy_of(self) == SCHED_OTHER, "test starts at normal scheduling");
    rt::Method granted_by = rt::Method::None;
    {
        rt::ThreadScope scope(rt::Role::RunOwner, "test owner thread");
        const auto& r = scope.result();
        granted_by = r.method;
        if (r.granted()) {
            check(realtime_policy(policy_of(self)), "a grant shows as a real-time policy");
            sched_param p{};
            sched_getparam(0, &p);
            check(p.sched_priority == r.priority && r.priority >= 1 && r.priority <= rt::requested_priority(rt::Role::RunOwner),
                  "the granted priority is the reported one, within the request");
            check(rt::promote(self, rt::Role::DeviceIo).method == rt::Method::AlreadyRealtime,
                  "a real-time thread is left as it is");
        } else {
            check(!r.detail.empty(), "a refusal says why");
            check(policy_of(self) == SCHED_OTHER, "a refusal leaves the thread unchanged");
        }
    }
    if (policy_of(self) != SCHED_OTHER) std::fprintf(stderr, "policy after scope: %d\n", policy_of(self));
    check(policy_of(self) == SCHED_OTHER, "the scope restores normal scheduling");

    // A backend thread notes itself; the helper promotes it from outside.
    {
        rt::Promoter promoter(rt::Role::DeviceIo, "test callback thread");
        std::uint64_t tid = 0;
        int policy = -1;
        std::thread callback([&] {
            tid = rt::current_thread_id();
            promoter.note_current_thread();
            promoter.note_current_thread(); // Later calls do nothing.
            const auto r = promoter.wait_for_result(3000);
            const auto repeated = promoter.wait_for_result(3000);
            check(repeated.method == r.method && repeated.priority == r.priority && repeated.detail == r.detail,
                  "completion can be read repeatedly");
            policy = policy_of(tid);
            check(r.granted() ? realtime_policy(policy) : policy == SCHED_OTHER, "the promoter's result matches the thread");
            check(r.granted() == (granted_by != rt::Method::None && granted_by != rt::Method::Disabled),
                  "the promoter gets what the scope got");
        });
        callback.join();
    }
    std::thread([] {
        rt::Promoter promoter(rt::Role::DeviceIo, "callback thread stopped immediately");
        promoter.note_current_thread();
    }).join();

    // The safety net: a RealtimeKit-promoted thread that stops blocking gets
    // SIGXCPU at the soft RLIMIT_RTTIME and drops to normal scheduling
    // instead of being killed at the hard limit.
    if (granted_by == rt::Method::RealtimeKit || granted_by == rt::Method::Portal) {
        rlimit rl{};
        getrlimit(RLIMIT_RTTIME, &rl);
        check(rl.rlim_max != RLIM_INFINITY && rl.rlim_cur <= rl.rlim_max / 2, "RLIMIT_RTTIME soft is at most half the hard");
        int after = -1;
        std::thread spinner([&] {
            rt::ThreadScope scope(rt::Role::DeviceIo, "test spinning thread");
            const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(rl.rlim_cur) +
                               std::chrono::milliseconds(60);
            while (std::chrono::steady_clock::now() < until) {}
            after = policy_of(rt::current_thread_id());
        });
        spinner.join();
        check(rt::revoked(), "SIGXCPU revoked the promotion");
        if (after != SCHED_OTHER) std::fprintf(stderr, "policy after SIGXCPU: %d\n", after);
        check(after == SCHED_OTHER, "the spinning thread runs at normal scheduling after SIGXCPU");
    } else {
        std::printf("skip: SIGXCPU safety net needs a RealtimeKit grant (got %s)\n", rt::to_string(granted_by));
    }
    std::printf("realtime on this host: %s\n", rt::to_string(granted_by));
#elif defined(_WIN32)
    {
        rt::ThreadScope scope(rt::Role::DeviceIo, "test device thread");
        const auto& r = scope.result();
        check(r.method == rt::Method::Mmcss || r.method == rt::Method::ThreadPriority || !r.detail.empty(),
              "Windows grants MMCSS or a thread priority, or says why not");
        std::printf("realtime on this host: %s\n", rt::to_string(r.method));
    }
    check(GetThreadPriority(GetCurrentThread()) == THREAD_PRIORITY_NORMAL, "the scope restores the thread priority");
    std::uint64_t other_id = 0;
    std::thread other([&] { other_id = rt::current_thread_id(); });
    other.join();
    const auto foreign = rt::promote(other_id, rt::Role::DeviceIo);
    check(!foreign.granted() && !foreign.detail.empty(), "Windows refuses to promote another thread");
#endif
    if (failures) return 1;
    std::puts("realtime smoke ok");
    return 0;
}
