// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "callback_stream.hpp"
#include <s7/timestamp_continuity.hpp>
#include <s7/hardware_live_run.hpp>
#include <s7/realtime.hpp>
#include <portaudio.h>
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <charconv>
#include <cmath>
#include <mutex>

namespace s7::audio {
using namespace hardware;
namespace {
using hardware::TimestampContinuity;
// native_error of a ContinuityLost found from input timestamps: PortAudio
// set no flag (its flags are bits up to 0x10, so this value is distinct).
constexpr int timestamp_shift = 256;
// PortAudio's API requires process-wide initialize/terminate pairing. This
// guard serializes only that API bookkeeping, never owns devices or graph state.
class Context {
public:
    Context() { std::lock_guard lock(mutex()); check(Pa_Initialize()); }
    ~Context() { std::lock_guard lock(mutex()); Pa_Terminate(); }
    static void check(PaError err) { if (err!=paNoError) throw std::runtime_error(std::string("PortAudio: ")+Pa_GetErrorText(err)); }
private:
    static std::mutex& mutex() { static std::mutex m; return m; }
};
std::string device_label(const PaDeviceInfo& info) {
    const auto* host = Pa_GetHostApiInfo(info.hostApi);
    return std::string(host ? host->name : "PortAudio") + ": " + info.name;
}

PaDeviceIndex select_device(const Request& r) {
    if (r.device=="default") return r.direction==Direction::Capture?Pa_GetDefaultInputDevice():Pa_GetDefaultOutputDevice();
    if (r.device.starts_with("name:")) {
        const auto label = std::string_view(r.device).substr(5);
        const auto count = Pa_GetDeviceCount();
        if (count < 0) Context::check(count);
        PaDeviceIndex match = paNoDevice;
        for (PaDeviceIndex i = 0; i < count; ++i) {
            const auto* info = Pa_GetDeviceInfo(i);
            if (!info || device_label(*info) != label) continue;
            if (match != paNoDevice) throw std::invalid_argument("ambiguous PortAudio device: " + r.device);
            match = i;
        }
        if (match == paNoDevice) throw std::invalid_argument("PortAudio device unavailable: " + r.device);
        return match;
    }
    int value=-1;const auto p=std::from_chars(r.device.data(),r.device.data()+r.device.size(),value);
    if (p.ec!=std::errc{} || p.ptr!=r.device.data()+r.device.size() || value<0)
        throw std::invalid_argument("PortAudio device must be default, an enumeration index or name:<host>: <device>");
    return value;
}
// The default device can be absent too, for example with no microphone connected.
std::string unavailable(const Request& r) {
    return "PortAudio " + std::string(r.direction==Direction::Capture ? "input" : "output") + " device unavailable: " + r.device;
}
Descriptor describe(const Request& r,PaDeviceIndex index) {
    auto d=detail::audio_descriptor(r);
    const auto* info=Pa_GetDeviceInfo(index);
    if (!info) throw std::invalid_argument(unavailable(r));
    d.backend_details["selected_device_index"]=std::to_string(index);
    d.backend_details["selected_device_name"]=info->name;
    d.backend_details["identity_provenance"]="OS enumeration index; physical identity unknown";
    if (const auto* host=Pa_GetHostApiInfo(info->hostApi)) d.backend_details["host_api"]=host->name;
    return d;
}
PaStreamParameters parameters(const Request& r, PaDeviceIndex index) {
    const auto* info=Pa_GetDeviceInfo(index);
    if (!info) throw std::invalid_argument(unavailable(r));
    const bool capture=r.direction==Direction::Capture;
    if (r.channels.size()>static_cast<std::size_t>(capture?info->maxInputChannels:info->maxOutputChannels))
        throw std::invalid_argument("PortAudio channel selection exceeds device capacity");
    PaStreamParameters p{}; p.device=index; p.channelCount=static_cast<int>(r.channels.size());
    p.sampleFormat=r.type==SignalType::F32?paFloat32:r.type==SignalType::I16?paInt16:paInt32;
    p.suggestedLatency=capture?info->defaultLowInputLatency:info->defaultLowOutputLatency;
    if (const auto option = r.options.find("latency_frames"); option != r.options.end()) {
        const auto& text = option->second;
        unsigned frames{};
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), frames);
        if (error != std::errc{} || end != text.data() + text.size() || !frames)
            throw std::invalid_argument("PortAudio latency_frames must be a positive integer");
        p.suggestedLatency = frames / r.rate.to_hz();
    }
    return p;
}

