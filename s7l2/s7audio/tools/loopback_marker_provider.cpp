// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Opt-in laboratory provider for analog loopback latency (AU02/A6). It wraps
// the duplex session of the backend named by the "backend" option (portaudio,
// the default, pipewire, or gstreamer: the s7gstreamer provider module named
// by the "gstreamer_module" option) on the diagram's capture and playback
// devices.
// Physical output 0 carries a reference chirp once per second; physical
// output 1 carries graph output 0. With cables from each output to the input
// of the same channel, capture channel 0 receives the reference and capture
// channel 1 the reference after it passed through the graph. Both use one
// hardware clock, so the marker offset between the capture channels is the
// analog input-to-output latency through S7. Graph output 1 is discarded.
//
// Records go to $S7_LOOPBACK_BENCH_DIR: capture.i16 (stereo), output.i16
// (both physical output channels), marker.i16 and service.ns (per playback
// block: from the matching capture read's return to the write's return).
// Storage is allocated before the stream starts; transfers only copy.
#include <s7/audio.hpp>
#include <s7/hardware_plugin.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace hw = s7::hardware;
namespace {
constexpr std::string_view backend_id = "loopback-marker";
constexpr std::size_t rate = 48000, marker_frames = 4800, headroom = 1 << 20;

struct Bench {
    using Clock = std::chrono::steady_clock;
    std::vector<std::array<std::int16_t, 2>> capture, output;
    std::vector<std::int64_t> service;
    std::array<std::int16_t, marker_frames> marker{};
    std::size_t read{}, written{}, dropped{};
    std::vector<Clock::time_point> read_done; // Ring of capture-return times by block.
    std::filesystem::path folder;
    Bench() {
        const char* dir = std::getenv("S7_LOOPBACK_BENCH_DIR");
        if (!dir || !*dir) throw std::invalid_argument("loopback-marker requires S7_LOOPBACK_BENCH_DIR");
        folder = dir;
        if (!std::filesystem::is_directory(folder)) throw std::invalid_argument("S7_LOOPBACK_BENCH_DIR is not a directory");
        // Hann-windowed 500 Hz to 19.5 kHz chirp, 100 ms, about -32 dBFS.
        for (std::size_t i = 0; i < marker.size(); ++i) {
            const double t = double(i) / rate;
            marker[i] = static_cast<std::int16_t>(
                800 * (.5 - .5 * std::cos(2 * std::numbers::pi * double(i) / (marker_frames - 1))) *
                std::sin(2 * std::numbers::pi * (500 * t + 95000 * t * t)));
        }
    }
    void reserve(std::uint64_t frames, std::size_t block) {
        capture.assign(frames + headroom, {});
        output.assign(frames + headroom, {});
        service.reserve((frames + headroom) / block + 1);
        read_done.assign((frames + headroom) / block + 2, {});
    }
    std::int16_t reference(std::size_t at) const {
        const auto phase = at % rate;
        return at >= rate && phase < marker.size() ? marker[phase] : 0;
    }
    void save() const {
        auto dump = [&](const char* name, const auto& values, std::size_t n) {
            std::ofstream f(folder / name, std::ios::binary);
            f.write(reinterpret_cast<const char*>(values.data()), static_cast<std::streamsize>(n * sizeof(values[0])));
            if (!f) throw std::runtime_error("cannot write loopback bench record");
        };
        dump("capture.i16", capture, std::min(read, capture.size()));
        dump("output.i16", output, std::min(written, output.size()));
        dump("service.ns", service, service.size());
        dump("marker.i16", marker, marker.size());
        std::ofstream(folder / "bench.json") << "{\"capture_frames\":" << read << ",\"output_frames\":" << written
                                             << ",\"unrecorded_frames\":" << dropped << "}\n";
    }
};

class BenchStream final : public hw::Stream {
public:
    BenchStream(std::unique_ptr<hw::Stream> real, const hw::Request& requested, Bench& bench)
        : hw::Stream([&] { auto d = real->descriptor(); d.actual = requested; return d; }()),
          real_(std::move(real)), bench_(bench), stereo_(requested.block_frames) {}
    ~BenchStream() override { stop(); }
    void cancel() noexcept override { hw::Stream::cancel(); real_->cancel(); }
    std::uint64_t emergency_output_frames() const noexcept override { return real_->emergency_output_frames(); }

protected:
    hw::Status do_start(hw::Deadline d, std::stop_token s) override { return real_->start(d, s); }
    void do_stop() noexcept override { real_->stop(); }
    hw::Transfer do_read(std::span<std::byte> buffer, std::size_t n, hw::Deadline d, std::stop_token s) override {
        auto& b = bench_;
        auto r = real_->read(std::as_writable_bytes(std::span(stereo_)), n, d, s);
        const auto block = descriptor().actual.block_frames;
        const auto at = b.read / block;
        if (at < b.read_done.size()) b.read_done[at] = Bench::Clock::now();
        std::memcpy(buffer.data(), stereo_.data(), r.frames * sizeof(stereo_[0]));
        for (std::size_t i = 0; i < r.frames; ++i, ++b.read)
            if (b.read < b.capture.size()) b.capture[b.read] = stereo_[i]; else ++b.dropped;
        return r;
    }
    hw::Transfer do_write(std::span<const std::byte> buffer, std::size_t n, hw::Deadline d, std::stop_token s) override {
        auto& b = bench_;
        for (std::size_t i = 0; i < n; ++i) {
            stereo_[i][0] = b.reference(b.written + i);
            std::memcpy(&stereo_[i][1], buffer.data() + i * 2 * sizeof(std::int16_t), sizeof(std::int16_t));
        }
        auto r = real_->write(std::as_bytes(std::span(stereo_)), n, d, s);
        const auto first = b.written;
        for (std::size_t i = 0; i < r.frames; ++i, ++b.written)
            if (b.written < b.output.size()) b.output[b.written] = stereo_[i]; else ++b.dropped;
        // Startup silence precedes capture; time only blocks that follow a read.
        const auto block = descriptor().actual.block_frames;
        if (b.read && first + r.frames == b.read + startup_ && r.frames) {
            const auto at = (b.read - 1) / block;
            if (at < b.read_done.size() && b.service.size() < b.service.capacity())
                b.service.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(
                    Bench::Clock::now() - b.read_done[at]).count());
        }
        if (!b.read) startup_ = b.written;
        return r;
    }

private:
    std::unique_ptr<hw::Stream> real_;
    Bench& bench_;
    std::vector<std::array<std::int16_t, 2>> stereo_;
    std::size_t startup_{};
};

