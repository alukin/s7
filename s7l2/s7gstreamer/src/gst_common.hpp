// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#pragma once

#include <gst/gst.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace s7gst {

// Initializes GStreamer once per process. Throws when initialization fails.
// GStreamer cannot be deinitialized safely while a process runs, so modules
// that link it are marked nodelete (see CMakeLists.txt).
void ensure_initialized();
std::string runtime_version();

struct ObjectUnref {
    void operator()(gpointer object) const noexcept { if (object) gst_object_unref(object); }
};
struct CapsUnref {
    void operator()(GstCaps* caps) const noexcept { if (caps) gst_caps_unref(caps); }
};
struct SampleUnref {
    void operator()(GstSample* sample) const noexcept { if (sample) gst_sample_unref(sample); }
};
struct MessageUnref {
    void operator()(GstMessage* message) const noexcept { if (message) gst_message_unref(message); }
};
using ElementPtr = std::unique_ptr<GstElement, ObjectUnref>;
using BusPtr = std::unique_ptr<GstBus, ObjectUnref>;
using PadPtr = std::unique_ptr<GstPad, ObjectUnref>;
using CapsPtr = std::unique_ptr<GstCaps, CapsUnref>;
using SamplePtr = std::unique_ptr<GstSample, SampleUnref>;
using MessagePtr = std::unique_ptr<GstMessage, MessageUnref>;

enum class Media { Audio, Video };
enum class Role { Source, Sink };

// The element factories a saved fragment may name. Anything else, including
// decoders, automatic device choosers and converters, is refused. Converters
// are accepted only when the caller explicitly permits conversion; the
// resulting fragment then reports them.
const std::set<std::string, std::less<>>& allowed_factories(Media);
const std::set<std::string, std::less<>>& conversion_factories();

struct Fragment {
    ElementPtr bin;             // Floating reference sunk; owned here until added to a pipeline.
    std::vector<std::string> factories; // Every element factory in the fragment, in iteration order.
    std::vector<std::string> conversions;
    bool live{};                // A source in the fragment declares itself live.
};

// Parses gst-launch syntax into a bin with exactly one unlinked pad: an
// always source pad for Role::Source, a sink pad for Role::Sink. Parsing
// constructs elements but changes no state, so no device is opened.
Fragment parse_fragment(std::string_view description, Media, Role, bool allow_conversion);

// Builds a pipeline around a fragment. The fragment's ghost pad is linked to
// `peer` (source role) or from `peer` (sink role). Takes ownership of all.
ElementPtr make_pipeline(const char* name, Fragment&&, std::vector<GstElement*> chain, Role);

struct BusError {
    GQuark domain{};
    int code{};
    std::string text; // Message, debug detail and originating element.
};
// Pops the first pending error without blocking; nullopt when none is queued.
std::optional<BusError> pending_error(GstElement* pipeline);
// Waits up to `deadline` for EOS or an error. Returns nullopt on timeout.
enum class BusEnd { Eos, Error };
std::optional<std::pair<BusEnd, BusError>> wait_end(GstElement* pipeline, std::chrono::steady_clock::time_point deadline);
// True when the error means the requested format or rate was not negotiated.
bool negotiation_failure(const BusError&);

// Records an actual end-of-stream on an appsink. gst_app_sink_is_eos() is
// also true before the sink has started, so it cannot separate EOS from a
// pipeline that is still prerolling or has failed to negotiate.
class AppSinkEos {
public:
    explicit AppSinkEos(GstElement* appsink);
    ~AppSinkEos();
    AppSinkEos(const AppSinkEos&) = delete;
    AppSinkEos& operator=(const AppSinkEos&) = delete;
    bool reached() const noexcept { return eos_.load(std::memory_order_acquire); }
private:
    GstElement* sink_;
    std::atomic<bool> eos_{};
};

// A blocking call whose owner leaves it at a deadline or on cancellation.
// The call runs on a helper thread. When the deadline passes or `cancelled`
// returns true, the owner calls `wake` repeatedly, for up to `grace`, to make
// the call return; the owner then cleans up as usual. A call that still has
// not returned is abandoned: its thread is detached, and `after_abandon` runs
// on it once the call returns. Abandoning needs the calling module to stay
// loaded (Linux: linked -z nodelete); elsewhere the owner keeps waiting.
enum class CallEnd { Returned, TimedOut, Cancelled };
struct CallOutcome {
    CallEnd end{CallEnd::Returned};
    bool abandoned{};
    int result{}; // The call's result, unless abandoned.
};
#if defined(__linux__)
inline constexpr bool calls_can_be_abandoned = true;
#else
inline constexpr bool calls_can_be_abandoned = false;
#endif
CallOutcome call_with_deadline(std::function<int()> call, std::chrono::steady_clock::time_point deadline,
                               const std::function<bool()>& cancelled, const std::function<void()>& wake,
                               std::chrono::milliseconds grace, std::function<void(int)> after_abandon);

// FIFOs that the pipeline's filesrc elements read or filesink elements write.
// Opening a FIFO waits in open() until the other end is opened too.
struct FifoEndpoint {
    std::string path;
    bool reads{}; // filesrc; otherwise filesink.
};
std::vector<FifoEndpoint> fifo_endpoints(GstElement* pipeline);
// Opens the other end of each FIFO without blocking and closes it at once.
// An element waiting in open() then proceeds: a reader sees end of file. With
// nobody waiting, nothing changes. Used only when a start is being abandoned:
// the pipeline is stopped before a writer could write into the closed FIFO.
void wake_fifo_openers(const std::vector<FifoEndpoint>& fifos);

// Sets a pipeline to PLAYING on a helper thread (call_with_deadline), so that
// an element blocked in its start, such as filesrc opening a FIFO without a
// writer, cannot hold the caller past `deadline` or cancellation. The FIFO
// ends are woken first; a start still blocked after start_grace is abandoned,
// and its thread stops the pipeline once the start returns. The caller must
// not change the pipeline's state after an abandoned start.
inline constexpr auto start_grace = std::chrono::milliseconds(200);
struct PipelineStart {
    CallEnd end{CallEnd::Returned};
    GstStateChangeReturn result{GST_STATE_CHANGE_FAILURE}; // When end is Returned.
    bool abandoned{};
};
PipelineStart start_pipeline(GstElement* pipeline, std::chrono::steady_clock::time_point deadline,
                             const std::function<bool()>& cancelled);
// Sets a pipeline to NULL. Stopping waits for the streaming threads, and an
// element blocked in a read or write (filesrc on a FIFO whose writer sends
// nothing) holds it. A stop not done within `grace` is left on a helper thread
// that keeps a pipeline reference; returns false then.
bool stop_pipeline(GstElement* pipeline, std::chrono::milliseconds grace = std::chrono::milliseconds(500)) noexcept;

std::string caps_string(const GstCaps*);
GstClockTime timeout_until(std::chrono::steady_clock::time_point deadline,
                           std::chrono::nanoseconds slice = std::chrono::milliseconds(10));

} // namespace s7gst
