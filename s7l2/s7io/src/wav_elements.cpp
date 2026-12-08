// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "wav_elements.hpp"
#include <boost/endian/buffers.hpp>
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <cstdint>
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#endif

namespace s7::io {
namespace {
using namespace boost::endian;
using Sample = little_int16_buf_t;
constexpr std::size_t block_frames = 256;

template<class T>
void read_field(std::istream& file, T& field) {
    if (!file.read(reinterpret_cast<char*>(&field), sizeof(field)))
        throw std::runtime_error("Truncated WAV field");
}

struct Chunk {
    std::array<char,4> id;
    little_uint32_buf_t size;
    std::string_view name() const { return {id.data(), id.size()}; }
};

struct Format {
    little_uint16_buf_t encoding, channels;
    little_uint32_buf_t rate, byte_rate;
    little_uint16_buf_t align, bits;
};
static_assert(sizeof(Chunk) == 8 && sizeof(Format) == 16 && sizeof(Sample) == 2);

class WavElement : public Element {
public:
    std::optional<Rate> declared_rate() const override { return Rate{rate_, 1}; }
protected:
    WavElement(std::string_view name, const ElementCreationContext& ctx)
        : Element(name, true), path_(ctx.get_string("file_path")) {
        const auto channels = ctx.get_int("channels");
        const auto rate = ctx.get_int("sample_rate_hz");
        if (path_.empty() || channels < 1 || channels > 2 || rate <= 0 ||
            rate > UINT32_MAX / (channels * 2))
            throw std::invalid_argument("WAV requires a file path, mono or stereo channels and a valid integer sample rate");
        channels_ = static_cast<unsigned>(channels);
        rate_ = static_cast<std::uint32_t>(rate);
    }
    std::filesystem::path path_;
    unsigned channels_;
    std::uint32_t rate_;
    std::array<Sample, block_frames * 2> block_;
};

class WavSource final : public WavElement {
public:
    explicit WavSource(const ElementCreationContext& ctx) : WavElement("WavSource", ctx) {
        for (unsigned ch = 0; ch < channels_; ++ch)
            register_output(ch, ch ? "ch1" : "ch0", SignalType::I16, &output_[ch]);
    }
    void step() override {
        if (failed_) throw std::runtime_error("Cannot resume failed WAV input");
        if (repeat_) { repeat_ = false; return; }
        try {
            if (!file_.is_open()) open();
            if (index_ == buffered_) {
                if (!remaining_) throw std::runtime_error("WavSource reached end of WAV data");
                buffered_ = std::min<std::size_t>(remaining_, block_frames);
                if (!file_.read(reinterpret_cast<char*>(block_.data()), buffered_ * channels_ * sizeof(Sample)))
                    throw std::runtime_error("Truncated WAV sample data");
                remaining_ -= buffered_;
                index_ = 0;
            }
            for (unsigned ch = 0; ch < channels_; ++ch)
                output_[ch] = block_[index_ * channels_ + ch].value();
            ++index_;
        } catch (...) { failed_ = true; throw; }
    }
    void on_step_repeats() noexcept override { repeat_ = true; }
private:
    void open() {
        file_.open(path_, std::ios::binary | std::ios::ate);
        if (!file_) throw std::runtime_error("Cannot open WAV input: " + path_.string());
        const auto length = file_.tellg();
        file_.seekg(0);
        Chunk riff;
        std::array<char,4> wave;
        read_field(file_, riff);
        read_field(file_, wave);
        if (riff.name() != "RIFF" || std::string_view(wave.data(), 4) != "WAVE" || riff.size.value() < 4)
            throw std::runtime_error("Expected RIFF/WAVE input");
        const std::int64_t end = 8LL + riff.size.value();
        if (length < end) throw std::runtime_error("Truncated WAV RIFF payload");
        std::streamoff data_at = -1;
        bool found_format = false;
        for (std::int64_t pos = 12; pos < end;) {
            if (end - pos < 8) throw std::runtime_error("Truncated WAV chunk header");
            Chunk chunk;
            read_field(file_, chunk);
            const auto size = chunk.size.value();
            const auto next = pos + 8 + size + (size % 2);
            if (next > end) throw std::runtime_error("Truncated WAV chunk payload");
            if (chunk.name() == "fmt ") {
                if (found_format || size < sizeof(Format)) throw std::runtime_error("Invalid WAV format chunk");
                Format fmt;
                read_field(file_, fmt);
                if (fmt.encoding.value() != 1 || fmt.bits.value() != 16 || fmt.channels.value() != channels_ ||
                    fmt.rate.value() != rate_ || fmt.align.value() != channels_ * 2 || fmt.byte_rate.value() != rate_ * channels_ * 2)
                    throw std::runtime_error("WAV format must match the declared PCM16 channels and rate");
                found_format = true;
            } else if (chunk.name() == "data") {
                if (data_at >= 0 || size % (channels_ * 2)) throw std::runtime_error("Invalid WAV data chunk or partial frame");
                data_at = pos + 8;
                remaining_ = size / (channels_ * 2);
            }
            file_.seekg(next);
            pos = next;
        }
        if (!found_format || data_at < 0) throw std::runtime_error("WAV requires fmt and data chunks");
        file_.seekg(data_at);
    }
    std::ifstream file_;
    std::array<std::int16_t,2> output_{};
    std::size_t remaining_{}, index_{}, buffered_{};
    bool failed_{}, repeat_{};
};

class WavSink final : public WavElement {
public:
    explicit WavSink(const ElementCreationContext& ctx) : WavElement("WavSink", ctx) {
        const auto frames = ctx.get_int("frame_count");
        if (frames <= 0 || frames > (UINT32_MAX - 36) / (channels_ * 2))
            throw std::invalid_argument("WAV frame count exceeds PCM RIFF bounds or is zero");
        frames_ = static_cast<std::uint32_t>(frames);
        for (unsigned ch = 0; ch < channels_; ++ch)
            register_input(ch, ch ? "ch1" : "ch0", SignalType::I16, nullptr);
    }
    ~WavSink() override {
        if (temporary_.empty()) return;
        file_.close();
        std::error_code ignored;
        std::filesystem::remove(temporary_, ignored);
    }
    void on_step_repeats() noexcept override { failed_ = true; }
    void step() override {
        if (failed_ || written_ == frames_) throw std::runtime_error("WavSink cannot append to a failed or completed capture");
        if (!file_.is_open()) open();
        const auto index = written_ % block_frames;
        for (unsigned ch = 0; ch < channels_; ++ch)
            block_[index * channels_ + ch] = read_input<std::int16_t>(ch);
        ++written_;
        if (index + 1 == block_frames || written_ == frames_) {
            file_.write(reinterpret_cast<const char*>(block_.data()), (index + 1) * channels_ * sizeof(Sample));
            if (!file_) throw std::runtime_error("Failed to write WAV samples");
        }
        if (written_ == frames_) {
            file_.close();
            if (!file_) throw std::runtime_error("Failed to close WAV output");
            std::filesystem::rename(temporary_, path_);
            temporary_.clear();
        }
    }
private:
    void open() {
        auto temp = path_;
        temp += "." + boost::uuids::to_string(boost::uuids::random_generator{}()) + ".tmp";
#if defined(_WIN32)
        // MinGW's libstdc++ refuses std::ios::noreplace for a wide-character
        // path, so create the file exclusively first, then open it.
        const int created = _wopen(temp.c_str(), _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
        if (created >= 0) {
            _close(created);
            file_.open(temp, std::ios::binary);
            if (!file_) {
                std::error_code ignored;
                std::filesystem::remove(temp, ignored);
            }
        }
#else
        file_.open(temp, std::ios::binary | std::ios::noreplace);
#endif
        if (!file_) throw std::runtime_error("Cannot create WAV output: " + path_.string());
        temporary_ = std::move(temp);
        const std::uint32_t bytes = frames_ * channels_ * 2;
        const Chunk riff{{'R','I','F','F'}, little_uint32_buf_t(36 + bytes)};
        const Chunk fmt{{'f','m','t',' '}, little_uint32_buf_t(16)};
        const Format format{little_uint16_buf_t(1), little_uint16_buf_t(channels_), little_uint32_buf_t(rate_),
                            little_uint32_buf_t(rate_ * channels_ * 2), little_uint16_buf_t(channels_ * 2), little_uint16_buf_t(16)};
        const Chunk data{{'d','a','t','a'}, little_uint32_buf_t(bytes)};
        file_.write(reinterpret_cast<const char*>(&riff), sizeof(riff));
        file_.write("WAVE", 4);
        file_.write(reinterpret_cast<const char*>(&fmt), sizeof(fmt));
        file_.write(reinterpret_cast<const char*>(&format), sizeof(format));
        file_.write(reinterpret_cast<const char*>(&data), sizeof(data));
        if (!file_) throw std::runtime_error("Failed to write WAV header");
    }
    std::ofstream file_;
    std::filesystem::path temporary_;
    std::uint32_t frames_{}, written_{};
    bool failed_{};
};
}

void register_wav_elements(ElementRegistry& registry, const ElementMetadataLibrary& metadata) {
    if (!registry.find("WavSource"))
        registry.register_element(ElementDescriptor("WavSource", [](const ElementCreationContext& ctx) {
            return std::make_unique<WavSource>(ctx);
        }, metadata.at("WavSource")));
    if (!registry.find("WavSink"))
        registry.register_element(ElementDescriptor("WavSink", [](const ElementCreationContext& ctx) {
            return std::make_unique<WavSink>(ctx);
        }, metadata.at("WavSink")));
}
}
