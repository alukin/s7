// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "capture_replay.hpp"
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
    throw std::invalid_argument("unsupported capture recording status");
}

Recording load(const Request& request, const CaptureProfile& profile) {
    if (request.direction != Direction::Capture || request.type != profile.type)
        throw std::invalid_argument("capture type differs from replay profile");
    std::ifstream input(request.device, std::ios::binary);
    if (!input) throw std::invalid_argument("cannot open capture recording: " + request.device);
    std::string bytes(recording_limit+1, '\0');
    input.read(bytes.data(), bytes.size());
    if (input.bad() || input.gcount() > static_cast<std::streamsize>(recording_limit))
        throw std::invalid_argument("capture recording read error or exceeds 4 MiB");
    bytes.resize(input.gcount());
    const auto json = parse_json(bytes);
    const auto& root = json.as_object();
    if (field(root, "document_kind") != profile.document_kind || root.at("format_version").as_int64() != 1 ||
        field(root, "sample_type") != signal_type_info(profile.type).name)
        throw std::invalid_argument("unsupported capture recording format");
    const auto& rate = root.at("frame_rate").as_array();
    if (rate.size() != 2 || Rate::reduced(rate[0].to_number<std::uint64_t>(), rate[1].to_number<std::uint64_t>()) != request.rate)
        throw std::invalid_argument("capture recording rate mismatch");
    std::vector<std::string> channels;
    for (const auto& c : root.at("channels").as_array()) channels.emplace_back(c.as_string());
    if (channels != request.channels) throw std::invalid_argument("capture recording channel layout mismatch");

    Recording recording;
    auto& d = recording.descriptor;
    d.actual = request;
    d.session_id = field(root, "stream_id");
    if (d.session_id.empty()) throw std::invalid_argument("capture recording requires a stream ID");
    d.segment = root.at("segment").to_number<std::uint64_t>();
    d.clock_id = field(root, "clock_domain");
    d.timestamps = Support::Unknown;
    d.backend_details["recorded_backend"] = field(root, "source_backend");
    d.backend_details["recorded_device"] = field(root, "source_device");
    if (profile.type == SignalType::C32) {
        if (field(root, "component_order") != "IQ")
            throw std::invalid_argument("I/Q recording requires IQ component order");
        const auto& options = root.at("requested_options").as_object();
        if (options.size() != request.options.size()) throw std::invalid_argument("I/Q recording settings mismatch");
        for (const auto& [key, value] : request.options)
            if (!options.contains(key) || field(options, key.c_str()) != value)
                throw std::invalid_argument("I/Q recording settings mismatch");
        for (const auto& [key, value] : root.at("readbacks").as_object()) {
            if (!key.starts_with("channel.")) throw std::invalid_argument("invalid I/Q channel readback key");
            d.backend_details.emplace(std::string(key), std::string(value.as_string()));
        }
        d.amplitude = field(root, "amplitude");
        d.native_format = field(root, "native_format");
    }
    const auto components = request.frame_bytes()/sizeof(float);
    std::uint64_t position = 0;
    Status previous = Status::Ok;
    for (const auto& value : root.at("chunks").as_array()) {
        const auto& obj = value.as_object();
        if (previous != Status::Ok) throw std::invalid_argument("capture recording has data after terminal chunk");
        if (obj.at("first_frame").to_number<std::uint64_t>() != position)
            throw std::invalid_argument("capture recording software frame position mismatch");
        Chunk chunk{{}, chunk_status(field(obj, "status")), obj.at("native_error").to_number<int>(), {}};
        if (const auto* stamp = obj.if_contains("timestamp"); stamp && !stamp->is_null()) {
            const auto& t = stamp->as_object();
            chunk.timestamp = Timestamp{t.at("nanoseconds").to_number<std::int64_t>(), field(t, "domain"), field(t, "origin")};
            if (chunk.timestamp->domain.empty() || chunk.timestamp->origin.empty())
                throw std::invalid_argument("capture recording timestamp requires domain and origin");
            d.timestamps = Support::Supported;
        }
        const auto& samples = obj.at("samples").as_array();
        if (samples.size()%components || (samples.empty() && chunk.status == Status::Ok))
            throw std::invalid_argument("capture recording requires complete interleaved frames");
        chunk.samples.reserve(samples.size());
        for (const auto& sample : samples) {
            const auto f = sample.to_number<float>();
            if (!std::isfinite(f)) throw std::invalid_argument("capture recording requires finite F32 samples");
            chunk.samples.push_back(f);
        }
        position += samples.size()/components;
        previous = chunk.status;
        recording.chunks.push_back(std::move(chunk));
    }
    if (recording.chunks.empty()) throw std::invalid_argument("empty capture recording");
    return recording;
}

