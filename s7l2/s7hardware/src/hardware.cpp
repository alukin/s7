// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <s7/hardware.hpp>
#include <s7/hardware_backend.hpp>
#include <s7/packet_boundary.hpp>
#include <s7/realtime.hpp>
#include <algorithm>
#include <cstring>
#include <exception>
#include <limits>
#include <optional>
#include <set>
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid_io.hpp>

namespace s7::hardware {
std::string RunStats::frame_counts() const {
    return "graph_frames=" + std::to_string(graph_frames) +
           " transferred_frames=" + std::to_string(transferred_frames) +
           " playback_frames=" + std::to_string(playback_frames) +
           " emergency_output_frames=" + std::to_string(emergency_output_frames);
}

void DeadlineStats::record(Deadline deadline, Status status) noexcept {
    const auto returned = std::chrono::steady_clock::now();
    ++calls;
    if (status == Status::Timeout) ++timeouts;
    if (returned > deadline) {
        ++late_returns;
        maximum_lateness = std::max(maximum_lateness,
            std::chrono::duration_cast<std::chrono::nanoseconds>(returned - deadline));
    }
}

const char* to_string(Status s) noexcept {
    switch (s) {
    case Status::Ok: return "ok";
    case Status::Timeout: return "timeout";
    case Status::Cancelled: return "cancelled";
    case Status::Overflow: return "source overflow";
    case Status::Underflow: return "sink underflow";
    case Status::ContinuityLost: return "continuity lost";
    case Status::Disconnected: return "disconnected";
    case Status::Busy: return "busy";
    case Status::Unsupported: return "unsupported";
    case Status::InvalidConfiguration: return "invalid configuration";
    case Status::BackendError: return "backend error";
    }
    return "unknown";
}
bool terminal(Status s) noexcept { return s != Status::Ok && s != Status::Timeout; }
void Request::validate() const {
    if (backend.empty() || backend.size()>128 || backend.find('\0')!=std::string::npos ||
        device.empty() || device.size()>4096 || device.find('\0')!=std::string::npos)
        throw std::invalid_argument("hardware backend/device must be explicit and bounded");
    if (rate != Rate::reduced(rate.numerator, rate.denominator))
        throw std::invalid_argument("hardware rate must be reduced");
    if (channels.empty() || channels.size() > 64) throw std::invalid_argument("hardware requires 1..64 channels");
    std::set<std::string> unique;
    for (const auto& c : channels) if (c.empty() || c.size()>128 || c.find('\0')!=std::string::npos || !unique.insert(c).second)
        throw std::invalid_argument("hardware channels must be unique and nonempty");
    if (options.size()>32) throw std::invalid_argument("hardware option count exceeds 32");
    for (const auto& [key,value]:options) if (key.empty() || key.size()>128 || value.size()>4096 ||
        key.find('\0')!=std::string::npos || value.find('\0')!=std::string::npos)
        throw std::invalid_argument("hardware option metadata exceeds bounds");
    if (!block_frames || block_frames > 1048576 || queue_frames < block_frames || queue_frames > 16777216)
        throw std::invalid_argument("hardware block/queue bounds invalid");
    if (frame_bytes() > (256ULL << 20) / queue_frames)
        throw std::invalid_argument("hardware queue exceeds 256 MiB limit");
}
std::size_t Request::frame_bytes() const {
    const auto stride = signal_type_info(type).storage_bytes;
    if (!stride || channels.size() > std::numeric_limits<std::size_t>::max() / stride)
        throw std::invalid_argument("hardware frame size overflow");
    return stride * channels.size();
}
Stream::Stream(Descriptor d) : descriptor_([&] {
    d.actual.validate();
    if (d.actual.direction==Direction::Playback) {
        if (!d.startup_prefill_frames) d.startup_prefill_frames=d.actual.block_frames;
        if (d.startup_prefill_frames>d.actual.queue_frames) throw std::invalid_argument("hardware prefill exceeds queue capacity");
    }
    if (d.session_id.empty()) d.session_id=boost::uuids::to_string(boost::uuids::random_generator{}());
    return std::move(d);
}()) {}
Status Stream::start(Deadline deadline, std::stop_token token) {
    if (state_ != State::Prepared) throw std::logic_error("hardware stream cannot restart; prepare a new segment");
    auto status = Status::Cancelled;
    if (!cancelled() && !token.stop_requested()) {
        try { BackendCallGuard guard; status = do_start(deadline, token); }
        catch (...) { state_ = State::Faulted; fault_ = Status::BackendError; stop(); throw; }
    }
    if (status == Status::Ok) {
        state_ = State::Running;
        return status;
    }
    if (terminal(status)) { state_ = State::Faulted; fault_ = status; }
    stop();
    return status;
}
void Stream::stop() noexcept {
    if (stopped_) return;
    stopped_ = true;
    cancel();
    { BackendCallGuard guard;do_stop(); }
    if (state_ != State::Faulted) state_ = State::Stopped;
}
void Stream::check_buffer(std::size_t bytes, std::size_t frames) const {
    if (!frames || frames > descriptor_.actual.block_frames || frames > bytes / descriptor_.actual.frame_bytes())
        throw std::invalid_argument("hardware transfer exceeds caller/block bounds");
}
Transfer Stream::finish(Transfer r, std::size_t requested) {
    if (r.frames > requested || r.frames > std::numeric_limits<std::uint64_t>::max() - position_) {
        r = {}; r.status = Status::BackendError;
    }
    r.first_frame = position_; position_ += r.frames;
    if (terminal(r.status)) { state_ = State::Faulted; fault_ = r.status; fault_native_error_=r.native_error; }
    return r;
}
Transfer Stream::read(std::span<std::byte> b, std::size_t n, Deadline d, std::stop_token st) {
    check_buffer(b.size(), n);
    if (descriptor_.actual.direction != Direction::Capture) throw std::logic_error("read on playback stream");
    if (state_ == State::Faulted) return {0, fault_, position_, {},fault_native_error_};
    if (cancelled() || st.stop_requested()) return finish({0, Status::Cancelled, 0, {}}, n);
    if (state_ != State::Running) throw std::logic_error("capture stream is not running");
    try { BackendCallGuard guard;return finish(do_read(b, n, d, st), n); }
    catch (...) { state_=State::Faulted; fault_=Status::BackendError; stop(); throw; }
}
Transfer Stream::write(std::span<const std::byte> b, std::size_t n, Deadline d, std::stop_token st) {
    check_buffer(b.size(), n);
    if (descriptor_.actual.direction != Direction::Playback) throw std::logic_error("write on capture stream");
    if (state_ == State::Faulted) return {0, fault_, position_, {},fault_native_error_};
    if (cancelled() || st.stop_requested()) return finish({0, Status::Cancelled, 0, {}}, n);
    if (state_ != State::Running && state_ != State::Prepared) throw std::logic_error("playback stream is stopped");
    try { BackendCallGuard guard;return finish(do_write(b, n, d, st), n); }
    catch (...) { state_=State::Faulted; fault_=Status::BackendError; stop(); throw; }
}
Transfer Stream::do_read(std::span<std::byte>, std::size_t, Deadline, std::stop_token) { return {0, Status::Unsupported, 0, {}}; }
Transfer Stream::do_write(std::span<const std::byte>, std::size_t, Deadline, std::stop_token) { return {0, Status::Unsupported, 0, {}}; }
Buffer::Buffer(std::size_t n) : data_(n / sizeof(std::max_align_t) + (n % sizeof(std::max_align_t) != 0)), size_(n) {
    if (n) std::memset(data_.data(),0,n);
}
Boundary::Boundary(std::string_view name, Request r) : Element(name, true), request_([&]{r.validate();return std::move(r);}()), value_(request_.frame_bytes()) {
    auto b = value_.bytes();
    const auto stride = signal_type_info(request_.type).storage_bytes;
    for (std::size_t i=0; i<request_.channels.size(); ++i) {
        if (request_.direction == Direction::Capture) register_output(i, request_.channels[i], request_.type, b.data()+i*stride);
        else register_input(i, request_.channels[i], request_.type, nullptr);
    }
}
Source::Source(Request r, std::string_view name) : Boundary(name, [&] { r.direction=Direction::Capture; return std::move(r); }()) {}
Sink::Sink(Request r, std::string_view name) : Boundary(name, [&] { r.direction=Direction::Playback; return std::move(r); }()) {}
void Boundary::stage(std::span<std::byte> b, std::size_t n) {
    if (faulted_ || cursor_ != frames_) throw std::logic_error("hardware boundary fault or incomplete previous block");
    if (!n || n > request_.block_frames || n > b.size()/request_.frame_bytes()) throw std::invalid_argument("hardware staging bounds");
    block_ = b; frames_=n; cursor_=0;
}
void Boundary::unstage() noexcept { block_={}; frames_=cursor_=0; }
void Boundary::step() {
    if (faulted_ || cursor_ >= frames_) throw std::runtime_error("hardware boundary requires explicit Run activation; faulted runs require a new graph");
    auto* frame = block_.data() + cursor_*request_.frame_bytes();
    const auto stride = signal_type_info(request_.type).storage_bytes;
    if (request_.direction == Direction::Capture) std::memcpy(value_.bytes().data(), frame, request_.frame_bytes());
    else for (std::size_t i=0; i<input_count(); ++i) std::memcpy(frame+i*stride,input_binding(i),stride);
    ++cursor_;
}
namespace {
struct Profile {
    Boundary* primary{};
    Boundary* audio{};
    CaptureBlockSource* block_source{};
    Element* send{};
    Element* receive{};
    std::uint64_t audio_divisor{};