void validate_request(const Request& r) {
    if (r.backend != "portaudio") throw std::invalid_argument("PortAudio backend mismatch");
    detail::validate_audio(r);
    if (std::ranges::any_of(r.options, [](const auto& option) { return option.first != "underrun" && option.first != "latency_frames"; }))
        throw std::invalid_argument("PortAudio supports latency_frames and playback underrun options");
    detail::playback_refill_frames(r);
}

PaStream* open_stream(const PaStreamParameters* input, const PaStreamParameters* output,
                      const Request& r, PaStreamCallback* callback, void* owner) {
    const auto rate = r.rate.to_hz();
    Context::check(Pa_IsFormatSupported(input, output, rate));
    PaStream* stream{};
    Context::check(Pa_OpenStream(&stream, input, output, rate, static_cast<unsigned long>(r.block_frames),
                                 paClipOff | paDitherOff, callback, owner));
    const auto* actual = Pa_GetStreamInfo(stream);
    if (!actual || actual->sampleRate != rate) {
        Pa_CloseStream(stream);
        throw std::invalid_argument("PortAudio negotiated a different nominal rate");
    }
    return stream;
}

DrainResult drain_stream(detail::CallbackStream& endpoint, PaStream* stream, const std::atomic<bool>& completed,
                         Deadline deadline, std::stop_token stop) {
    return endpoint.wait_for_drain(deadline, stop, [&]() -> std::optional<DrainResult> {
        const auto active = Pa_IsStreamActive(stream);
        if (active < 0) return DrainResult{Status::BackendError, active};
        if (!active) return DrainResult{completed.load() ? Status::Ok : Status::Disconnected};
        return std::nullopt;
    });
}