class ReplayStream final : public Stream {
public:
    explicit ReplayStream(Recording recording)
        : Stream(std::move(recording.descriptor)), chunks_(std::move(recording.chunks)) {}
private:
    Status do_start(Deadline, std::stop_token) override { return Status::Ok; }
    void do_stop() noexcept override {}
    Transfer do_read(std::span<std::byte> buffer, std::size_t frames, Deadline, std::stop_token) override {
        if (index_ == chunks_.size()) throw std::runtime_error("capture recording reached end of segment");
        const auto& chunk = chunks_[index_];
        const auto components = descriptor().actual.frame_bytes()/sizeof(float);
        const auto count = std::min(frames, (chunk.samples.size()-offset_)/components);
        Transfer result{count, Status::Ok, 0, offset_ == 0 ? chunk.timestamp : std::nullopt};
        if (count) std::memcpy(buffer.data(), chunk.samples.data()+offset_, count*components*sizeof(float));
        offset_ += count*components;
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
    explicit ReplayProvider(CaptureProfile profile) : profile_(profile) {}
    std::string_view id() const noexcept override { return profile_.replay_backend; }
    std::vector<DeviceInfo> devices() override { return {}; }
    std::unique_ptr<Stream> prepare(const Request& request) override {
        return std::make_unique<ReplayStream>(load(request, profile_));
    }
private:
    CaptureProfile profile_;
};
}
std::unique_ptr<Provider> replay_provider(CaptureProfile profile) { return std::make_unique<ReplayProvider>(profile); }
namespace {
class RecordingStream final : public Stream {
public:
    RecordingStream(std::unique_ptr<Stream> source, CaptureRecording& recording)
        : Stream(source->descriptor()), source_(std::move(source)), recording_(recording) {
        recording_.begin(descriptor());
    }
    void cancel() noexcept override { Stream::cancel(); source_->cancel(); }
private:
    Status do_start(Deadline deadline, std::stop_token stop) override { return source_->start(deadline, stop); }
    void do_stop() noexcept override { source_->stop(); }
    Transfer do_read(std::span<std::byte> buffer, std::size_t frames, Deadline deadline, std::stop_token stop) override {
        const auto result = source_->read(buffer, frames, deadline, stop);
        recording_.append(result, buffer.first(result.frames * descriptor().actual.frame_bytes()));
        return result;
    }
    std::unique_ptr<Stream> source_;
    CaptureRecording& recording_;
};

class RecordingProvider final : public Provider {
public:
    RecordingProvider(std::unique_ptr<Provider> source, CaptureRecording& recording)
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
    CaptureRecording& recording_;
};
}

std::unique_ptr<Provider> record_capture_provider(std::unique_ptr<Provider> source, CaptureRecording& recording) {
    return std::make_unique<RecordingProvider>(std::move(source), recording);
}