    GraphProfile graph_profile() const {
        if (block_source) return {block_source->request(), *block_source->declared_rate(),
                                  block_source->request().block_frames, block_source->type_name()};
        return {primary->request(), primary->request().rate, 1, primary->type_name()};
    }
};

Profile profile(const ExecutableGraph& g) {
    Profile result;
    Boundary* playback=nullptr;
    for (const auto& [id, e] : g.elements) {
        if (auto* b = dynamic_cast<Boundary*>(e.get())) {
            auto*& slot = b->request().direction == Direction::Capture ? result.primary : playback;
            if (slot) throw std::invalid_argument("hardware run supports at most one capture and one playback boundary");
            slot=b;
        } else if (auto* source = dynamic_cast<CaptureBlockSource*>(e.get())) {
            if (result.block_source) throw std::invalid_argument("hardware run supports only one block source");
            result.block_source=source;
        }
    }
    if (result.block_source) {
        if (result.primary || playback || g.domains.size()!=1 ||
            g.domains.front().rate!=*result.block_source->declared_rate())
            throw std::invalid_argument("Block capture requires one hardware boundary and one block-rate domain");
        return result;
    }
    if (!result.primary) {
        if (!playback) throw std::invalid_argument("hardware run has no boundary");
        if (g.domains.size()!=1 || g.domains.front().rate!=playback->request().rate)
            throw std::invalid_argument("playback-only hardware run requires one matching rate domain");
        result.primary=playback;
        return result;
    }

    const auto rate=result.primary->request().rate;
    // Every other domain must be downstream of capture and no faster than it.
    std::vector<bool> downstream(g.domains.size(), false);
    for (std::size_t i=0;i<g.domains.size();++i) downstream[i]=g.domains[i].rate==rate;
    for (bool changed=true;changed;) {
        changed=false;
        for (const auto& [input, output]:g.domain_links) {
            if (downstream[input] && !downstream[output]) downstream[output]=changed=true;
        }
    }
    for (std::size_t i=0;i<g.domains.size();++i) {
        const auto other=g.domains[i].rate;
        if (!downstream[i] || static_cast<uint128_t>(other.numerator)*rate.denominator >
            static_cast<uint128_t>(rate.numerator)*other.denominator)
            throw std::invalid_argument("capture hardware run requires matching or slower downstream rate domains");
    }
    if (playback) {
        const auto audio_rate=playback->request().rate;
        if (rate == audio_rate) {
            const auto& capture = result.primary->request();
            const auto& sink = playback->request();
            if (result.primary->type_name() != "AudioSource" || playback->type_name() != "AudioSink" ||
                capture.backend != sink.backend || capture.device != sink.device)
                throw std::invalid_argument("same-rate monitoring requires AudioSource and AudioSink on one backend and device");
        } else if (playback->type_name()!="AudioSink" || rate.denominator!=1 || audio_rate.denominator!=1 ||
            rate.numerator % audio_rate.numerator)
            throw std::invalid_argument("capture can feed one AudioSink at an integer divisor of the capture rate");
        result.audio=playback;
        result.audio_divisor=rate.numerator/audio_rate.numerator;
    }
    if (result.audio_divisor == 1) {
        std::size_t sends = 0, receives = 0;
        auto largest = std::max(result.primary->request().block_frames, result.audio->request().block_frames);
        for (const auto& [id, element] : g.elements) {
            const auto* packet = dynamic_cast<const PacketBoundary*>(element.get());
            if (!packet) continue;
            largest = std::max(largest, packet->max_packet_frames());
            if (packet->sends_frames()) {
                result.send = element.get();
                ++sends;
            } else {
                result.receive = element.get();
                ++receives;
            }
        }
        if (sends && receives) {
            if (sends != 1 || receives != 1)
                throw std::invalid_argument("Audio round trip requires one explicit frame send and one return");
            if (static_cast<uint128_t>(largest) * 100 * rate.denominator > rate.numerator)
                throw std::invalid_argument("Interactive audio blocks and network packets must fit in 10 ms");
        }
    }
    return result;
}

void validate_stream(const std::unique_ptr<Stream>& stream, const Request& r) {
    if (!stream) throw std::runtime_error("hardware provider returned no stream");
    const auto& a=stream->descriptor().actual;
    if (a.backend!=r.backend || a.device!=r.device || a.direction!=r.direction || a.type!=r.type ||
        a.rate!=r.rate || a.channels!=r.channels || a.block_frames!=r.block_frames || a.queue_frames!=r.queue_frames) {
        throw std::invalid_argument("hardware negotiated descriptor differs from graph request");
    }
}

std::unique_ptr<Stream> prepare_stream(Provider* provider, const Request& r) {
    if (!provider || provider->id()!=r.backend) throw std::invalid_argument("requested hardware provider is unavailable: "+r.backend);
    BackendCallGuard guard;
    auto stream=provider->prepare(r);
    try { validate_stream(stream, r); }
    catch (...) { if (stream) stream->stop(); throw; }
    return stream;
}

Status start_stream(Stream& stream, Deadline deadline, std::stop_token stop, DeadlineStats& timing) {
    const auto status = stream.start(deadline, stop);
    timing.record(deadline, status);
    return status;
}

void drain_playback(auto& playback, const Stream& stream, std::chrono::milliseconds timeout, std::stop_token stop,
                    RunStats& stats, DeadlineStats& timing) {
    BackendCallGuard guard;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    const auto result = playback.drain_playback(deadline, stop);
    timing.record(deadline, result.status);
    stats.status = stop.stop_requested() || stream.cancelled() ? Status::Cancelled : result.status;
    stats.native_error = result.native_error;
}

// A provider can accept a prefix on any write. Advance only by that prefix,
// and activate as soon as prefill is reached, even in the middle of a block.
void submit_playback(Stream& stream, std::span<const std::byte> block, Deadline deadline, std::stop_token stop,
                     std::uint64_t& accepted, RunStats& stats, DeadlineStats& timing, DeadlineStats& start_timing) {
    const auto stride = stream.descriptor().actual.frame_bytes();
    const auto prefill = stream.descriptor().startup_prefill_frames;
    while (!block.empty()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            stats.status = Status::Timeout;
            return;
        }
        auto pending = block.size() / stride;
        if (stream.state() == State::Prepared && accepted < prefill) pending = std::min<std::uint64_t>(pending, prefill - accepted);
        const auto out = stream.write(block, pending, deadline, stop);
        const auto late_before = timing.late_returns;
        timing.record(deadline, out.status);
        accepted += out.frames;
        if (out.status != Status::Ok || !out.frames) {
            stats.status = out.status == Status::Ok ? Status::BackendError : out.status;
            stats.native_error = out.native_error;
            return;
        }
        if (timing.late_returns != late_before) {
            stats.status = Status::Timeout;
            return;
        }
        block = block.subspan(out.frames * stride);
        if (stream.state() == State::Prepared && accepted == prefill && !stop.stop_requested() && !stream.cancelled()) {
            if (const auto started = start_stream(stream, deadline, stop, start_timing); started != Status::Ok) {
                stats.status = started;
                return;
            }
        }
    }
}

}

