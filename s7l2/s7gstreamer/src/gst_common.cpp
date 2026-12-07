// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#include "gst_common.hpp"

#include <gst/app/gstappsink.h>
#include <gst/base/gstbasesrc.h>

#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <thread>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace s7gst {
namespace {
std::once_flag initialized;
std::string initialization_error;

std::string take(GError* error) {
    std::string text = error && error->message ? error->message : "unknown GStreamer error";
    if (error) g_error_free(error);
    return text;
}
} // namespace

void ensure_initialized() {
    std::call_once(initialized, [] {
        GError* error = nullptr;
        if (!gst_init_check(nullptr, nullptr, &error)) initialization_error = take(error);
    });
    if (!initialization_error.empty())
        throw std::runtime_error("GStreamer initialization failed: " + initialization_error);
}

std::string runtime_version() {
    guint major{}, minor{}, micro{}, nano{};
    gst_version(&major, &minor, &micro, &nano);
    return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(micro);
}

const std::set<std::string, std::less<>>& allowed_factories(Media media) {
    // Files, parsers of raw media, deterministic test sources and explicitly
    // named device endpoints. No decodebin/auto* chooser and no codec.
    static const std::set<std::string, std::less<>> audio{
        "filesrc", "filesink", "fakesink", "capsfilter", "queue",
        "rawaudioparse", "wavparse", "wavenc", "audiotestsrc",
        "pipewiresrc", "pipewiresink", "pulsesrc", "pulsesink", "alsasrc", "alsasink",
        "jackaudiosrc", "jackaudiosink", "wasapi2src", "wasapi2sink", "wasapisrc", "wasapisink"};
    static const std::set<std::string, std::less<>> video{
        "filesrc", "filesink", "fakesink", "capsfilter", "queue",
        "rawvideoparse", "videotestsrc",
        "v4l2src", "pipewiresrc", "libcamerasrc", "mfvideosrc", "ksvideosrc",
        "ximagesink", "xvimagesink", "waylandsink", "glimagesink"};
    return media == Media::Audio ? audio : video;
}

const std::set<std::string, std::less<>>& conversion_factories() {
    static const std::set<std::string, std::less<>> conversions{
        "audioconvert", "audioresample", "videoconvert", "videoscale", "videorate"};
    return conversions;
}

namespace {
bool inside_permitted_bin(GstElement* element, GstElement* fragment, const std::set<std::string, std::less<>>& allowed) {
    for (auto* parent = GST_ELEMENT(gst_object_get_parent(GST_OBJECT(element))); parent;) {
        bool permitted = false;
        if (parent != fragment) {
            auto* factory = gst_element_get_factory(parent);
            permitted = factory && allowed.contains(std::string_view(gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory))));
        }
        auto* next = parent == fragment ? nullptr : GST_ELEMENT(gst_object_get_parent(GST_OBJECT(parent)));
        gst_object_unref(parent);
        if (permitted) { if (next) gst_object_unref(next); return true; }
        parent = next;
    }
    return false;
}
} // namespace

