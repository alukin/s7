// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "audio_replay.hpp"
#include <s7/json_parse.hpp>
#include <cmath>
#include <cstring>
#include <fstream>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace s7::hardware {
namespace {
constexpr std::size_t recording_limit = 4*1024*1024;
struct Chunk {
    std::vector<float> samples;
    Status status;
    int native_error;
    std::optional<Timestamp> timestamp;
};
struct Recording {
    Descriptor descriptor;
    std::vector<Chunk> chunks;
};

std::string field(const boost::json::object& object, const char* name) {
    return std::string(object.at(name).as_string());
}

Status chunk_status(std::string_view name) {
    for (const auto status : {Status::Ok, Status::Overflow, Status::Disconnected, Status::ContinuityLost,
                              Status::Cancelled, Status::Timeout, Status::Busy, Status::BackendError, Status::Unsupported,
                              Status::InvalidConfiguration, Status::Underflow})
        if (name == to_string(status)) return status;
    throw std::invalid_argument("unsupported audio recording status");
}

Recording load(const Request& request) {
    if (request.direction != Direction::Capture || request.type != SignalType::F32)
        throw std::invalid_argument("audio-replay requires F32 capture");
    std::ifstream input(request.device, std::ios::binary);
    if (!input) throw std::invalid_argument("cannot open audio recording: " + request.device);
    std::string bytes(recording_limit+1, '\0');
    input.read(bytes.data(), bytes.size());
    if (input.bad() || input.gcount() > static_cast<std::streamsize>(recording_limit))
        throw std::invalid_argument("audio recording read error or exceeds 4 MiB");
    bytes.resize(input.gcount());
    const auto json = parse_json(bytes);
    const auto& root = json.as_object();
    if (field(root, "document_kind") != "s7.audio_capture" || root.at("format_version").as_int64() != 1 ||
        field(root, "sample_type") != "F32")
        throw std::invalid_argument("unsupported audio recording format");
    const auto& rate = root.at("frame_rate").as_array();
    if (rate.size() != 2 || Rate::reduced(rate[0].to_number<std::uint64_t>(), rate[1].to_number<std::uint64_t>()) != request.rate)
        throw std::invalid_argument("audio recording rate mismatch");
    std::vector<std::string> channels;
    for (const auto& c : root.at("channels").as_array()) channels.emplace_back(c.as_string());
    if (channels != request.channels) throw std::invalid_argument("audio recording channel layout mismatch");

    Recording recording;
    auto& d = recording.descriptor;
    d.actual = request;
    d.session_id = field(root, "stream_id");
    if (d.session_id.empty()) throw std::invalid_argument("audio recording requires a stream ID");
    d.segment = root.at("segment").to_number<std::uint64_t>();
    d.clock_id = field(root, "clock_domain");
    d.timestamps = Support::Unknown;
    d.backend_details["recorded_backend"] = field(root, "source_backend");
    d.backend_details["recorded_device"] = field(root, "source_device");
    std::uint64_t position = 0;
    Status previous = Status::Ok;
    for (const auto& value : root.at("chunks").as_array()) {
        const auto& obj = value.as_object();
        if (previous != Status::Ok) throw std::invalid_argument("audio recording has data after terminal chunk");
        if (obj.at("first_frame").to_number<std::uint64_t>() != position)
            throw std::invalid_argument("audio recording software frame position mismatch");
        Chunk chunk{{}, chunk_status(field(obj, "status")), obj.at("native_error").to_number<int>(), {}};
        if (const auto* stamp = obj.if_contains("timestamp"); stamp && !stamp->is_null()) {
            const auto& t = stamp->as_object();
            chunk.timestamp = Timestamp{t.at("nanoseconds").to_number<std::int64_t>(), field(t, "domain"), field(t, "origin")};
            if (chunk.timestamp->domain.empty() || chunk.timestamp->origin.empty())
                throw std::invalid_argument("audio recording timestamp requires domain and origin");
            d.timestamps = Support::Supported;
        }
        const auto& samples = obj.at("samples").as_array();
        if (samples.size()%channels.size() || (samples.empty() && chunk.status == Status::Ok))
            throw std::invalid_argument("audio recording requires complete interleaved frames");
        chunk.samples.reserve(samples.size());
        for (const auto& sample : samples) {
            const auto f = sample.to_number<float>();
            if (!std::isfinite(f)) throw std::invalid_argument("audio recording requires finite F32 samples");
            chunk.samples.push_back(f);
        }
        position += samples.size()/channels.size();
        previous = chunk.status;
        recording.chunks.push_back(std::move(chunk));
    }
    if (recording.chunks.empty()) throw std::invalid_argument("empty audio recording");
    return recording;
}

class ReplayStream final : public Stream {
public:
    explicit ReplayStream(Recording recording)
        : Stream(std::move(recording.descriptor)), chunks_(std::move(recording.chunks)) {}
private:
    void do_start() override {}
    void do_stop() noexcept override {}
    Transfer do_read(std::span<std::byte> buffer, std::size_t frames, Deadline, std::stop_token) override {
        if (index_ == chunks_.size()) throw std::runtime_error("audio recording reached end of segment");
        const auto& chunk = chunks_[index_];
        const auto channels = descriptor().actual.channels.size();
        const auto count = std::min(frames, (chunk.samples.size()-offset_)/channels);
        Transfer result{count, Status::Ok, 0, offset_ == 0 ? chunk.timestamp : std::nullopt};
        if (count) std::memcpy(buffer.data(), chunk.samples.data()+offset_, count*channels*sizeof(float));
        offset_ += count*channels;
        if (offset_ == chunk.samples.size()) {
            result.status = chunk.status;
            result.native_error = chunk.native_error;
            ++index_;
            offset_ = 0;
        }
        return result;
    }
    std::vector<Chunk> chunks_;
    std::size_t index_{}, offset_{};
};

class ReplayProvider final : public Provider {
public:
    std::string_view id() const noexcept override { return "audio-replay"; }
    std::vector<DeviceInfo> devices() override { return {}; }
    std::unique_ptr<Stream> prepare(const Request& request) override {
        return std::make_unique<ReplayStream>(load(request));
    }
};
}
std::unique_ptr<Provider> audio_replay_provider() { return std::make_unique<ReplayProvider>(); }
namespace {
class RecordingStream final : public Stream {
public:
    RecordingStream(std::unique_ptr<Stream> source, AudioRecording& recording)
        : Stream(source->descriptor()), source_(std::move(source)), recording_(recording) {
        recording_.begin(descriptor());
    }
    void cancel() noexcept override { Stream::cancel(); source_->cancel(); }
private:
    void do_start() override { source_->start(); }
    void do_stop() noexcept override { source_->stop(); }
    Transfer do_read(std::span<std::byte> buffer, std::size_t frames, Deadline deadline, std::stop_token stop) override {
        const auto result = source_->read(buffer, frames, deadline, stop);
        recording_.append(result, buffer.first(result.frames * descriptor().actual.frame_bytes()));
        return result;
    }
    std::unique_ptr<Stream> source_;
    AudioRecording& recording_;
};

class RecordingProvider final : public Provider {
public:
    RecordingProvider(std::unique_ptr<Provider> source, AudioRecording& recording)
        : source_(std::move(source)), recording_(recording) {}
    std::string_view id() const noexcept override { return source_->id(); }
    std::vector<DeviceInfo> devices() override { return source_->devices(); }
    std::unique_ptr<Stream> prepare(const Request& r) override {
        auto stream = source_->prepare(r);
        if (!stream) throw std::runtime_error("capture provider returned no stream");
        return std::make_unique<RecordingStream>(std::move(stream), recording_);
    }
private:
    std::unique_ptr<Provider> source_;
    AudioRecording& recording_;
};
}