bool has_hardware_boundary(const ExecutableGraph& g) {
    return std::ranges::any_of(g.elements, [](const auto& entry) {
        return dynamic_cast<const Boundary*>(entry.second.get()) ||
               dynamic_cast<const CaptureBlockSource*>(entry.second.get());
    });
}

GraphProfile graph_profile(const ExecutableGraph& g) { return profile(g).graph_profile(); }

Boundary& validate_graph(const ExecutableGraph& g) {
    const auto config=profile(g);
    if (!config.primary) throw std::invalid_argument("graph does not have a scalar hardware boundary");
    return *config.primary;
}

namespace {
bool drives_device(const Stream* stream) {
    if (!stream) return false;
    const auto& details = stream->descriptor().backend_details;
    const auto it = details.find(std::string(realtime::device_detail_key));
    return it != details.end() && it->second == "device";
}
} // namespace

const Request& Run::request() const noexcept {
    if (auto* source=dynamic_cast<const CaptureBlockSource*>(boundary_)) return source->request();
    return static_cast<const Boundary&>(*boundary_).request();
}

Run::Run(ExecutableGraph g) : block_(0) {
    const auto config=profile(g);
    boundary_=config.block_source ? static_cast<Element*>(config.block_source) : config.primary;
    audio_sink_=config.audio;
    audio_divisor_=config.audio_divisor;
    const auto& r=request();
    const auto graph_rate=config.graph_profile().graph_rate;
    runtime_=std::make_unique<NodeRuntime>(std::move(g));
    runtime_->set_model_time_rate(graph_rate);
    if (config.send && config.receive) {
        send_boundary_ = &dynamic_cast<PacketBoundary&>(*config.send);
        return_boundary_ = &dynamic_cast<PacketBoundary&>(*config.receive);
        runtime_->configure_round_trip(*boundary_, *config.send, *config.receive, *audio_sink_,
                                       std::min(r.block_frames, audio_sink_->request().block_frames));
    }
    if (!config.block_source || r.channels.size()>1) block_=Buffer(r.block_frames*r.frame_bytes());
    if (audio_sink_) {
        const auto& audio=audio_sink_->request();
        audio_block_=Buffer(audio.block_frames*audio.frame_bytes());
    }
}