class PaStreamOwner final : public detail::CallbackStream, public FinitePlayback {
public:
    PaStreamOwner(const Request& r,std::shared_ptr<Context> context,PaDeviceIndex index)
        : CallbackStream(describe(r,index)), context_(std::move(context)) {
        const bool capture=r.direction==Direction::Capture;
        if (const auto* host = Pa_GetHostApiInfo(Pa_GetDeviceInfo(index)->hostApi)) host_ = host->type;
        if (capture && host_ == paALSA) input_clock_.emplace(r.rate.to_hz());
        auto p = parameters(r, index);
        stream_ = open_stream(capture ? &p : nullptr, capture ? nullptr : &p, r, &callback, this);
    }
    void set_frame_limit(std::uint64_t frames) override { limit_playback(frames); }
    DrainResult drain_playback(Deadline deadline, std::stop_token stop) override {
        return drain_stream(*this, stream_, completed_, deadline, stop);
    }
    ~PaStreamOwner() override { stop(); if (stream_) Pa_CloseStream(stream_); }
protected:
    Status do_start(Deadline, std::stop_token) override { Context::check(Pa_StartStream(stream_)); return Status::Ok; }
    void do_stop() noexcept override { if (stream_ && Pa_IsStreamStopped(stream_)==0) Pa_AbortStream(stream_); }
private:
    static int callback(const void* in,void* out,unsigned long frames,const PaStreamCallbackTimeInfo* time,
                        PaStreamCallbackFlags flags,void* self) noexcept {
        auto& s=*static_cast<PaStreamOwner*>(self);
        s.promoter_.note_current_thread();
        const bool capture=s.descriptor().actual.direction==Direction::Capture;
        if (capture && (flags&paInputOverflow)) s.fault(Status::Overflow);
        if (capture && (flags&paInputUnderflow)) s.fault(Status::ContinuityLost);
        if (capture && s.input_clock_ && s.input_clock_->observe(time ? time->inputBufferAdcTime : 0.0, frames))
            s.fault(Status::ContinuityLost, timestamp_shift);
        // JACK reports graph-wide xruns, including ones before this stream's
        // first callback. Only subsequent periods can have lost our audio.
        if (!capture && (flags&paOutputUnderflow) && !(s.host_ == paJACK && s.first_callback_))
            s.playback_underflow();
        s.first_callback_ = false;
        if (!capture && (flags&paOutputOverflow)) s.fault(Status::ContinuityLost);
        if (capture) s.capture(in,frames);
        else if (s.playback(out,frames) && s.callback_status() == Status::Ok && !s.cancelled()) {
            // PortAudio 19.7 ALSA drops its PCM queue even on paComplete.
            // Keep supplying silent callback buffers until the host clock
            // reaches the scheduled end of the final graph buffer.
            if (s.host_ == paALSA) {
                if (!time || !std::isfinite(time->outputBufferDacTime) || !std::isfinite(time->currentTime)) {
                    s.fault(Status::BackendError);
                    return paAbort;
                }
                if (!s.tail_end_)
                    s.tail_end_ = std::max(time->currentTime, time->outputBufferDacTime)
                                + static_cast<double>(frames) / s.descriptor().actual.rate.to_hz();
                if (time->currentTime < *s.tail_end_) return paContinue;
            }
            s.completed_.store(true);
            return paComplete;
        }
        return s.cancelled()?paAbort:paContinue;
    }
    PaHostApiTypeId host_{};
    std::optional<TimestampContinuity> input_clock_; // Capture on ALSA only; callback only.
    bool first_callback_{true};
    realtime::Promoter promoter_{realtime::Role::DeviceIo, "PortAudio callback thread"};
    std::optional<PaTime> tail_end_;
    std::atomic<bool> completed_{};
    std::shared_ptr<Context> context_;
    PaStream* stream_{};
};
class DuplexSession;
class DuplexEndpoint final : public detail::CallbackStream {
public:
    DuplexEndpoint(Descriptor descriptor, std::shared_ptr<DuplexSession> session)
        : CallbackStream(std::move(descriptor)), session_(std::move(session)) {}
    ~DuplexEndpoint() override { stop(); }
private:
    Status do_start(Deadline, std::stop_token) override;
    void do_stop() noexcept override;
    std::shared_ptr<DuplexSession> session_;
};

