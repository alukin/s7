// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// GS-A2 checks that need no device: the xrun policy, the playback deadline
// rule, and every live duplex refusal made before PipeWire is contacted.
#include "live_audio.hpp"

#include <s7/hardware_plugin.hpp>

#include <gst/gst.h>

#include <cmath>
#include <iostream>

using namespace s7::hardware;
using namespace s7gst;

namespace {
void require(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error("check failed: " + what);
}
template <class F>
std::string error_of(F&& f) {
    try { f(); } catch (const std::exception& e) { return e.what(); }
    return {};
}

void rules() {
    require(parse_xrun_policy("warn") == XrunPolicy::Warn && parse_xrun_policy("fault") == XrunPolicy::Fault,
            "policy values");
    require(!error_of([] { parse_xrun_policy("ignore"); }).empty(), "unknown policy refused");
    // LeadMonitor at 48 kHz: learns over 12000 frames (0.25 s), floor 24 frames.
    LeadMonitor m(48000.0);
    double jitter[] = {-13.0, 7.0, 0.0, 11.0, -5.0, 3.0};
    std::uint64_t n = 0;
    for (; n < 12000 / 256; ++n) require(m.observe(-140.0 + jitter[n % 6], 256, 64) == 0.0, "learning reports nothing");
    require(!m.calibrated(), "still learning at 11776 frames");
    require(m.observe(-140.0, 256, 64) == 0.0 && m.calibrated(), "learning ends at 12032 frames");
    require(m.calibrated() && std::abs(m.baseline() + 140.0) < 4.0, "baseline is the median lead");
    require(m.tolerance() >= 24.0 && m.tolerance() < 60.0, "tolerance from jitter, at least 0.5 ms");
    require(m.observe(-140.0 - m.tolerance() + 1.0, 256, 64) == 0.0, "dip within tolerance not reported");
    require(m.observe(-140.0 - 300.0, 256, 64) > 290.0, "late buffer reported with its dip");
    require(m.observe(-140.0 + 500.0, 256, 64) == 0.0, "a larger lead is never a gap");
    require(m.observe(-440.0, 256, 64) == 0.0, "a kept shift is reported once");
    require(m.observe(-440.0 - 300.0, 256, 64) > 290.0, "a further shortfall is reported again");
    LeadMonitor big(48000.0); // A 1024-frame cycle: the quarter-cycle floor rules.
    for (int i = 0; i < 12; ++i) big.observe(-140.0, 1024, 1024);
    require(big.calibrated() && big.tolerance() == 256.0, "quarter-cycle tolerance");
    require(big.observe(-140.0 - 250.0, 1024, 1024) == 0.0 && big.observe(-140.0 - 260.0, 1024, 1024) > 0.0,
            "dip beyond a quarter cycle reported");
    LeadMonitor buffered(48000.0);
    buffered.set_startup_slack(192.0);
    for (int i = 0; i < 47; ++i) buffered.observe(-140.0, 256, 256);
    require(buffered.calibrated() && buffered.tolerance() == 192.0, "estimated startup reserve is part of the tolerance");
    require(buffered.observe(-222.0, 256, 256) == 0.0, "late arrival still within the reserve");
    require(buffered.observe(-396.0, 256, 256) == 256.0, "late arrival beyond the reserve");
    WarningCounter w("test");
    for (int i = 0; i < 12; ++i) w.add(64, "detail");
    require(w.events() == 12 && w.frames() == 768, "warnings counted");
}

Request request(Direction direction, std::string pipeline, std::string device = "alsa_card.test") {
    Request r;
    r.backend = "gstreamer";
    r.device = std::move(device);
    r.direction = direction;
    r.type = s7::SignalType::F32;
    r.channels = {"0", "1"};
    r.block_frames = 64;
    r.queue_frames = 256;
    r.options = {{"pipeline", std::move(pipeline)}};
    return r;
}

void refusals(DuplexProvider& duplex, Provider& provider) {
    const std::string src = "pipewiresrc target-object=in", sink = "pipewiresink target-object=out";
    const auto refused = [&](Request in, Request out, const std::string& expect) {
        const auto error = error_of([&] { duplex.prepare_duplex(in, out); });
        require(error.find(expect) != std::string::npos, "expected \"" + expect + "\", got \"" + error + "\"");
    };
    using D = Direction;
    refused(request(D::Capture, "audiotestsrc is-live=true"), request(D::Playback, "fakesink"), "exactly one pipewiresrc");
    refused(request(D::Capture, src + " ! queue"), request(D::Playback, sink), "exactly one pipewiresrc");
    refused(request(D::Capture, src), request(D::Playback, "fakesink"), "exactly one pipewiresrc");
    refused(request(D::Capture, src + " keepalive-time=10"), request(D::Playback, sink), "keepalive-time");
    refused(request(D::Capture, src + " resend-last=true"), request(D::Playback, sink), "resend-last");
    refused(request(D::Capture, src + " autoconnect=false"), request(D::Playback, sink), "autoconnect");
    refused(request(D::Capture, "pipewiresrc path=5"), request(D::Playback, sink), "deprecated path");
    refused(request(D::Capture, src), request(D::Playback, sink + " slave-method=resample"), "slave-method");
    refused(request(D::Capture, src), request(D::Playback, sink + " mode=provide"), "mode");
    auto big = request(D::Capture, src);
    big.block_frames = 128;
    big.queue_frames = 256;
    auto small = request(D::Playback, sink);
    small.queue_frames = 64;
    refused(big, small, "playback queue");
    refused(request(D::Capture, src, "default"), request(D::Playback, sink, "default"), "explicit PipeWire device");
    auto bogus = request(D::Capture, src);
    bogus.options["xrun"] = "ignore";
    refused(bogus, request(D::Playback, sink), "xrun option must be");
    // xrun belongs to live duplex only.
    auto single = request(D::Capture, "audiotestsrc");
    single.options["xrun"] = "warn";
    require(error_of([&] { provider.prepare(single); }).find("only to live duplex") != std::string::npos,
            "xrun refused on a single endpoint");
    auto finite = request(D::Capture, "audiotestsrc num-buffers=1");
    finite.options["xrun"] = "fault";
    refused(finite, request(D::Playback, "fakesink"), "only to live duplex");
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 2) {
        std::cerr << "usage: s7gst_live_smoke <provider-module>\n";
        return 2;
    }
    rules();
    gst_init(nullptr, nullptr);
    GstElementFactory* factories[] = {gst_element_factory_find("pipewiresrc"), gst_element_factory_find("pipewiresink")};
    const bool pipewire_elements = factories[0] && factories[1];
    for (auto* f : factories)
        if (f) gst_object_unref(f);
    if (pipewire_elements) {
        ProviderModule module(argv[1]);
        auto provider = module.create("gstreamer");
        require(provider != nullptr, "module creates the provider");
        refusals(dynamic_cast<DuplexProvider&>(*provider), *provider);
    } else {
        std::cout << "PipeWire GStreamer elements missing: live refusal checks skipped\n";
    }
    std::cout << "GStreamer live duplex checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