std::unique_ptr<Provider> record_audio_provider(std::unique_ptr<Provider> source, AudioRecording& recording) {
    return std::make_unique<RecordingProvider>(std::move(source), recording);
}

void AudioRecording::begin(const Descriptor& d) {
    const auto& r = d.actual;
    if (r.type != SignalType::F32 || r.direction != Direction::Capture)
        throw std::invalid_argument("audio recording requires F32 capture");
    boost::json::array channels;
    for (const auto& c : r.channels) channels.emplace_back(c);
    const auto provenance = [&](const char* key, const std::string& fallback) {
        auto it = d.backend_details.find(key);
        return it == d.backend_details.end() ? fallback : it->second;
    };
    header_ = {{"document_kind", "s7.audio_capture"}, {"format_version", 1}, {"sample_type", "F32"},
               {"channels", std::move(channels)}, {"frame_rate", {r.rate.numerator, r.rate.denominator}},
               {"stream_id", d.session_id}, {"segment", d.segment}, {"clock_domain", d.clock_id},
               {"source_backend", provenance("recorded_backend", r.backend)},
               {"source_device", provenance("recorded_device", r.device)}};
}

void AudioRecording::append(const Transfer& transfer, std::span<const std::byte> bytes) {
    if (bytes.size()/sizeof(float) > recording_limit/sizeof(float))
        throw std::runtime_error("audio recording chunk exceeds 4 MiB");
    boost::json::array samples;
    samples.reserve(bytes.size()/sizeof(float));
    for (std::size_t i = 0; i < bytes.size(); i += sizeof(float)) {
        float value;
        std::memcpy(&value, bytes.data()+i, sizeof(value));
        if (!std::isfinite(value)) throw std::runtime_error("audio recording requires finite F32 samples");
        samples.emplace_back(double(value));
    }
    boost::json::value timestamp;
    if (transfer.time) timestamp = {{"nanoseconds", transfer.time->nanoseconds}, {"domain", transfer.time->domain},
                                    {"origin", transfer.time->origin}};
    const auto status = transfer.status == Status::Ok && !transfer.frames ? Status::BackendError : transfer.status;
    const auto chunk = boost::json::serialize(boost::json::object{{"first_frame", transfer.first_frame}, {"samples", std::move(samples)},
        {"status", to_string(status)}, {"native_error", transfer.native_error}, {"timestamp", std::move(timestamp)}});
    if (chunks_.size()+chunk.size()+1 > recording_limit) throw std::runtime_error("audio recording exceeds 4 MiB");
    if (!chunks_.empty()) chunks_ += ',';
    chunks_ += chunk;
    last_status_ = status;
}