// One native callback owns both ring-buffer handoffs. Endpoint destruction
// closes the stream before either callback target can disappear.
class DuplexSession : public std::enable_shared_from_this<DuplexSession> {
public:
    ~DuplexSession() { close(); }
    DuplexStreams prepare(const Request& input, const Request& output) {
        const auto index = select_device(input);
        if (index != select_device(output)) throw std::invalid_argument("duplex requires one PortAudio device index");
        auto in = describe(input, index);
        auto out = describe(output, index);
        in.session_id = out.session_id = boost::uuids::to_string(boost::uuids::random_generator{}());
        in.clock_id = out.clock_id = "portaudio:stream:" + in.session_id;
        startup_ = output.queue_frames;
        stride_ = output.frame_bytes();
        rate_hz_ = output.rate.to_hz();
        if (const auto* host = Pa_GetHostApiInfo(Pa_GetDeviceInfo(index)->hostApi)) host_ = host->type;
        if (host_ == paALSA) input_clock_.emplace(rate_hz_);
        const auto pi = parameters(input, index);
        const auto po = parameters(output, index);
        stream_ = open_stream(&pi, &po, input, &callback, this);
        const auto* info = Pa_GetStreamInfo(stream_);
        in.backend_details["startup_silence_frames"] = std::to_string(startup_);
        in.backend_details["reported_input_latency_s"] = std::to_string(info->inputLatency);
        in.backend_details["reported_output_latency_s"] = std::to_string(info->outputLatency);
        out.backend_details = in.backend_details;
        auto capture = std::make_unique<DuplexEndpoint>(std::move(in), shared_from_this());
        auto playback = std::make_unique<DuplexEndpoint>(std::move(out), shared_from_this());
        capture_ = capture.get();
        playback_ = playback.get();
        return {std::move(capture), std::move(playback)};
    }
    void limit(std::uint64_t frames) {
        if (!frames || armed_) throw std::logic_error("set a positive duplex frame limit before activation");
        input_left_ = output_left_ = frames;
    }
    void start(Direction direction) {
        if (!stream_ || !input_left_) throw std::logic_error("duplex session is not prepared for a finite run");
        if (direction == Direction::Playback) { armed_ = true; return; }
        if (!armed_) throw std::logic_error("arm duplex playback before capture");
        Context::check(Pa_StartStream(stream_));
    }
    void close() noexcept {
        if (!stream_) return;
        if (Pa_IsStreamStopped(stream_) == 0) Pa_AbortStream(stream_);
        Pa_CloseStream(stream_);
        stream_ = nullptr;
    }
    DrainResult drain(Deadline deadline, std::stop_token stop) {
        if (!stream_) return {Status::Disconnected};
        return drain_stream(*playback_, stream_, completed_, deadline, stop);
    }
private:
    static int callback(const void* in, void* out, unsigned long frames, const PaStreamCallbackTimeInfo* time,
                        PaStreamCallbackFlags flags, void* self) noexcept {
        auto& s = *static_cast<DuplexSession*>(self);
        s.promoter_.note_current_thread();
        return s.process(in, out, frames, time, flags);
    }
    int process(const void* in, void* out, std::size_t frames, const PaStreamCallbackTimeInfo* time,
                PaStreamCallbackFlags flags) noexcept {
        if (!out || frames > std::numeric_limits<std::size_t>::max() / stride_) return fail(Status::BackendError);
        std::memset(out, 0, frames * stride_);
        if (capture_->cancelled() || playback_->cancelled()) return paAbort;
        if (flags & paOutputUnderflow) return fail(Status::Underflow, flags);
        if (flags & paOutputOverflow) return fail(Status::ContinuityLost, flags);
        if (input_clock_ && input_clock_->observe(time ? time->inputBufferAdcTime : 0.0, frames))
            return fail(Status::ContinuityLost, timestamp_shift);
        const auto received = std::min<std::uint64_t>(frames, input_left_);
        if (received) {
            if (flags & paInputOverflow) return fail(Status::Overflow, flags);
            if (flags & paInputUnderflow) return fail(Status::ContinuityLost, flags);
            capture_->capture(in, received);
            if (auto status = capture_->callback_status(); status != Status::Ok) return fail(status);
            input_left_ -= received;
        }
        const auto silence = std::min(frames, startup_);
        startup_ -= silence;
        const auto count = std::min<std::uint64_t>(frames - silence, output_left_);
        if (count) {
            playback_->playback(static_cast<std::byte*>(out) + silence * stride_, count);
            if (auto status = playback_->callback_status(); status != Status::Ok) return fail(status);
            output_left_ -= count;
        }
        if (output_left_) return paContinue;
        // PortAudio 19.7 ALSA drops its PCM queue even on paComplete (as for
        // PaStreamOwner): play silence until the host clock passes the
        // scheduled end of the final graph frames.
        if (host_ == paALSA) {
            if (!time || !std::isfinite(time->outputBufferDacTime) || !std::isfinite(time->currentTime))
                return fail(Status::BackendError);
            if (!tail_end_) tail_end_ = std::max(time->currentTime, time->outputBufferDacTime) + static_cast<double>(frames) / rate_hz_;
            if (time->currentTime < *tail_end_) return paContinue;
        }
        completed_.store(true, std::memory_order_release);
        return paComplete;
    }
    int fail(Status status, PaStreamCallbackFlags flags = 0) noexcept {
        capture_->fault(status, static_cast<int>(flags));
        playback_->fault(status, static_cast<int>(flags));
        return paAbort;
    }
    Context context_;
    PaStream* stream_{};
    DuplexEndpoint *capture_{}, *playback_{};
    std::size_t startup_{}, stride_{};
    double rate_hz_{};
    PaHostApiTypeId host_{};
    std::optional<PaTime> tail_end_; // Callback only.
    std::optional<TimestampContinuity> input_clock_; // ALSA only; callback only.
    std::uint64_t input_left_{}, output_left_{};
    std::atomic<bool> completed_{};
    bool armed_{};
    // Linux: real-time priority for PortAudio's callback thread (Windows hosts set their own).
    realtime::Promoter promoter_{realtime::Role::DeviceIo, "PortAudio duplex callback thread"};
};

