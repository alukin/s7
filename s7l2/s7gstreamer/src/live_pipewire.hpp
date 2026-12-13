// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#pragma once

#include <string>
#include <string_view>

namespace s7gst {

struct LiveTargets {
    std::string capture_node, playback_node, clock;
};

// Same-clock evidence for a pipewiresrc/pipewiresink pair, taken from the
// PipeWire registry before any stream exists: `device` (a device or one of
// its nodes, by name, serial or id) must have exactly one capture and one
// playback node, the elements' target-object values must name those nodes
// (by node.name or object.serial), and both nodes must report one clock.name,
// so PipeWire links them without an adaptive resampler. Throws
// std::invalid_argument on a mismatch, std::runtime_error when PipeWire is
// unreachable.
LiveTargets resolve_live_targets(std::string_view device, std::string_view capture_target,
                                 std::string_view playback_target);

} // namespace s7gst
