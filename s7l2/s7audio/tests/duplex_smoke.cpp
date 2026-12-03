// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include <s7/audio.hpp>
#include <s7/builtin_element_registry.hpp>
#include <s7/compiler.hpp>
#include <s7/schema_library.hpp>
#include <array>
#include <cassert>
#include <cstring>
#include <fstream>

using namespace s7;
using namespace s7::hardware;
namespace {
using Frame = std::array<std::int16_t, 2>;
using namespace std::chrono_literals;
struct Fixture {
    std::vector<Frame> input, queued, rendered;
    std::size_t read_limit{4}, write_limit{2}, cursor{};
    Status read_status{Status::Ok}, write_status{Status::Ok}, drain_status{Status::Ok};
    int opens{}, stops{}, drains{};
    bool armed{}, active{}, wrong_clock{}, wrong_rate{}, fail_activation{};
};

class Endpoint final : public Stream {
public:
    Endpoint(const Request& request, Fixture& fixture) : Stream([&] {
        Descriptor descriptor;
        descriptor.actual = request;
        descriptor.session_id = "fixture-session";
        descriptor.clock_id = "fixture-clock";
        if (request.direction == Direction::Playback) {
            if (fixture.wrong_clock) descriptor.clock_id = "other-clock";
            if (fixture.wrong_rate) descriptor.actual.rate = {44100, 1};
        }
        return descriptor;
    }()), fixture_(fixture) {}
    ~Endpoint() override { stop(); }
private:
    void do_start() override {
        if (descriptor().actual.direction == Direction::Playback) fixture_.armed = true;
        else {
            assert(fixture_.armed);
            if (fixture_.fail_activation) throw std::runtime_error("injected activation failure");
            fixture_.active = true;
        }
    }
    void do_stop() noexcept override { ++fixture_.stops; }
    Transfer do_read(std::span<std::byte> buffer, std::size_t frames, Deadline, std::stop_token) override {
        assert(fixture_.active);
        frames = std::min({frames, fixture_.read_limit, fixture_.input.size() - fixture_.cursor});
        std::memcpy(buffer.data(), fixture_.input.data() + fixture_.cursor, frames * sizeof(Frame));
        fixture_.cursor += frames;
        return {frames, fixture_.read_status};
    }
    Transfer do_write(std::span<const std::byte> buffer, std::size_t frames, Deadline, std::stop_token) override {
        assert(fixture_.armed && fixture_.active);
        frames = std::min(frames, fixture_.write_limit);
        const auto offset = fixture_.queued.size();
        fixture_.queued.resize(offset + frames);
        std::memcpy(fixture_.queued.data() + offset, buffer.data(), frames * sizeof(Frame));
        return {frames, fixture_.write_status};
    }
    Fixture& fixture_;
};

class Device final : public Provider, public DuplexProvider {
public:
    explicit Device(Fixture& fixture) : fixture_(fixture) {}
    std::string_view id() const noexcept override { return "fixture"; }
    std::vector<DeviceInfo> devices() override { throw std::logic_error("unexpected discovery"); }
    std::unique_ptr<Stream> prepare(const Request&) override { throw std::logic_error("unexpected simplex open"); }
    DuplexStreams prepare_duplex(const Request& capture, const Request& playback) override {
        ++fixture_.opens;
        return {std::make_unique<Endpoint>(capture, fixture_), std::make_unique<Endpoint>(playback, fixture_)};
    }
    DrainResult drain_playback(Deadline deadline, std::stop_token stop) override {
        assert(deadline != Deadline::max() && !stop.stop_requested() && fixture_.stops == 0);
        ++fixture_.drains;
        if (fixture_.drain_status == Status::Ok) fixture_.rendered = fixture_.queued;
        return {fixture_.drain_status};
    }
private:
    Fixture& fixture_;
};

ExecutableGraph load(const std::filesystem::path& path) {
    std::ifstream input(path);
    assert(input);
    const auto diagram = boost::json::parse(input);
    auto schema = SchemaLibraryLoader::build_schema(diagram.at("schema"));
    schema.set_rate(Rate::from_seconds(diagram.at("dt").to_number<double>()));
    return Compiler::compile(schema);
}

std::vector<Frame> read_frames(const std::filesystem::path& path) {
    std::ifstream file(path);
    assert(file);
    std::vector<Frame> frames;
    Frame frame{};
    while (file >> frame[0] >> frame[1]) frames.push_back(frame);
    assert(file.eof() && !frames.empty());
    return frames;
}

void compare_render(const std::filesystem::path& diagram, const std::filesystem::path& input,
                    const std::filesystem::path& reference) {
    const auto samples = read_frames(input);
    const auto expected = read_frames(reference);
    assert(samples.size() == expected.size());
    for (auto chunk : {1u, 7u, 31u}) {
        Fixture fixture{samples};
        fixture.read_limit = chunk;
        Run run(load(diagram), [&](auto) { return std::make_unique<Device>(fixture); });
        const auto result = run.execute(samples.size(), 100ms);
        assert(result.status == Status::Ok && result.graph_frames == samples.size());
        assert(result.transferred_frames == samples.size() && result.playback_frames == samples.size());
        assert(fixture.drains == 1 && fixture.stops == 2 && fixture.rendered == expected);
    }
}
}

