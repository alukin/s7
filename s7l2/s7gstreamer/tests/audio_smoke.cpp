// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Provider-level GS-A1/GS-X checks through the external module loader.
#include <s7/hardware_plugin.hpp>

#include <cassert>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace s7::hardware;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {
fs::path work;

void require(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error("check failed: " + what);
}

template <class F>
std::string error_of(F&& f) {
    try { f(); } catch (const std::exception& e) { return e.what(); }
    return {};
}

Request request(Direction direction, std::string pipeline, std::vector<std::string> channels = {"0", "1"}) {
    Request r;
    r.backend = "gstreamer";
    r.device = "smoke";
    r.direction = direction;
    r.type = s7::SignalType::I16;
    r.channels = std::move(channels);
    r.block_frames = 7;
    r.queue_frames = 32;
    r.options = {{"pipeline", std::move(pipeline)}};
    return r;
}

std::vector<std::int16_t> samples(std::size_t frames) {
    std::vector<std::int16_t> v(frames * 2);
    for (std::size_t i = 0; i < v.size(); ++i) v[i] = static_cast<std::int16_t>(i * 977 % 65536 - 32768);
    return v;
}

fs::path write_pcm(const std::string& name, const std::vector<std::int16_t>& v) {
    const auto path = work / name;
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(v.data()),
                                                static_cast<std::streamsize>(v.size() * 2));
    return path;
}

std::string parse_source(const fs::path& path) {
    return "filesrc location=" + path.string() + " blocksize=28 ! queue ! rawaudioparse use-sink-caps=false format=pcm "
           "pcm-format=s16le sample-rate=48000 num-channels=2";
}

void refused_fragments(Provider& p) {
    const auto capture = [&](std::string pipeline, std::vector<std::string> ch = {"0", "1"}) {
        return error_of([&] { p.prepare(request(Direction::Capture, std::move(pipeline), std::move(ch))); });
    };
    require(capture("audiotestsrc ! audioconvert").find("conversion requires explicit permission") != std::string::npos,
            "converter refused without permission");
    // Only core and plugins-base elements here: CI installs no other plugin set.
    require(capture("audiotestsrc ! tee").find("not permitted") != std::string::npos, "unlisted element refused");
    require(capture("nosuchs7element").find("nosuchs7element") != std::string::npos, "missing element named");
    require(capture("audiotestsrc", {"1", "0"}).find("interleaved order") != std::string::npos, "channel order refused");
    require(capture("filesink location=x").find("source pad") != std::string::npos, "sink used as source refused");
    auto r = request(Direction::Capture, "audiotestsrc");
    r.options["latency"] = "1";
    require(error_of([&] { p.prepare(r); }).find("unknown GStreamer audio option") != std::string::npos, "unknown option refused");
    r = request(Direction::Capture, "audiotestsrc");
    r.options.clear();
    require(error_of([&] { p.prepare(r); }).find("requires option \"pipeline\"") != std::string::npos, "pipeline required");
    // A converter named explicitly is accepted and reported.
    r = request(Direction::Capture, "audiotestsrc ! audioconvert");
    r.options["allow_conversion"] = "true";
    auto s = p.prepare(r);
    require(s->descriptor().conversion == Support::Supported &&
            s->descriptor().backend_details.at("explicit_conversion") == "audioconvert", "explicit conversion reported");
}

// Preparing changes no pipeline state: a missing file is found only at start.
void prepare_opens_nothing(Provider& p) {
    auto s = p.prepare(request(Direction::Capture, parse_source(work / "absent.s16")));
    require(s->state() == State::Prepared, "prepared without activation");
    const auto error = error_of([&] { static_cast<void>(s->start(Deadline::max())); });
    require(!error.empty() && s->state() == State::Faulted, "start reports the missing resource: " + error);
    auto& duplex = dynamic_cast<DuplexProvider&>(p);
    const auto live = error_of([&] {
        duplex.prepare_duplex(request(Direction::Capture, "audiotestsrc is-live=true"), request(Direction::Playback, "fakesink"));
    });
    require(live.find("exactly one pipewiresrc") != std::string::npos, "live duplex refused before activation: " + live);
}

