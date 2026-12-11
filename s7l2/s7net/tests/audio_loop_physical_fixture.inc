// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
// Channel 0 emits a chirp once per second. Channel 1 plays the network EQ
// output.
struct Bench {
  using Clock = std::chrono::steady_clock;
  std::vector<std::array<int16_t, 2>> capture;
  std::vector<int16_t> output;
  std::vector<int64_t> times;
  std::array<int16_t, 4800> pulse{};
  size_t read{}, written{};
  Clock::time_point begin;
  Bench(size_t n) : capture(n), output(n) {
    times.reserve(n / 64);
    for (size_t i = 0; i < pulse.size(); ++i) {
      double t = i / 48000.;
      pulse[i] = 800 * (.5 - .5 * std::cos(2 * std::numbers::pi * i / 4799)) *
                 std::sin(2 * std::numbers::pi * (500 * t + 19000 * t * t));
    }
  }
  void save() {
    std::filesystem::path p(std::getenv("S7_TEST_AUDIO_OUTPUT_DIR"));
    auto dump = [&](auto name, auto &values, size_t n) {
      std::ofstream f(p / name, std::ios::binary);
      f.write(reinterpret_cast<const char *>(values.data()),
              n * sizeof(values[0]));
      require(f.good(), "cannot write bench record");
    };
    dump("capture.i16", capture, read);
    dump("output.i16", output, written);
    dump("service.ns", times, times.size());
    dump("marker.i16", pulse, pulse.size());
  }
};
class BenchStream final : public hardware::Stream {
  std::unique_ptr<hardware::Stream> real;
  Bench &b;
  std::vector<std::array<int16_t, 2>> stereo;

public:
  BenchStream(std::unique_ptr<hardware::Stream> ep, hardware::Request r,
              Bench &bench)
      : Stream([&] {
          auto d = ep->descriptor();
          d.actual = r;
          return d;
        }()),
        real(std::move(ep)), b(bench), stereo(r.block_frames) {}
  hardware::Status do_start(hardware::Deadline d, std::stop_token s) override {
    return real->start(d, s);
  }
  void do_stop() noexcept override { real->stop(); }
  uint64_t emergency_output_frames() const noexcept override {
    return real->emergency_output_frames();
  }
  hardware::Transfer do_read(std::span<std::byte> buf, size_t n,
                             hardware::Deadline d, std::stop_token s) override {
    auto r = real->read(std::as_writable_bytes(std::span(stereo)), n, d, s);
    b.begin = Bench::Clock::now();
    for (size_t i = 0; i < r.frames; ++i) {
      memcpy(buf.data() + 2 * i, &stereo[i][0], 2);
      b.capture[b.read++] = stereo[i];
    }
    return r;
  }
  hardware::Transfer do_write(std::span<const std::byte> buf, size_t n,
                              hardware::Deadline d,
                              std::stop_token s) override {
    for (size_t i = 0; i < n; ++i) {
      size_t at = b.written + i, phase = at % 48000;
      stereo[i][0] = at >= 48000 && phase < b.pulse.size() ? b.pulse[phase] : 0;
      memcpy(&stereo[i][1], buf.data() + 2 * i, 2);
    }
    auto r = real->write(std::as_bytes(std::span(stereo)), n, d, s);
    for (size_t i = 0; i < r.frames; ++i)
      b.output[b.written++] = stereo[i][1];
    if (b.written == b.read)
      b.times.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(
                            Bench::Clock::now() - b.begin)
                            .count());
    return r;
  }
};
class BenchDevice final : public hardware::Provider,
                          public hardware::DuplexProvider {
  Bench &b;
  std::unique_ptr<hardware::Provider> real = audio::provider("portaudio");
  hardware::DuplexProvider &duplex =
      dynamic_cast<hardware::DuplexProvider &>(*real);

public:
  explicit BenchDevice(Bench &bench) : b(bench) {}
  std::string_view id() const noexcept override { return "fixture"; }
  std::vector<hardware::DeviceInfo> devices() override {
    return real->devices();
  }
  std::unique_ptr<hardware::Stream>
  prepare(const hardware::Request &) override {
    throw std::logic_error("requires duplex");
  }
  hardware::DuplexStreams prepare_duplex(const hardware::Request &a,
                                         const hardware::Request &z) override {
    auto physical = [](hardware::Request r) {
      r.backend = "portaudio";
      r.device = std::getenv("S7_TEST_AUDIO_DEVICE");
      r.channels = {"0", "1"};
      r.options["latency_frames"] = std::getenv("S7_TEST_AUDIO_LATENCY_FRAMES");
      return r;
    };
    auto streams = duplex.prepare_duplex(physical(a), physical(z));
    return {std::make_unique<BenchStream>(std::move(streams.capture), a, b),
            std::make_unique<BenchStream>(std::move(streams.playback), z, b)};
  }
  void set_frame_limit(uint64_t n) override { duplex.set_frame_limit(n); }
  hardware::DrainResult drain_playback(hardware::Deadline d,
                                       std::stop_token s) override {
    return duplex.drain_playback(d, s);
  }
};
