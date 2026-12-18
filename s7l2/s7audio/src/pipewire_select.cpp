// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
//
// PipeWire duplex target selection, free of libpipewire calls: shared by the
// native duplex session and the GStreamer provider's live duplex profile.
#include <s7/audio_pipewire.hpp>

#include <optional>
#include <stdexcept>
#include <string>

namespace s7::audio::detail {

DuplexTargets select_duplex_targets(const std::vector<RegistryObject>& objects, std::string_view selector) {
    const auto matches = [&](const RegistryObject& o) {
        return o.name == selector || o.serial == selector || std::to_string(o.id) == selector;
    };
    // A device selector, or the selector of one of its nodes (as listed for
    // AudioSource); either names the same capture/playback node pair.
    std::optional<std::string> device_id;
    for (const bool device : {true, false}) {
        for (const auto& o : objects)
            if (!o.profiler && o.device == device && matches(o)) {
                const auto id = device ? std::to_string(o.id) : o.device_id;
                if (device_id || id.empty())
                    throw std::invalid_argument("PipeWire duplex selector is ambiguous or names no device: " +
                                                std::string(selector));
                device_id = id;
            }
        if (device_id) break;
    }
    if (!device_id)
        throw std::invalid_argument("PipeWire duplex device or node not found: " + std::string(selector));
    DuplexTargets result{*device_id, {}, {}};
    for (const auto& o : objects) {
        if (o.device || o.device_id != result.device_id) continue;
        std::string* slot = o.media_class == "Audio/Source" ? &result.capture_node
                            : o.media_class == "Audio/Sink" ? &result.playback_node
                                                            : nullptr;
        if (!slot) continue;
        if (!slot->empty() || o.name.empty())
            throw std::invalid_argument("PipeWire duplex device must have exactly one named capture and one named playback node");
        *slot = o.name;
        (slot == &result.capture_node ? result.capture_id : result.playback_id) = o.id;
    }
    if (result.capture_node.empty() || result.playback_node.empty())
        throw std::invalid_argument("PipeWire duplex device must have exactly one capture and one playback node: " +
                                    std::string(selector));
    return result;
}

void require_shared_clock(const std::string& capture, const std::string& playback) {
    if (capture.empty() || capture != playback)
        throw std::invalid_argument(
            "PipeWire duplex capture and playback nodes use different clocks (" + (capture.empty() ? "?" : capture) +
            ", " + (playback.empty() ? "?" : playback) +
            "), so PipeWire would adaptively resample one side; select the card's Pro Audio profile or give both "
            "nodes one clock.name");
}

} // namespace s7::audio::detail
