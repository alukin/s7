// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace s7::audio::detail {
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
} // namespace s7::audio::detail