int main(int argc, char** argv) {
    assert(argc == 2 || (argc == 5 && std::string_view(argv[1]) == "--compare-render"));
    auto& registry = ElementRegistry::instance();
    register_builtin_elements(registry);
    audio::register_elements(registry);
    if (argc == 5) {
        compare_render(argv[2], argv[3], argv[4]);
        return 0;
    }
    const std::filesystem::path dir(argv[1]);
    const auto samples = read_frames(dir / "stereo.pcm16.txt");
    assert(samples.size() == 17 && samples.back() == Frame{});
    for (bool delayed : {false, true}) {
        for (auto read_limit : {1u, 4u, 7u}) {
            Fixture fixture{samples};
            fixture.read_limit = read_limit;
            Run run(load(dir / (delayed ? "delay.s7diagram" : "identity.s7diagram")));
            assert(fixture.opens == 0);
            run.prepare([&](auto) { return std::make_unique<Device>(fixture); });
            const auto result = run.execute(samples.size(), 100ms);
            assert(result.status == Status::Ok && result.graph_frames == samples.size());
            assert(result.transferred_frames == samples.size() && result.playback_frames == samples.size());
            assert(fixture.opens == 1 && fixture.stops == 2 && fixture.drains == 1);
            assert(fixture.rendered.size() == samples.size());
            for (std::size_t i = 0; i < samples.size(); ++i) {
                const Frame expected = delayed ? (i ? samples[i-1] : Frame{}) : samples[i];
                assert(fixture.rendered[i] == expected);
            }
        }
    }
    for (bool wrong_rate : {false, true}) {
        Fixture fixture{samples};
        fixture.wrong_clock = !wrong_rate;
        fixture.wrong_rate = wrong_rate;
        Run run(load(dir / "identity.s7diagram"));
        try { run.prepare([&](auto) { return std::make_unique<Device>(fixture); }); assert(false); }
        catch (const std::invalid_argument&) {}
        assert(fixture.opens == 1 && fixture.stops == 2 && !fixture.armed && !fixture.active);
    }
    {
        Fixture fixture{samples};
        fixture.fail_activation = true;
        Run run(load(dir / "identity.s7diagram"), [&](auto) { return std::make_unique<Device>(fixture); });
        try { run.execute(samples.size(), 100ms); assert(false); }
        catch (const std::runtime_error&) {}
        assert(fixture.armed && !fixture.active && fixture.stops == 2 && fixture.drains == 0);
    }
    {
        Fixture fixture{samples};
        fixture.read_status = Status::Timeout;
        fixture.read_limit = 0;
        Run run(load(dir / "identity.s7diagram"), [&](auto) { return std::make_unique<Device>(fixture); });
        const auto result = run.execute(samples.size(), 100ms);
        assert(result.status == Status::Timeout && result.graph_frames == 0 && result.playback_frames == 0);
        assert(fixture.stops == 2 && fixture.drains == 0);
    }
    for (auto status : {Status::Disconnected, Status::Underflow, Status::Timeout, Status::Cancelled}) {
        Fixture fixture{samples};
        if (status == Status::Disconnected) fixture.read_status = status;
        if (status == Status::Underflow) fixture.write_status = status;
        if (status == Status::Timeout) fixture.drain_status = status;
        Run run(load(dir / "identity.s7diagram"), [&](auto) { return std::make_unique<Device>(fixture); });
        std::stop_source stop;
        if (status == Status::Cancelled) stop.request_stop();
        const auto result = run.execute(samples.size(), 100ms, stop.get_token());
        assert(result.status == status && fixture.stops == 2 && fixture.rendered.empty());
        assert(fixture.drains == (status == Status::Timeout ? 1 : 0));
        if (status == Status::Underflow) assert(result.graph_frames == 4 && result.playback_frames == 2);
        if (status == Status::Disconnected) assert(result.graph_frames == 4 && result.playback_frames == 4);
        if (status == Status::Cancelled) assert(!fixture.active && !fixture.armed && result.graph_frames == 0);
    }
}