void partial_capture(Provider& p) {
    const auto input = samples(17);
    auto s = p.prepare(request(Direction::Capture, parse_source(write_pcm("partial.s16", input))));
    require(s->descriptor().native_format.find("S16LE") != std::string::npos, "application caps recorded");
    assert(s->start(Deadline::max())==Status::Ok);
    std::vector<std::int16_t> got;
    std::array<std::int16_t, 14> block{};
    std::size_t stamped = 0;
    while (true) {
        const auto t = s->read(std::as_writable_bytes(std::span(block)), 3, Clock::now() + 2s);
        if (t.status == Status::Disconnected) {
            require(t.frames == 0, "EOS returns no frames");
            break;
        }
        require(t.status == Status::Ok && t.frames >= 1 && t.frames <= 3, "partial read bounded");
        require(t.first_frame * 2 == got.size(), "software position counts delivered frames");
        if (t.time) {
            require(t.time->domain == "gstreamer-buffer-pts", "timestamp domain is PTS");
            require(t.time->nanoseconds == static_cast<std::int64_t>(t.first_frame * 1'000'000'000ull / 48000), "PTS of first frame");
            ++stamped;
        }
        got.insert(got.end(), block.begin(), block.begin() + 2 * t.frames);
    }
    require(got == input, "capture preserved every sample and channel order");
    require(stamped >= 2, "buffer-start transfers carry PTS");
}

void finite_playback(Provider& p) {
    const auto input = samples(17);
    const auto out = work / "playback.s16";
    auto s = p.prepare(request(Direction::Playback, "filesink location=" + out.string()));
    auto& finite = dynamic_cast<FinitePlayback&>(*s);
    finite.set_frame_limit(17);
    std::size_t sent = 0;
    while (sent < 17) {
        const auto n = std::min<std::size_t>(5, 17 - sent);
        if (s->state() == State::Prepared && sent >= s->descriptor().startup_prefill_frames) assert(s->start(Deadline::max())==Status::Ok);
        const auto t = s->write(std::as_bytes(std::span(input).subspan(2 * sent, 2 * n)), n, Clock::now() + 1s);
        require(t.status == Status::Ok && t.frames >= 1, "playback accepted frames");
        sent += t.frames;
    }
    if (s->state() == State::Prepared) assert(s->start(Deadline::max())==Status::Ok);
    require(finite.drain_playback(Clock::now() + 2s, {}).status == Status::Ok, "drain ends with downstream EOS");
    s->stop();
    std::ifstream file(out, std::ios::binary);
    std::vector<std::int16_t> got(input.size() + 1);
    file.read(reinterpret_cast<char*>(got.data()), static_cast<std::streamsize>(got.size() * 2));
    got.resize(static_cast<std::size_t>(file.gcount()) / 2);
    require(got == input, "playback wrote the exact accepted frames");

    auto early = p.prepare(request(Direction::Playback, "fakesink"));
    dynamic_cast<FinitePlayback&>(*early).set_frame_limit(17);
    assert(early->start(Deadline::max())==Status::Ok);
    early->write(std::as_bytes(std::span(input).first(10)), 5, Clock::now() + 1s);
    require(dynamic_cast<FinitePlayback&>(*early).drain_playback(Clock::now() + 1s, {}).status == Status::Underflow,
            "drain before the frame limit is an underflow");
}

void duplex_session_lifetime(Provider& provider) {
    auto& duplex = dynamic_cast<DuplexProvider&>(provider);
    const auto capture = request(Direction::Capture, "audiotestsrc num-buffers=1");
    const auto playback = request(Direction::Playback, "fakesink");
    const auto expect_prepared = [&] {
        const auto error = error_of([&] { duplex.prepare_duplex(capture, playback); });
        require(error.find("already prepared") != std::string::npos, "one duplex pair at a time: " + error);
    };

    auto first = duplex.prepare_duplex(capture, playback);
    const auto session = first.capture->descriptor().session_id;
    expect_prepared();
    duplex.set_frame_limit(17);
    first.playback.reset();
    expect_prepared();
    first.capture.reset();

    const auto next = duplex.prepare_duplex(capture, playback);
    require(next.playback->descriptor().session_id != session, "a released pair can be replaced by a new session");
    duplex.set_frame_limit(4);
}

// A source that opens but never delivers: timeout, then cancellation.
void stalled_capture(Provider& p) {
    const auto fifo = work / "stall.fifo";
    require(mkfifo(fifo.c_str(), 0600) == 0, "fifo");
    std::jthread writer([&](std::stop_token stop) {
        const int fd = open(fifo.c_str(), O_WRONLY);
        while (!stop.stop_requested()) std::this_thread::sleep_for(5ms);
        if (fd >= 0) close(fd);
    });
    auto s = p.prepare(request(Direction::Capture, parse_source(fifo)));
    assert(s->start(Deadline::max())==Status::Ok);
    std::array<std::int16_t, 14> block{};
    auto begin = Clock::now();
    auto t = s->read(std::as_writable_bytes(std::span(block)), 7, Clock::now() + 200ms);
    require(t.status == Status::Timeout && t.frames == 0, "stalled read times out");
    require(Clock::now() - begin < 1s, "timeout honours the deadline");
    std::jthread canceller([&] {
        std::this_thread::sleep_for(100ms);
        s->cancel();
    });
    begin = Clock::now();
    t = s->read(std::as_writable_bytes(std::span(block)), 7, Clock::now() + 10s);
    require(t.status == Status::Cancelled, "cancel interrupts a stalled read");
    require(Clock::now() - begin < 2s, "cancellation is prompt");
    // filesrc stays in read() until the writer closes: the stop is left behind
    // after its grace period, and finishes once the writer has gone.
    begin = Clock::now();
    s->stop();
    require(Clock::now() - begin < 1500ms, "stop bounded while the source is blocked in read()");
    writer.request_stop();
    writer.join();
}

// filesrc opening a FIFO without a writer blocks in open(). Start honours its
// deadline, cancel() and the stop token, and releases the source (GS-X).
bool fifo_has_reader(const fs::path& fifo) {
    const int fd = open(fifo.c_str(), O_WRONLY | O_NONBLOCK); // ENXIO without a reader.
    if (fd < 0) return false;
    close(fd);
    return true;
}

void blocked_start(Provider& p) {
    const auto fifo = work / "no-writer.fifo"; // Never a regular file: see gs_a1.py stalled().
    require(mkfifo(fifo.c_str(), 0600) == 0, "fifo");
    const auto check = [&](const char* how, Status want, auto&& start) {
        auto s = p.prepare(request(Direction::Capture, parse_source(fifo)));
        require(s->descriptor().start_interruptible == Support::Supported, "start declared interruptible");
        const auto begin = Clock::now();
        const auto status = start(*s);
        const auto took = Clock::now() - begin;
        require(status == want, std::string(how) + ": start returned " + to_string(status));
        require(took < 1500ms, std::string(how) + ": start returned promptly");
        require(s->state() == (want == Status::Timeout ? State::Stopped : State::Faulted),
                std::string(how) + ": the stream is stopped");
        require(!fifo_has_reader(fifo), std::string(how) + ": the source released the FIFO");
        return took;
    };
    const auto took = check("deadline", Status::Timeout, [](Stream& s) { return s.start(Clock::now() + 300ms); });
    require(took >= 300ms, "start waited until its deadline");
    check("cancel", Status::Cancelled, [](Stream& s) {
        std::jthread canceller([&] { std::this_thread::sleep_for(200ms); s.cancel(); });
        return s.start(Deadline::max());
    });
    check("stop token", Status::Cancelled, [](Stream& s) {
        std::stop_source stop;
        std::jthread canceller([&] { std::this_thread::sleep_for(200ms); stop.request_stop(); });
        return s.start(Deadline::max(), stop.get_token());
    });
    fs::remove(fifo);
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 2) {
        std::cerr << "usage: s7gst_audio_smoke <provider-module>\n";
        return 2;
    }
    work = fs::temp_directory_path() / ("s7gst-audio-" + std::to_string(getpid()));
    fs::create_directories(work);
    {
        ProviderModule module(argv[1]);
        require(!module.create("pipewire"), "module ignores other backends");
        auto provider = module.create("gstreamer");
        require(provider && provider->id() == "gstreamer" && dynamic_cast<DuplexProvider*>(provider.get()),
                "module creates the duplex provider");
        bool filesrc = false, converter = false;
        for (const auto& d : provider->devices()) {
            filesrc |= d.selector == "filesrc";
            converter |= d.selector == "audioconvert";
        }
        require(filesrc && !converter, "discovery lists permitted factories only");
        refused_fragments(*provider);
        prepare_opens_nothing(*provider);
        partial_capture(*provider);
        finite_playback(*provider);
        duplex_session_lifetime(*provider);
        stalled_capture(*provider);
        blocked_start(*provider);
    }
    { ProviderModule again(argv[1]); require(static_cast<bool>(again.create("gstreamer")), "module reloads"); }
    fs::remove_all(work);
    std::cout << "GStreamer audio provider checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    if (!work.empty()) fs::remove_all(work);
    return 1;
}
