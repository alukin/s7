// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
//
// Registry queries are shared with the native PipeWire duplex session
// (s7audio/src/pipewire_targets.cpp and pipewire_select.cpp, compiled into
// this module with hidden visibility).
#include "live_pipewire.hpp"
#include <s7/audio_pipewire.hpp>

#include <pipewire/pipewire.h>

#include <algorithm>
#include <mutex>
#include <stdexcept>

namespace s7::audio {
void initialize_pipewire() {
    static std::once_flag once;
    std::call_once(once, [] { pw_init(nullptr, nullptr); });
}
} // namespace s7::audio

namespace s7gst {
namespace detail = s7::audio::detail;

LiveTargets resolve_live_targets(std::string_view device, std::string_view capture_target,
                                 std::string_view playback_target) {
    if (device.empty() || device == "default")
        throw std::invalid_argument("GStreamer live duplex requires one explicit PipeWire device in the request");
    const auto objects = detail::pipewire_registry_snapshot();
    const auto targets = detail::select_duplex_targets(objects, device);
    const auto names = [&](std::uint32_t id, std::string_view target) {
        const auto o = std::ranges::find_if(objects, [&](const detail::RegistryObject& r) { return !r.device && r.id == id; });
        return o != objects.end() && !target.empty() && (o->name == target || o->serial == target);
    };
    if (!names(targets.capture_id, capture_target))
        throw std::invalid_argument("pipewiresrc target-object must name the capture node " + targets.capture_node +
                                    " of " + std::string(device));
    if (!names(targets.playback_id, playback_target))
        throw std::invalid_argument("pipewiresink target-object must name the playback node " +
                                    targets.playback_node + " of " + std::string(device));
    const auto clocks = detail::pipewire_clock_names({targets.capture_id, targets.playback_id});
    detail::require_shared_clock(clocks.at(0), clocks.at(1));
    return {targets.capture_node, targets.playback_node, clocks.at(0)};
}

} // namespace s7gst