Fragment parse_fragment(std::string_view description, Media media, Role role, bool allow_conversion) {
    ensure_initialized();
    if (description.empty() || description.size() > 4096 || description.find('\0') != std::string_view::npos)
        throw std::invalid_argument("GStreamer pipeline fragment must be 1..4096 characters");
    GError* error = nullptr;
    auto* context = gst_parse_context_new();
    GstElement* parsed = gst_parse_bin_from_description_full(std::string(description).c_str(), TRUE, context,
                                                             GST_PARSE_FLAG_FATAL_ERRORS, &error);
    std::string missing;
    if (gchar** names = gst_parse_context_get_missing_elements(context)) {
        for (auto** name = names; *name; ++name) missing += (missing.empty() ? "" : ", ") + std::string(*name);
        g_strfreev(names);
    }
    gst_parse_context_free(context);
    if (!parsed) {
        auto text = take(error);
        if (!missing.empty()) text += " (missing GStreamer elements: " + missing + ")";
        throw std::invalid_argument("GStreamer pipeline fragment rejected: " + text);
    }
    if (error) g_error_free(error);
    Fragment fragment{ElementPtr(GST_ELEMENT(gst_object_ref_sink(parsed))), {}, {}, false};
    auto* bin = GST_BIN(fragment.bin.get());

    const auto& allowed = allowed_factories(media);
    GstIterator* it = gst_bin_iterate_recurse(bin);
    GValue item = G_VALUE_INIT;
    std::string refused;
    for (bool done = false; !done;) {
        switch (gst_iterator_next(it, &item)) {
        case GST_ITERATOR_OK: {
            auto* element = GST_ELEMENT(g_value_get_object(&item));
            auto* factory = gst_element_get_factory(element);
            const std::string name = factory ? gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)) : "";
            if (inside_permitted_bin(element, GST_ELEMENT(bin), allowed)) {
                // A permitted endpoint that is itself a bin (glimagesink) is one element:
                // its internal upload and presentation stages are not fragment elements.
                g_value_reset(&item);
                break;
            }
            if (GST_IS_BIN(element) && !factory) {
                refused = "nested bin";
            } else if (conversion_factories().contains(name)) {
                if (!allow_conversion) refused = name + " (conversion requires explicit permission)";
                fragment.conversions.push_back(name);
            } else if (!allowed.contains(name)) {
                refused = name.empty() ? "unnamed element" : name;
            }
            if (GST_IS_BASE_SRC(element) && gst_base_src_is_live(GST_BASE_SRC(element))) fragment.live = true;
            fragment.factories.push_back(name);
            g_value_reset(&item);
            break;
        }
        case GST_ITERATOR_RESYNC: gst_iterator_resync(it); fragment.factories.clear(); fragment.conversions.clear(); break;
        case GST_ITERATOR_ERROR: refused = "iteration failure"; done = true; break;
        case GST_ITERATOR_DONE: done = true; break;
        }
        if (!refused.empty()) break;
    }
    g_value_unset(&item);
    gst_iterator_free(it);
    if (!refused.empty())
        throw std::invalid_argument("GStreamer element not permitted in an S7 " +
                                    std::string(media == Media::Audio ? "audio" : "video") + " fragment: " + refused);
    std::ranges::reverse(fragment.factories); // gst_bin iterates from the most recently added element.

    // The fragment must expose exactly the one pad its role links.
    int sources = 0, sinks = 0;
    GstIterator* pads = gst_element_iterate_pads(fragment.bin.get());
    GValue pad = G_VALUE_INIT;
    while (gst_iterator_next(pads, &pad) == GST_ITERATOR_OK) {
        (GST_PAD_DIRECTION(GST_PAD(g_value_get_object(&pad))) == GST_PAD_SRC ? sources : sinks)++;
        g_value_reset(&pad);
    }
    g_value_unset(&pad);
    gst_iterator_free(pads);
    if (role == Role::Source && (sources != 1 || sinks != 0))
        throw std::invalid_argument("GStreamer source fragment must end in one unlinked source pad");
    if (role == Role::Sink && (sinks != 1 || sources != 0))
        throw std::invalid_argument("GStreamer sink fragment must start with one unlinked sink pad");
    return fragment;
}

ElementPtr make_pipeline(const char* name, Fragment&& fragment, std::vector<GstElement*> chain, Role role) {
    ElementPtr pipeline(GST_ELEMENT(gst_object_ref_sink(gst_pipeline_new(name))));
    auto* bin = fragment.bin.get();
    gst_bin_add(GST_BIN(pipeline.get()), bin); // The pipeline takes its own reference to the sunk bin.
    fragment.bin.reset();
    for (auto* element : chain) gst_bin_add(GST_BIN(pipeline.get()), element);
    std::vector<GstElement*> order;
    if (role == Role::Source) order.push_back(bin);
    order.insert(order.end(), chain.begin(), chain.end());
    if (role == Role::Sink) order.push_back(bin);
    for (std::size_t i = 1; i < order.size(); ++i)
        if (!gst_element_link(order[i - 1], order[i]))
            throw std::invalid_argument("GStreamer fragment cannot link to the S7 application endpoint");
    return pipeline;
}

namespace {
BusError read_error(GstMessage* message) {
    GError* error = nullptr;
    gchar* debug = nullptr;
    gst_message_parse_error(message, &error, &debug);
    BusError result{error ? error->domain : 0, error ? error->code : 0, error ? error->message : "unknown"};
    if (debug) {
        result.text += " [" + std::string(debug) + "]";
        g_free(debug);
    }
    if (GST_MESSAGE_SRC(message)) result.text += " from " + std::string(GST_OBJECT_NAME(GST_MESSAGE_SRC(message)));
    if (error) g_error_free(error);
    return result;
}
} // namespace