class Provider final : public hw::Provider, public hw::DuplexProvider {
public:
    ~Provider() override {
        try { bench_.save(); } catch (...) {}
    }
    std::string_view id() const noexcept override { return backend_id; }
    std::vector<hw::DeviceInfo> devices() override { return s7::audio::provider("portaudio")->devices(); }
    std::unique_ptr<hw::Stream> prepare(const hw::Request&) override {
        throw std::invalid_argument("loopback-marker requires a same-rate duplex AudioSource and AudioSink");
    }
    hw::DuplexStreams prepare_duplex(const hw::Request& capture, const hw::Request& playback) override {
        for (const auto* r : {&capture, &playback})
            if (r->type != s7::SignalType::I16 || r->channels.size() != 2 || r->rate.to_hz() != double(rate))
                throw std::invalid_argument("loopback-marker requires stereo I16 at 48 kHz");
        if (capture.block_frames != playback.block_frames)
            throw std::invalid_argument("loopback-marker requires equal capture and playback blocks");
        auto backend = [](const hw::Request& r) {
            const auto option = r.options.find("backend");
            return option == r.options.end() ? std::string("portaudio") : option->second;
        };
        const auto name = backend(capture);
        if (name != backend(playback) || (name != "portaudio" && name != "pipewire" && name != "gstreamer"))
            throw std::invalid_argument("loopback-marker backend option must be portaudio, pipewire or gstreamer on both ends");
        if (name == "gstreamer") {
            const auto path = capture.options.find("gstreamer_module");
            if (path == capture.options.end())
                throw std::invalid_argument("loopback-marker gstreamer backend needs the gstreamer_module option");
            module_.emplace(path->second);
            real_ = module_->create(name);
            if (!real_) throw std::invalid_argument("module provides no gstreamer backend: " + path->second);
        } else {
            real_ = s7::audio::provider(name);
        }
        duplex_ = dynamic_cast<hw::DuplexProvider*>(real_.get());
        if (!duplex_) throw std::invalid_argument("duplex support is unavailable for " + name + " in this build");
        auto physical = [&](hw::Request r) {
            r.backend = name;
            r.options.erase("backend");
            r.options.erase("gstreamer_module");
            return r;
        };
        auto streams = duplex_->prepare_duplex(physical(capture), physical(playback));
        block_ = capture.block_frames;
        return {std::make_unique<BenchStream>(std::move(streams.capture), capture, bench_),
                std::make_unique<BenchStream>(std::move(streams.playback), playback, bench_)};
    }
    void set_frame_limit(std::uint64_t n) override {
        bench_.reserve(n, block_);
        if (!duplex_) throw std::logic_error("no duplex session");
        duplex_->set_frame_limit(n);
    }
    hw::DrainResult drain_playback(hw::Deadline d, std::stop_token s) override {
        return duplex_ ? duplex_->drain_playback(d, s) : hw::DrainResult{hw::Status::Disconnected};
    }

private:
    Bench bench_;
    std::optional<hw::ProviderModule> module_; // Outlives real_.
    std::unique_ptr<hw::Provider> real_;
    hw::DuplexProvider* duplex_{};
    std::size_t block_{256};
};
} // namespace

extern "C" hw::Provider* s7_hardware_provider_v2(const char* backend) {
    return backend && std::string_view(backend) == backend_id ? new Provider : nullptr;
}