Run::Run(ExecutableGraph g, Resolve resolve, RoundTripTiming timing) : Run(std::move(g)) {
    round_trip_timing_ = timing;
    prepare(std::move(resolve));
}

void Run::prepare(Resolve resolve) {
    if (stream_) throw std::logic_error("hardware run already prepared");
    std::unique_ptr<Provider> audio_provider;
    std::unique_ptr<Stream> audio_stream;
    const auto& r=request();
    if (audio_divisor_ == 1) {
        auto provider = resolve(r.backend);
        auto* duplex = dynamic_cast<DuplexProvider*>(provider.get());
        if (!duplex || provider->id() != r.backend)
            throw std::invalid_argument("requested backend does not support single-session audio monitoring: " + r.backend);
        BackendCallGuard guard;
        const auto& audio = audio_sink_->request();
        auto pair = duplex->prepare_duplex(r, audio);
        try {
            validate_stream(pair.capture, r);
            validate_stream(pair.playback, audio);
            const auto& input = pair.capture->descriptor();
            const auto& output = pair.playback->descriptor();
            if (input.session_id != output.session_id || input.clock_id.empty() || input.clock_id != output.clock_id)
                throw std::invalid_argument("duplex endpoints must share a session and a known clock");
        } catch (...) {
            if (pair.capture) pair.capture->stop();
            if (pair.playback) pair.playback->stop();
            throw;
        }
        stream_ = std::move(pair.capture);
        audio_stream_ = std::move(pair.playback);
        provider_ = std::move(provider);
        return;
    }
    if (audio_sink_) {
        const auto& audio=audio_sink_->request();
        audio_provider=resolve(audio.backend);
        audio_stream=prepare_stream(audio_provider.get(), audio);
    }
    auto provider=resolve(r.backend);
    stream_=prepare_stream(provider.get(), r);
    provider_=std::move(provider);
    audio_provider_=std::move(audio_provider);
    audio_stream_=std::move(audio_stream);
}

