// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include <s7/hardware.hpp>
#include <filesystem>
#include <boost/json.hpp>

namespace s7::hardware {
// File-backed scalar capture for the headless host. Never resolves a device.
struct CaptureProfile {
    const char* boundary;
    SignalType type;
    const char* replay_backend;
    const char* document_kind;
};
inline constexpr CaptureProfile audio_capture{"AudioSource", SignalType::F32, "audio-replay", "s7.audio_capture"};
inline constexpr CaptureProfile iq_capture{"SdrSource", SignalType::C32, "iq-replay", "s7.iq_capture"};
std::unique_ptr<Provider> replay_provider(CaptureProfile);
class CaptureRecording {
public:
    void begin(const Descriptor&);
    void append(const Transfer&, std::span<const std::byte>);
    void save(const std::filesystem::path& path, const RunStats& result);
private:
    boost::json::object header_;
    std::string chunks_;
    Status last_status_{Status::Ok};
};
std::unique_ptr<Provider> record_capture_provider(std::unique_ptr<Provider>, CaptureRecording&);
}
