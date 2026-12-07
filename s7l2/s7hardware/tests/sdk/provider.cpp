// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include <s7/hardware_plugin.hpp>
#include <thread>
#include <cstring>
namespace hw=s7::hardware;
class Stream final : public hw::Stream, public hw::FinitePlayback {
public:
    explicit Stream(hw::Request r):hw::Stream([&]{hw::Descriptor d;d.actual=std::move(r);d.session_id="sdk-session";d.clock_id="sdk-clock";
        if (d.actual.device == "br-s-iq") {
            d.amplitude = "signed code divided by 2048";
            d.native_format = "fixture CI12";
            d.backend_details["channel.0.frequency_hz"] = "99999999";
            d.backend_details["channel.0.sample_rate_hz"] = "2400000.5";
        }
        return d;}()){}
    void set_frame_limit(std::uint64_t frames) override { limit_ = frames; }
    hw::DrainResult drain_playback(hw::Deadline, std::stop_token) override {
        return limit_ == 17 ? hw::DrainResult{} : hw::DrainResult{hw::Status::InvalidConfiguration};
    }
    std::uint64_t limit_{};
    ~Stream() override {stop();}
    hw::Status do_start(hw::Deadline d, std::stop_token st) override {
        const auto& device = descriptor().actual.device;
        if (device == "br-a-stuck-start") std::this_thread::sleep_for(std::chrono::seconds(60)); // Ignores cancellation.
        if (device == "br-a-slow-start") { // Waits for a peer that never comes, within the deadline.
            while (!cancelled() && !st.stop_requested() && std::chrono::steady_clock::now() < d)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return cancelled() || st.stop_requested() ? hw::Status::Cancelled : hw::Status::Timeout;
        }
        return hw::Status::Ok;
    }
    void do_stop() noexcept override {}
    std::size_t position_{};
    hw::Transfer do_read(std::span<std::byte> buffer,std::size_t requested,hw::Deadline d,std::stop_token st) override {
        const auto& r = descriptor().actual;
        const bool iq = r.device == "br-s-iq";
        if (r.device == "br-a-stereo" || iq) {
            if (r.direction != hw::Direction::Capture ||
                r.type != (iq ? s7::SignalType::C32 : s7::SignalType::F32) || r.channels.size() != (iq ? 1u : 2u))
                return {0,hw::Status::InvalidConfiguration};
            const auto count = std::min(requested, std::size_t{3});
            const auto first = position_;
            for (std::size_t i = 0; i < count; ++i, ++position_) {
                const float frame[] = {float(position_%8)/8, -float(position_%4)/4};
                std::memcpy(buffer.data()+i*sizeof(frame), frame, sizeof(frame));
            }
            return {count, hw::Status::Ok, first, hw::Timestamp{static_cast<std::int64_t>(first)*1000,
                    "sdk-test-clock", "fixture arrival"}};
        }
        while(!cancelled() && !st.stop_requested() && std::chrono::steady_clock::now()<d)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return {0,cancelled()||st.stop_requested()?hw::Status::Cancelled:hw::Status::Timeout,0,{}};
    }
};
class Provider final : public hw::Provider, public hw::DuplexProvider {
public:
    hw::DuplexStreams prepare_duplex(const hw::Request& capture, const hw::Request& playback) override {
        return {std::make_unique<Stream>(capture), std::make_unique<Stream>(playback)};
    }
    hw::DrainResult drain_playback(hw::Deadline, std::stop_token) override { return {hw::Status::Timeout, 23}; }
    std::string_view id() const noexcept override {return "sdk-test";}
    std::vector<hw::DeviceInfo> devices() override { // A driver name with a line break and a tab (issue #31).
        return {{"sdk-test", "br-a-stereo", "Headset (@bthhfenum.sys,#2;%1 Hands-Free%0\r\n;(RZ)\tx)", "fixture"}};
    }
    std::unique_ptr<hw::Stream> prepare(const hw::Request& r) override {return std::make_unique<Stream>(r);}
};
extern "C" hw::Provider* s7_hardware_provider_v2(const char* backend) {
    return backend && std::string_view(backend)=="sdk-test"?new Provider:nullptr;
}