const Descriptor& Run::descriptor() const {
    if (!stream_) throw std::logic_error("hardware run is not prepared");
    return stream_->descriptor();
}

Run::~Run() {
    if (stream_) stream_->stop();
    if (audio_stream_) audio_stream_->stop();
}

void Run::step_to(RunStats& stats, std::uint64_t end, const StepObserver& observe) {
    runtime_->step_block(end - stats.graph_frames, [&](std::uint64_t) {
        ++stats.graph_frames;
        if (observe) observe(stats.graph_frames);
    });
}

RunStats Run::execute_capture(std::uint64_t frames, std::chrono::milliseconds timeout, RunDeadlines& timing,
                              std::stop_token st,
                              const StepObserver& observe) {
    RunStats stats;
    auto& boundary=static_cast<Boundary&>(*boundary_);
    std::stop_callback cancel_capture(st, [this] { cancel(); });
    const auto interrupted=[&] { return stream_->cancelled(); };
    const auto finish=[&] {
        boundary.on_step_failure();
        boundary.unstage();
        stream_->stop();
        if (audio_sink_) {
            audio_sink_->on_step_failure();
            audio_sink_->unstage();
            audio_stream_->stop();
            stats.emergency_output_frames=audio_stream_->emergency_output_frames();
        }
    };
    const auto audio_frames_through=[&](std::uint64_t ticks) {
        // Tick zero produces the first audio frame. Count subsequent audio
        // ticks on the same model-time grid used by NodeRuntime.
        return ticks ? (ticks-1)/audio_divisor_+1 : 0;
    };
    const auto audio_stride=audio_sink_ ? audio_sink_->request().frame_bytes() : 0;
    auto block_limit=boundary.request().block_frames;
    if (audio_sink_ && (block_limit-1)/audio_divisor_+1 > audio_sink_->request().block_frames)
        block_limit=audio_sink_->request().block_frames*audio_divisor_;
    auto* duplex = audio_divisor_ == 1 ? &dynamic_cast<DuplexProvider&>(*provider_) : nullptr;
    auto* playback = dynamic_cast<FinitePlayback*>(audio_stream_.get());

    try {
        const auto start_deadline = [&] { return std::chrono::steady_clock::now() + timeout; };
        if (!interrupted()) {
            if (duplex) {
                if (send_boundary_ && return_boundary_) {
                    send_boundary_->prepare_stream();
                    return_boundary_->prepare_stream();
                }
                duplex->set_frame_limit(frames);
                stats.status = start_stream(*audio_stream_, start_deadline(), st, timing.start);
            } else if (audio_stream_) {
                if (!playback) throw std::invalid_argument("Lower-rate AudioSink requires finite playback drain support");
                BackendCallGuard guard;
                playback->set_frame_limit(audio_frames_through(frames));
            }
            if (stats.status == Status::Ok && !interrupted())
                stats.status = start_stream(*stream_, start_deadline(), st, timing.start);
        }
        while (stats.status==Status::Ok && stats.graph_frames<frames && !interrupted()) {
            const auto limit=static_cast<std::size_t>(std::min<std::uint64_t>(block_limit, frames-stats.graph_frames));
            const auto capture_deadline = std::chrono::steady_clock::now() + timeout;
            const auto input=stream_->read(block_.bytes(),limit,capture_deadline,st);
            auto block_due = Deadline::max();
            if (input.frames && return_boundary_ && round_trip_timing_ == RoundTripTiming::Strict) {
                const auto period = std::chrono::nanoseconds(boundary.request().rate.step_time_ns(block_limit));
                block_due = std::chrono::steady_clock::now() + period;
                send_boundary_->set_block_deadline(block_due);
                return_boundary_->set_block_deadline(block_due);
            }
            timing.capture.record(capture_deadline, input.status);
            stats.transferred_frames+=input.frames;
            if (input.frames) {
                const auto end=stats.graph_frames+input.frames;
                const auto count=audio_sink_ ? audio_frames_through(end)-audio_frames_through(stats.graph_frames) : 0;
                if (count) audio_sink_->stage(audio_block_.bytes(),count);
                boundary.stage(block_.bytes(),input.frames);
                if (auto* publisher = dynamic_cast<CaptureBlockPublisher*>(send_boundary_))
                    publisher->begin_capture_block(input.frames);
                step_to(stats,end,observe);
                boundary.unstage();
                if (count) {
                    audio_sink_->unstage();
                    const auto now = std::chrono::steady_clock::now();
                    const auto deadline = std::min(now + timeout, block_due);
                    submit_playback(*audio_stream_, audio_block_.bytes().first(count * audio_stride),
                                    deadline, st, stats.playback_frames, stats, timing.playback, timing.start);
                }
            }
            if (input.status!=Status::Ok || !input.frames) {
                stats.status=input.status==Status::Ok ? Status::BackendError : input.status;
                stats.native_error=input.native_error;
            }
            if (stats.status!=Status::Ok) break;
        }
        if (cancel_requested_.load(std::memory_order_acquire)) stats.status=Status::Cancelled;
        else if (stats.status == Status::Ok && audio_stream_) {
            if (audio_stream_->state() == State::Prepared)
                stats.status = start_stream(*audio_stream_, start_deadline(), st, timing.start);
            if (stats.status == Status::Ok) {
                if (duplex) drain_playback(*duplex, *stream_, timeout, st, stats, timing.drain);
                else drain_playback(*playback, *audio_stream_, timeout, st, stats, timing.drain);
            }
        }
    } catch (const std::runtime_error& error) {
        finish();
        if (audio_sink_)
            std::throw_with_nested(std::runtime_error(std::string(error.what()) + " " + stats.frame_counts()));
        throw;
    } catch (...) {
        finish();
        throw;
    }
    finish();
    return stats;
}

