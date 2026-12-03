// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include <s7/hardware.hpp>
#include <filesystem>
#include <boost/json.hpp>

namespace s7::hardware {
// File-backed scalar capture for the headless host. Never resolves a device.
std::unique_ptr<Provider> audio_replay_provider();
class AudioRecording {
public:
    void begin(const Descriptor&);
    void append(const Transfer&, std::span<const std::byte>);
    void save(const std::filesystem::path& path, const RunStats& result);
private:
    boost::json::object header_;
    std::string chunks_;
    Status last_status_{Status::Ok};
};
std::unique_ptr<Provider> record_audio_provider(std::unique_ptr<Provider>, AudioRecording&);
}
