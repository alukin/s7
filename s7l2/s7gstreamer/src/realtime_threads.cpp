// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "realtime_threads.hpp"
#include <s7/realtime.hpp>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string_view>

namespace s7gst {
namespace rt = s7::hardware::realtime;

struct StreamingPriority::State {
    std::string label;
    std::mutex mutex;
    std::map<std::uint64_t, rt::Result> threads; // What this pipeline was granted, by thread.
    void enter(std::uint64_t id, std::string_view what) {
        auto result = rt::promote(id, rt::Role::DeviceIo);
        rt::report(label + " " + std::string(what), result);
        std::lock_guard lock(mutex);
        if (result.granted()) threads[id] = std::move(result);
    }
    void leave(std::uint64_t id) {
        std::lock_guard lock(mutex);
        if (const auto it = threads.find(id); it != threads.end()) {
            rt::restore(id, it->second);
            threads.erase(it);
        }
    }
    ~State() {
        for (const auto& [id, result] : threads) rt::restore(id, result);
    }
};

namespace {
GstBusSyncReply on_sync(GstBus*, GstMessage* message, gpointer data) {
    if (GST_MESSAGE_TYPE(message) != GST_MESSAGE_STREAM_STATUS) return GST_BUS_PASS;
    GstStreamStatusType type{};
    GstElement* owner = nullptr;
    gst_message_parse_stream_status(message, &type, &owner);
    auto& state = **static_cast<std::shared_ptr<StreamingPriority::State>*>(data);
    const auto id = rt::current_thread_id();
    if (type == GST_STREAM_STATUS_TYPE_ENTER)
        state.enter(id, "streaming thread of " + std::string(owner ? GST_OBJECT_NAME(owner) : "pipeline"));
    else if (type == GST_STREAM_STATUS_TYPE_LEAVE)
        state.leave(id);
    return GST_BUS_PASS;
}
void free_state(gpointer data) { delete static_cast<std::shared_ptr<StreamingPriority::State>*>(data); }
} // namespace

StreamingPriority::StreamingPriority(GstElement* pipeline, std::string label)
    : state_(std::make_shared<State>()), bus_(gst_element_get_bus(pipeline)) {
    state_->label = std::move(label);
    if (!bus_ || rt::disabled_by_environment()) return;
    gst_bus_set_sync_handler(bus_, &on_sync, new std::shared_ptr<State>(state_), &free_state);
    handler_ = true;
}

StreamingPriority::~StreamingPriority() {
    if (!bus_) return;
    if (handler_) gst_bus_set_sync_handler(bus_, nullptr, nullptr, nullptr);
    gst_object_unref(bus_);
}

void StreamingPriority::promote_pipewire_threads() {
#if defined(__linux__)
    if (rt::disabled_by_environment()) return;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator("/proc/self/task", ec)) {
        std::ifstream comm(entry.path() / "comm");
        std::string name;
        if (!std::getline(comm, name) || name != "pipewire-main-l") continue; // pw_thread_loop "pipewire-main-loop"
        const auto text = entry.path().filename().string();
        std::uint64_t id = 0;
        if (std::from_chars(text.data(), text.data() + text.size(), id).ec != std::errc{}) continue;
        {
            std::lock_guard lock(state_->mutex);
            if (state_->threads.contains(id)) continue;
        }
        state_->enter(id, "PipeWire loop thread");
    }
#endif
}

} // namespace s7gst