void CaptureRecording::begin(const Descriptor& d) {
    const auto& r = d.actual;
    if ((r.type != SignalType::F32 && r.type != SignalType::C32) || r.direction != Direction::Capture)
        throw std::invalid_argument("recording requires F32 or C32 capture");
    boost::json::array channels;
    for (const auto& c : r.channels) channels.emplace_back(c);
    const auto provenance = [&](const char* key, const std::string& fallback) {
        auto it = d.backend_details.find(key);
        return it == d.backend_details.end() ? fallback : it->second;
    };
    const auto profile = r.type == SignalType::C32 ? iq_capture : audio_capture;
    header_ = {{"document_kind", profile.document_kind}, {"format_version", 1}, {"sample_type", signal_type_info(r.type).name},
               {"channels", std::move(channels)}, {"frame_rate", {r.rate.numerator, r.rate.denominator}},
               {"stream_id", d.session_id}, {"segment", d.segment}, {"clock_domain", d.clock_id},
               {"source_backend", provenance("recorded_backend", r.backend)},
               {"source_device", provenance("recorded_device", r.device)}};
    if (r.type == SignalType::C32) {
        header_["component_order"] = "IQ";
        header_["requested_options"] = boost::json::value_from(r.options);
        auto& readbacks = header_["readbacks"].emplace_object();
        for (const auto& [key, value] : d.backend_details)
            if (key.starts_with("channel.")) readbacks[key] = value;
        header_["amplitude"] = d.amplitude;
        header_["native_format"] = d.native_format;
    }
}

void CaptureRecording::append(const Transfer& transfer, std::span<const std::byte> bytes) {
    if (bytes.size()/sizeof(float) > recording_limit/sizeof(float))
        throw std::runtime_error("capture recording chunk exceeds 4 MiB");
    boost::json::array samples;
    samples.reserve(bytes.size()/sizeof(float));
    for (std::size_t i = 0; i < bytes.size(); i += sizeof(float)) {
        float value;
        std::memcpy(&value, bytes.data()+i, sizeof(value));
        if (!std::isfinite(value)) throw std::runtime_error("capture recording requires finite F32 samples");
        samples.emplace_back(double(value));
    }
    boost::json::value timestamp;
    if (transfer.time) timestamp = {{"nanoseconds", transfer.time->nanoseconds}, {"domain", transfer.time->domain},
                                    {"origin", transfer.time->origin}};
    const auto status = transfer.status == Status::Ok && !transfer.frames ? Status::BackendError : transfer.status;
    const auto chunk = boost::json::serialize(boost::json::object{{"first_frame", transfer.first_frame}, {"samples", std::move(samples)},
        {"status", to_string(status)}, {"native_error", transfer.native_error}, {"timestamp", std::move(timestamp)}});
    if (chunks_.size()+chunk.size()+1 > recording_limit) throw std::runtime_error("capture recording exceeds 4 MiB");
    if (!chunks_.empty()) chunks_ += ',';
    chunks_ += chunk;
    last_status_ = status;
}

void CaptureRecording::save(const std::filesystem::path& path, const RunStats& result) {
    if (last_status_ == Status::Ok && result.status != Status::Ok)
        append(Transfer{0, result.status, result.transferred_frames, {}, result.native_error}, {});
    if (chunks_.empty()) throw std::runtime_error("no capture transfers to record");
    auto text = boost::json::serialize(header_);
    text.pop_back();
    text += ",\"chunks\":[" + chunks_ + "]}\n";
    if (text.size() > recording_limit) throw std::runtime_error("capture recording exceeds 4 MiB");
#if defined(_WIN32)
    // The MinGW filebuf may reject noreplace even on a fresh destination.
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        throw std::system_error(GetLastError(), std::system_category(), "cannot create new capture recording");
    DWORD written = 0;
    const bool complete = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr)
                       && written == text.size();
    const bool closed = CloseHandle(file);
    if (!complete || !closed) {
#else
    std::ofstream file(path, std::ios::binary | std::ios::noreplace);
    if (!file) throw std::runtime_error("cannot create new capture recording: " + path.string());
    file.write(text.data(), text.size());
    file.close();
    if (!file) {
#endif
        std::error_code ec;
        std::filesystem::remove(path, ec);
        throw std::runtime_error("failed to write capture recording");
    }
}
}