void AudioRecording::save(const std::filesystem::path& path, const RunStats& result) {
    if (last_status_ == Status::Ok && result.status != Status::Ok)
        append(Transfer{0, result.status, result.transferred_frames, {}, result.native_error}, {});
    if (chunks_.empty()) throw std::runtime_error("no capture transfers to record");
    auto text = boost::json::serialize(header_);
    text.pop_back();
    text += ",\"chunks\":[" + chunks_ + "]}\n";
    if (text.size() > recording_limit) throw std::runtime_error("audio recording exceeds 4 MiB");
#if defined(_WIN32)
    // The MinGW filebuf may reject noreplace even on a fresh destination.
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        throw std::system_error(GetLastError(), std::system_category(), "cannot create new audio recording");
    DWORD written = 0;
    const bool complete = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr)
                       && written == text.size();
    const bool closed = CloseHandle(file);
    if (!complete || !closed) {
#else
    std::ofstream file(path, std::ios::binary | std::ios::noreplace);
    if (!file) throw std::runtime_error("cannot create new audio recording: " + path.string());
    file.write(text.data(), text.size());
    file.close();
    if (!file) {
#endif
        std::error_code ec;
        std::filesystem::remove(path, ec);
        throw std::runtime_error("failed to write audio recording");
    }
}
}