RunStats Run::execute(std::uint64_t frames, std::chrono::milliseconds timeout, std::stop_token st,
                      const StepObserver& observe) {
    RunDeadlines timing;
    return execute(frames, timeout, timing, st, observe);
}

RunStats Run::execute(std::uint64_t frames, std::chrono::milliseconds timeout, RunDeadlines& timing,
                      std::stop_token st, const StepObserver& observe) {
    if (!stream_) throw std::logic_error("hardware run is not prepared");
    if (executed_ || !frames || timeout.count()<=0) throw std::invalid_argument("hardware run is single-use and needs positive frames/timeout");
    timing = {};
    executed_=true;
    // A run that drives a device asks for real-time priority on this thread
    // for its duration; offline and fake providers never mark their streams.
    std::optional<realtime::ThreadScope> owner_priority;
    if (drives_device(stream_.get()) || drives_device(audio_stream_.get()))
        owner_priority.emplace(realtime::Role::RunOwner, "hardware run owner thread");
    if (dynamic_cast<CaptureBlockSource*>(boundary_)) return execute_block_capture(frames,timeout,timing,st,observe);
    auto& boundary=static_cast<Boundary&>(*boundary_);
    RunStats stats;
    const auto& r=request();
    if (r.direction==Direction::Capture) return execute_capture(frames,timeout,timing,st,observe);
    const auto prefill = stream_->descriptor().startup_prefill_frames;
    auto* playback = dynamic_cast<FinitePlayback*>(stream_.get());
    std::stop_callback cancel_playback(st, [this] { cancel(); });
    try {
        if (playback) {
            BackendCallGuard guard;
            playback->set_frame_limit(frames);
        } else if (boundary.type_name() == "AudioSink") {
            throw std::invalid_argument("Standalone AudioSink requires finite playback drain support");
        }
        while (stats.graph_frames<frames && !st.stop_requested() && !stream_->cancelled()) {
            auto count=static_cast<std::size_t>(std::min<std::uint64_t>(r.block_frames, frames-stats.graph_frames));
            if (stats.transferred_frames < prefill)
                count = std::min<std::uint64_t>(count, prefill - stats.transferred_frames);
            auto block = block_.bytes().first(count * r.frame_bytes());
            boundary.stage(block, count);
            step_to(stats, stats.graph_frames + count, observe);
            boundary.unstage();
            submit_playback(*stream_, block, std::chrono::steady_clock::now() + timeout,
                            st, stats.transferred_frames, stats, timing.playback, timing.start);
            if (stats.status != Status::Ok) break;
        }
        if (st.stop_requested() || cancel_requested_.load(std::memory_order_acquire)) stats.status=Status::Cancelled;
        else if (stats.status == Status::Ok && stream_->state() == State::Prepared) {
            // A finite run can end before the normal prefill threshold.
            stats.status = start_stream(*stream_, std::chrono::steady_clock::now() + timeout, st, timing.start);
        }
        if (stats.status == Status::Ok && playback)
            drain_playback(*playback, *stream_, timeout, st, stats, timing.drain);
    } catch (...) {
        boundary.on_step_failure(); boundary.unstage(); stream_->stop(); throw;
    }
    boundary.on_step_failure(); boundary.unstage(); stream_->stop();
    stats.emergency_output_frames=stream_->emergency_output_frames();
    return stats;
}
} // namespace s7::hardware
