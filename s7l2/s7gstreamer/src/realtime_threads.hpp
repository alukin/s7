// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include <gst/gst.h>
#include <memory>
#include <string>

namespace s7gst {

// Real-time priority for the threads of a pipeline that moves device data.
// GStreamer posts stream-status ENTER and LEAVE from each streaming thread
// itself; a bus sync handler promotes the thread on ENTER and restores it on
// LEAVE. GStreamer's PipeWire elements move buffers on their own PipeWire
// loop thread, which GStreamer does not announce: promote_pipewire_threads()
// finds it by name once the pipeline runs. Refusals are reported and the
// pipeline keeps running at normal priority (s7/realtime.hpp).
class StreamingPriority {
public:
    StreamingPriority(GstElement* pipeline, std::string label);
    ~StreamingPriority();
    StreamingPriority(const StreamingPriority&) = delete;
    StreamingPriority& operator=(const StreamingPriority&) = delete;
    // Blocking (may make a D-Bus call); call it from the owner thread after
    // the pipeline starts. Linux only; elsewhere it does nothing.
    void promote_pipewire_threads();
    struct State;
private:
    std::shared_ptr<State> state_;
    GstBus* bus_{};
    bool handler_{};
};

} // namespace s7gst
