// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// GS-X: a blocking call left at its deadline or on cancellation
// (call_with_deadline), including one that ignores every wake.
#include "gst_common.hpp"

#include <atomic>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace s7gst;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {
void require(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error("check failed: " + what);
}
const auto never = [] { return false; };
const auto unexpected = [](int) { throw std::runtime_error("a call that returned was abandoned"); };

// Blocks until released; the state outlives an abandoned call.
struct Gate {
    std::atomic<bool> open{}, after{};
    std::atomic<int> after_result{};
    int wait() const {
        while (!open.load()) std::this_thread::sleep_for(1ms);
        return 5;
    }
};
} // namespace

int main() try {
    auto outcome = call_with_deadline([] { return 7; }, Clock::now() + 5s, never, [] {}, 50ms, unexpected);
    require(outcome.end == CallEnd::Returned && !outcome.abandoned && outcome.result == 7, "a prompt call returns");

    {   // At the deadline the owner wakes the call and waits for it.
        Gate gate;
        int wakes = 0;
        const auto begin = Clock::now();
        outcome = call_with_deadline([&] { return gate.wait(); }, begin + 100ms, never,
                                     [&] { ++wakes; gate.open = true; }, 2s, unexpected);
        require(outcome.end == CallEnd::TimedOut && !outcome.abandoned && outcome.result == 5 && wakes >= 1,
                "a woken call times out without being abandoned");
        require(Clock::now() - begin >= 100ms && Clock::now() - begin < 1s, "the deadline is honoured");
    }
    {   // Cancellation, polled by the owner, ends the wait before any deadline.
        Gate gate;
        std::atomic<bool> cancelled{};
        std::jthread canceller([&] { std::this_thread::sleep_for(100ms); cancelled = true; });
        const auto begin = Clock::now();
        outcome = call_with_deadline([&] { return gate.wait(); }, Clock::time_point::max(), [&] { return cancelled.load(); },
                                     [&] { gate.open = true; }, 2s, unexpected);
        require(outcome.end == CallEnd::Cancelled && !outcome.abandoned, "cancellation ends the wait");
        require(Clock::now() - begin < 1s, "cancellation is prompt");
    }
    if (calls_can_be_abandoned) {
        // A call that ignores wakes is left on its thread after the grace period;
        // the abandon action runs there once the call returns.
        auto gate = std::make_shared<Gate>();
        const auto begin = Clock::now();
        outcome = call_with_deadline([gate] { return gate->wait(); }, begin + 50ms, never, [] {}, 100ms,
                                     [gate](int result) { gate->after_result = result; gate->after = true; });
        require(outcome.end == CallEnd::TimedOut && outcome.abandoned, "an unresponsive call is abandoned");
        require(Clock::now() - begin >= 150ms && Clock::now() - begin < 1s, "abandoning waits for the grace period only");
        require(!gate->after, "the abandon action waits for the call to return");
        gate->open = true;
        for (const auto give_up = Clock::now() + 5s; !gate->after && Clock::now() < give_up;)
            std::this_thread::sleep_for(1ms);
        require(gate->after && gate->after_result == 5, "the abandon action runs with the call's result");
    }
    std::cout << "GStreamer blocking-call checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