Status DuplexEndpoint::do_start(Deadline, std::stop_token) {
    session_->start(descriptor().actual.direction);
    return Status::Ok;
}
void DuplexEndpoint::do_stop() noexcept { session_->close(); }

class PortAudio final : public Provider, public DuplexProvider {
public:
    std::string_view id() const noexcept override { return "portaudio"; }
    std::vector<DeviceInfo> devices() override {
        Context context;
        auto count=Pa_GetDeviceCount(); if (count<0) Context::check(count);
        std::vector<DeviceInfo> result;
        for (PaDeviceIndex i=0;i<count;++i) if (const auto* d=Pa_GetDeviceInfo(i)) {
            result.push_back({"portaudio",std::to_string(i),device_label(*d),
                "OS enumeration index; unstable between runs",d->maxInputChannels?Support::Supported:Support::Unsupported,
                d->maxOutputChannels?Support::Supported:Support::Unsupported});
        }
        return result;
    }
    DuplexStreams prepare_duplex(const Request& input, const Request& output) override {
        validate_request(input);
        validate_request(output);
        if (input.direction != Direction::Capture || output.direction != Direction::Playback ||
            input.rate != output.rate || input.device != output.device)
            throw std::invalid_argument("duplex requires matching input/output device and rate");
        if (output.queue_frames < input.block_frames)
            throw std::invalid_argument("duplex playback queue must hold one input callback period");
        if (detail::playback_refill_frames(output))
            throw std::invalid_argument("duplex monitoring requires strict underrun reporting");
        if (!session_.expired()) throw std::logic_error("duplex session already prepared");
        auto session = std::make_shared<DuplexSession>();
        auto endpoints = session->prepare(input, output);
        session_ = session;
        return endpoints;
    }
    void set_frame_limit(std::uint64_t frames) override {
        auto session = session_.lock();
        if (!session) throw std::logic_error("no duplex session");
        session->limit(frames);
    }
    DrainResult drain_playback(Deadline deadline, std::stop_token stop) override {
        auto session = session_.lock();
        return session ? session->drain(deadline, stop) : DrainResult{Status::Disconnected};
    }
    std::unique_ptr<Stream> prepare(const Request& r) override {
        validate_request(r);
        auto context=std::make_shared<Context>();
        const auto index=select_device(r);
        return std::make_unique<PaStreamOwner>(r,std::move(context),index);
    }
private:
    std::weak_ptr<DuplexSession> session_;
};
}
std::vector<AudioInputDevice> portaudio_inputs() {
    Context context;
    const auto count = Pa_GetDeviceCount();
    if (count < 0) Context::check(count);
    std::vector<AudioInputDevice> devices;
    for (PaDeviceIndex i = 0; i < count; ++i) {
        const auto* info = Pa_GetDeviceInfo(i);
        if (info && info->maxInputChannels > 0) {
            devices.push_back({"portaudio", std::to_string(i), device_label(*info),
                static_cast<unsigned>(info->maxInputChannels)});
        }
    }
    return devices;
}

std::unique_ptr<Provider> portaudio_provider() { return std::make_unique<PortAudio>(); }
} // namespace s7::audio
