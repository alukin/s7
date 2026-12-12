// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include <s7/hardware.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

struct pw_context;
struct pw_core;
struct spa_pod;

namespace s7::audio::detail {
// Finite-run control of a prepared native PipeWire duplex session.
class PipeWireDuplex {
public:
    virtual ~PipeWireDuplex() = default;
    virtual void limit(std::uint64_t frames) = 0;
    virtual hardware::DrainResult drain(hardware::Deadline, std::stop_token) = 0;
};
// A registry object relevant to duplex target selection.
struct RegistryObject {
    std::uint32_t id{};
    bool device{}; // A Device object; otherwise a Node (or the profiler).
    std::string name, serial, media_class, device_id;
    bool profiler{}; // The server's profiler (module-profiler) object.
};
// The capture and playback nodes of one PipeWire device.
struct DuplexTargets {
    std::string device_id, capture_node, playback_node;
    std::uint32_t capture_id{}, playback_id{};
};
// Selects the single Audio/Source and Audio/Sink node of the device named by
// device.name, object.serial or object id, or of the device owning the node
// so named. Throws std::invalid_argument when the selector is missing or
// ambiguous or the device lacks exactly one node of each kind.
DuplexTargets select_duplex_targets(const std::vector<RegistryObject>& objects, std::string_view device);
// Bounded registry snapshot (devices and audio nodes); creates no stream.
std::vector<RegistryObject> pipewire_registry_snapshot();
// The clock.name of each node (from its Props), "" when it has none. PipeWire
// adaptively resamples between linked nodes with different clock names.
std::vector<std::string> pipewire_clock_names(const std::vector<std::uint32_t>& nodes);
// Throws std::invalid_argument unless both nodes name one clock: the loop must
// not pass through PipeWire's adaptive resampler.
void require_shared_clock(const std::string& capture_clock, const std::string& playback_clock);
// One profiler sample: a driver cycle and the cumulative xrun counters of the
// driver and its followers, as pw-top reads them.
struct ProfileSample {
    std::uint32_t clock_id{};
    std::uint64_t position{}, duration{};
    std::vector<std::pair<std::uint32_t, std::uint32_t>> xruns; // Node id, count.
};
// Parses a profiler event; malformed objects are skipped.
std::vector<ProfileSample> parse_profile(const spa_pod* pod);
// Counts server-side xruns of watched nodes (devices and streams) within a
// run. Counters are cumulative; a rise seen in a cycle at or after the first
// capture cycle is a run fault, an earlier rise only moves the baseline.
class XrunTracker {
public:
    explicit XrunTracker(std::vector<std::uint32_t> nodes) : nodes_(std::move(nodes)) {}
    // True when the sample shows an xrun on or after capture_start.
    bool observe(const ProfileSample& sample, std::uint64_t capture_start, bool capture_started);
    // End of the latest observed cycle of a watched node's driver.
    std::uint64_t observed_end() const noexcept { return observed_end_; }

private:
    std::vector<std::uint32_t> nodes_;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> base_;
    std::uint64_t observed_end_{};
};
// A live subscription to the server profiler. Created and destroyed with the
// thread loop locked; on_profile runs on the loop thread.
class ProfilerSubscription {
public:
    virtual ~ProfilerSubscription() = default;
    virtual bool bound() const noexcept = 0;
};
// on_bound runs once the profiler object is bound.
std::unique_ptr<ProfilerSubscription> subscribe_profiler(pw_context* context, pw_core* core,
                                                         std::function<void(const spa_pod*)> on_profile,
                                                         std::function<void()> on_bound);
// Capture and playback on the two nodes of one PipeWire device (both requests
// name the device), scheduled in one node group by one driver. The session lives while either endpoint does.
hardware::DuplexStreams prepare_pipewire_duplex(const hardware::Request& capture, const hardware::Request& playback,
                                                std::weak_ptr<PipeWireDuplex>& session);
} // namespace s7::audio::detail