std::optional<BusError> pending_error(GstElement* pipeline) {
    BusPtr bus(gst_element_get_bus(pipeline));
    MessagePtr message(gst_bus_pop_filtered(bus.get(), GST_MESSAGE_ERROR));
    if (!message) return std::nullopt;
    return read_error(message.get());
}

std::optional<std::pair<BusEnd, BusError>> wait_end(GstElement* pipeline, std::chrono::steady_clock::time_point deadline) {
    BusPtr bus(gst_element_get_bus(pipeline));
    const auto now = std::chrono::steady_clock::now();
    const auto wait = deadline > now ? std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - now).count() : 0;
    MessagePtr message(gst_bus_timed_pop_filtered(bus.get(), static_cast<GstClockTime>(wait),
                                                  static_cast<GstMessageType>(GST_MESSAGE_EOS | GST_MESSAGE_ERROR)));
    if (!message) return std::nullopt;
    if (GST_MESSAGE_TYPE(message.get()) == GST_MESSAGE_EOS) return std::pair{BusEnd::Eos, BusError{}};
    return std::pair{BusEnd::Error, read_error(message.get())};
}

bool negotiation_failure(const BusError& error) {
    return (error.domain == GST_CORE_ERROR && error.code == GST_CORE_ERROR_NEGOTIATION) ||
           (error.domain == GST_STREAM_ERROR && (error.code == GST_STREAM_ERROR_FORMAT ||
                                                 error.code == GST_STREAM_ERROR_WRONG_TYPE)) ||
           error.text.find("not-negotiated") != std::string::npos;
}

AppSinkEos::AppSinkEos(GstElement* appsink) : sink_(appsink) {
    GstAppSinkCallbacks callbacks{};
    callbacks.eos = [](GstAppSink*, gpointer self) {
        static_cast<AppSinkEos*>(self)->eos_.store(true, std::memory_order_release);
    };
    gst_app_sink_set_callbacks(GST_APP_SINK(sink_), &callbacks, this, nullptr);
}

AppSinkEos::~AppSinkEos() {
    GstAppSinkCallbacks none{};
    gst_app_sink_set_callbacks(GST_APP_SINK(sink_), &none, nullptr, nullptr);
}

CallOutcome call_with_deadline(std::function<int()> call, std::chrono::steady_clock::time_point deadline,
                               const std::function<bool()>& cancelled, const std::function<void()>& wake,
                               std::chrono::milliseconds grace, std::function<void(int)> after_abandon) {
    using Clock = std::chrono::steady_clock;
    struct Shared {
        std::mutex mutex;
        std::condition_variable returned;
        bool done{}, abandoned{};
        int result{};
        std::function<int()> call;
        std::function<void(int)> after_abandon;
    };
    auto shared = std::make_shared<Shared>();
    shared->call = std::move(call);
    shared->after_abandon = std::move(after_abandon);
    std::thread helper([shared] {
        const int result = shared->call();
        std::unique_lock lock(shared->mutex);
        shared->done = true;
        shared->result = result;
        const bool abandoned = shared->abandoned;
        lock.unlock();
        shared->returned.notify_all();
        if (abandoned) shared->after_abandon(result);
    });

    std::unique_lock lock(shared->mutex);
    auto end = CallEnd::Returned;
    while (!shared->done) {
        if (cancelled()) { end = CallEnd::Cancelled; break; }
        if (Clock::now() >= deadline) { end = CallEnd::TimedOut; break; }
        shared->returned.wait_until(lock, std::min(deadline, Clock::now() + std::chrono::milliseconds(10)));
    }
    if (end != CallEnd::Returned) {
        const auto give_up = Clock::now() + grace;
        while (!shared->done) {
            lock.unlock();
            wake(); // Repeated: the call may reach its blocking point after an earlier wake.
            lock.lock();
            if (shared->done) break;
            if (calls_can_be_abandoned && Clock::now() >= give_up) {
                shared->abandoned = true;
                break;
            }
            shared->returned.wait_for(lock, std::chrono::milliseconds(20));
        }
    }
    const CallOutcome outcome{end, shared->abandoned, shared->result};
    lock.unlock();
    if (outcome.abandoned) helper.detach();
    else helper.join();
    return outcome;
}

std::vector<FifoEndpoint> fifo_endpoints(GstElement* pipeline) {
    std::vector<FifoEndpoint> fifos;
#if defined(__unix__) || defined(__APPLE__)
    GstIterator* it = gst_bin_iterate_recurse(GST_BIN(pipeline));
    GValue item = G_VALUE_INIT;
    for (bool done = false; !done;) {
        switch (gst_iterator_next(it, &item)) {
        case GST_ITERATOR_OK: {
            auto* element = GST_ELEMENT(g_value_get_object(&item));
            auto* factory = gst_element_get_factory(element);
            const std::string_view name = factory ? gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)) : "";
            if (name == "filesrc" || name == "filesink") {
                gchar* location = nullptr;
                g_object_get(element, "location", &location, nullptr);
                struct stat info {};
                if (location && ::stat(location, &info) == 0 && S_ISFIFO(info.st_mode))
                    fifos.push_back({location, name == "filesrc"});
                g_free(location);
            }
            g_value_reset(&item);
            break;
        }
        case GST_ITERATOR_RESYNC: gst_iterator_resync(it); fifos.clear(); break;
        case GST_ITERATOR_ERROR:
        case GST_ITERATOR_DONE: done = true; break;
        }
    }
    g_value_unset(&item);
    gst_iterator_free(it);
#else
    static_cast<void>(pipeline);
#endif
    return fifos;
}

void wake_fifo_openers(const std::vector<FifoEndpoint>& fifos) {
#if defined(__unix__) || defined(__APPLE__)
    for (const auto& fifo : fifos) {
        // A non-blocking write open fails (ENXIO) without a reader; a read open always succeeds.
        const int fd = ::open(fifo.path.c_str(), (fifo.reads ? O_WRONLY : O_RDONLY) | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0) ::close(fd);
    }
#else
    static_cast<void>(fifos);
#endif
}

PipelineStart start_pipeline(GstElement* pipeline, std::chrono::steady_clock::time_point deadline,
                             const std::function<bool()>& cancelled) {
    const auto fifos = fifo_endpoints(pipeline);
    std::shared_ptr<GstElement> held(GST_ELEMENT(gst_object_ref(pipeline)), ObjectUnref{});
    const auto outcome = call_with_deadline(
        [held] { return static_cast<int>(gst_element_set_state(held.get(), GST_STATE_PLAYING)); }, deadline, cancelled,
        [&fifos] { wake_fifo_openers(fifos); }, start_grace,
        [held](int) { gst_element_set_state(held.get(), GST_STATE_NULL); });
    if (outcome.end == CallEnd::Returned) return {outcome.end, static_cast<GstStateChangeReturn>(outcome.result), false};
    return {outcome.end, GST_STATE_CHANGE_FAILURE, outcome.abandoned};
}

bool stop_pipeline(GstElement* pipeline, std::chrono::milliseconds grace) noexcept {
    try {
        std::shared_ptr<GstElement> held(GST_ELEMENT(gst_object_ref(pipeline)), ObjectUnref{});
        // No wake exists for a blocked read or write: abandon at the deadline.
        return !call_with_deadline(
            [held] { return static_cast<int>(gst_element_set_state(held.get(), GST_STATE_NULL)); },
            std::chrono::steady_clock::now() + grace, [] { return false; }, [] {}, std::chrono::milliseconds(0),
            [](int) {}).abandoned;
    } catch (...) { // No helper thread: stop on this one.
        gst_element_set_state(pipeline, GST_STATE_NULL);
        return true;
    }
}

std::string caps_string(const GstCaps* caps) {
    if (!caps) return {};
    gchar* text = gst_caps_to_string(caps);
    std::string result = text ? text : "";
    g_free(text);
    return result;
}

GstClockTime timeout_until(std::chrono::steady_clock::time_point deadline, std::chrono::nanoseconds slice) {
    const auto left = deadline - std::chrono::steady_clock::now();
    if (left <= std::chrono::nanoseconds::zero()) return 0;
    return static_cast<GstClockTime>(std::min(std::chrono::duration_cast<std::chrono::nanoseconds>(left), slice).count());
}

} // namespace s7gst
