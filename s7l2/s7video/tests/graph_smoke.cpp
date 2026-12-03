// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#include <s7/array_port.hpp>
#include <s7video/packed_frame.hpp>
#include <s7/array_mailbox.hpp>
#include <s7/builtin_element_registry.hpp>
#include <s7/compiler.hpp>
#include <s7/plugin_loader.hpp>
#include <s7/runtime.hpp>
#include <s7/schema_library.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {

void require(bool condition, const char* reason)
{
    if (!condition) throw std::runtime_error(reason);
}

boost::json::object readFixture(const char* path)
{
    std::ifstream in(path);
    require(in.good(), "saved video graph is missing");
    return boost::json::parse(std::string(std::istreambuf_iterator<char>(in), {})).as_object();
}

s7::CommittedArraySample sample(s7::NodeRuntime& runtime, const std::string& id, s7::ArrayPool::Retention& retention)
{
    const auto* descriptor = runtime.array_output_descriptor(id, 0);
    require(descriptor && runtime.admit_array_output(id, 0, retention, 1, descriptor->byte_size()),
            "array output did not admit an observation");
    return runtime.try_retain_array_output(id, 0, retention).value();
}

// Stand-in for a negotiated reader bound by the execution host. It deliberately
// uses a nonexistent manifest when running through the same saved model.
class FixtureReader final : public s7video::PackedFrameReader {
public:
    const s7video::PackedLayout& layout() const override { return layout_; }
    s7::Rate rate() const override { return {25, 1}; }
    s7video::FramePosition read(std::span<std::byte> bytes) override {
        for (int y = 0; y < 3; ++y) {
            for (int x = 0; x < 5; ++x) {
                auto pixel = bytes.subspan(16*y+3*x, 3);
                pixel[0] = std::byte((37*x+23*y+11*n_)%256);
                pixel[1] = std::byte((17*x+31*y+29*n_)%256);
                pixel[2] = std::byte((53*x+7*y+19*n_)%256);
            }
            bytes[16*y+15] = std::byte{0xff};
        }
        const auto n = n_++;
        constexpr std::array pts{-40, 0, 120, 0, 205};
        s7::ArrayMediaTiming timing{{}, n == 2};
        if (n != 3) timing.presentation_time = s7::MediaPresentationTime{pts.at(n), {1000, 1}};
        return {{52, 3, std::uint64_t(100+n+(n>=2 ? 2 : 0))}, timing, n == 4};
    }
private:
    s7video::PackedLayout layout_{s7::PackedPixelFormat::RGB24, 5, 3, 16};
    int n_{};
};

void checkBrV(boost::json::object model, bool bound) {
    if (bound) model.at("elements").as_array()[0].at("params").as_object()["manifest"] = "missing.json";
    auto graph = s7::Compiler::compile(s7::SchemaLibraryLoader::build_schema(model));
    if (bound) {
        auto& input = dynamic_cast<s7video::PackedFrameBinding&>(*graph.elements.at("file"));
        input.bind(std::make_unique<FixtureReader>());
    }
    s7::NodeRuntime runtime(std::move(graph));
    s7::ArrayPool::Retention retention;
    s7::ArrayPool::Retention sourceRetention;
    std::optional<s7::CommittedArraySample> first;
    std::vector<std::uint8_t> firstPixels;
    constexpr std::array pts{-40, 0, 120, 0, 205};
    for (int n = 0; n < 5; ++n) {
        runtime.step();
        if (!first) {
            first = sample(runtime, "file", sourceRetention);
            auto bytes = first->value.lease.values<s7::SignalType::U8>();
            firstPixels.assign(bytes.begin(), bytes.end());
        } else {
            auto next = runtime.try_retain_array_output("file", 0, sourceRetention);
            require(!next && next.error() == s7::ArrayPoolError::Exhausted,
                    "BR-V exceeded a stalled reader's observation slot");
            require(std::ranges::equal(firstPixels, first->value.lease.values<s7::SignalType::U8>()),
                    "BR-V overwrote the retained source frame");
        }
        auto frame = sample(runtime, "crop", retention);
        const auto& value = frame.value;
        require(frame.domain_step == std::uint64_t(n+1) && value.origin &&
                *value.origin == s7::ArraySourceOccurrence{52, 3, std::uint64_t(100+n+(n>=2 ? 2 : 0))},
                "BR-V commit lost source, segment or sequence");
        require(value.media_timing && value.media_timing->discontinuity_before == (n == 2),
                "BR-V discontinuity flag differs");
        const auto& t = value.media_timing->presentation_time;
        require(n == 3 ? !t : (t && *t == s7::MediaPresentationTime{pts[n], {1000, 1}}), "BR-V PTS differs");
        require(value.image && value.image->pixel_format == s7::ImagePixelFormat::Gray8, "BR-V missing Gray8 image");
        auto pixels = value.lease.values<s7::SignalType::U8>();
        for (int y=1; y<=2; ++y) for (int x=1; x<=3; ++x) {
            const double gray = .299*((37*x+23*y+11*n)%256) + .587*((17*x+31*y+29*n)%256)
                              + .114*((53*x+7*y+19*n)%256);
            require(pixels[(y-1)*3+x-1] == std::lround(gray), "BR-V pixel differs from independent calculation");
        }
        require(runtime.output_of<s7::SignalType::U8>("file",1) == (n == 4), "BR-V final frame flag differs");
    }
    try { runtime.step(); }
    catch (const std::runtime_error&) {
        require(runtime.step_count() == 5, "BR-V EOF advanced the graph");
        return;
    }
    throw std::runtime_error("BR-V repeated last frame");
}

void checkVid01(const boost::json::object& model)
{
    auto schema = s7::SchemaLibraryLoader::build_schema(model);
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    runtime.step();
    // RGB primaries and secondaries, white and neutral gray. The YUY2
    // rows include nominal black/white, interior codes and clipped extremes.
    const std::array<std::uint8_t, 8> rgb{76, 150, 29, 255, 226, 105, 179, 17};
    const std::array<std::uint8_t, 8> yuy{0, 255, 127, 128, 0, 255, 1, 254};
    const auto verify = [&](const char* id, const auto& expected) {
        s7::ArrayPool::Retention reader;
        const auto frame = sample(runtime, id, reader);
        require(frame.domain_step == 1 && frame.value.image &&
                frame.value.image->pixel_format == s7::ImagePixelFormat::Gray8, "missing Gray8 frame metadata");
        const s7::ArrayDescriptor crop(s7::SignalType::U8, std::array<std::int64_t, 2>{2, 4});
        require(frame.value.lease.view().descriptor() == crop, "wrong ROI shape");
        require(std::ranges::equal(frame.value.lease.values<s7::SignalType::U8>(), expected),
                "ROI differs from golden grayscale pixels");
    };
    verify("rgb_crop", rgb);
    verify("yuy_crop", yuy);

    const auto rejects = [](const boost::json::object& invalid, std::string_view reason) {
        try {
            auto schema = s7::SchemaLibraryLoader::build_schema(invalid);
            static_cast<void>(s7::Compiler::compile(schema));
        } catch (const std::exception& e) {
            if (!std::string_view(e.what()).contains(reason)) throw;
            return;
        }
        throw std::runtime_error("invalid packed frame schema compiled");
    };
    const auto badParam = [&](int index, const char* key, boost::json::value value, std::string_view reason) {
        auto invalid = model;
        invalid.at("elements").as_array()[index].as_object().at("params").as_object()[key] = std::move(value);
        rejects(invalid, reason);
    };
    badParam(1, "stride", 14, "stride");
    badParam(3, "stride", 10, "stride");
    badParam(1, "format", "bayer", "format");
    badParam(1, "width", 0, "width");
    badParam(3, "crop_width", 5, "ROI");
    auto shortFrame = model;
    shortFrame.at("elements").as_array()[0].as_object().at("params").as_object().at("values").as_array().pop_back();
    rejects(shortFrame, "Array port mismatch");
}

void checkSavedGraph(const boost::json::object& json)
{
    auto schema = s7::SchemaLibraryLoader::build_schema(json);
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    s7::ArrayPool::Retention rawReader, packetReader, decodedReader;
    for (std::uint64_t step = 1; step <= 5; ++step) {
        runtime.step();
        const auto raw = sample(runtime, "camera_fixture", rawReader);
        const auto packet = sample(runtime, "encode", packetReader);
        const auto decoded = sample(runtime, "decode", decodedReader);
        require(packet.domain_step == step && decoded.domain_step == step &&
                packet.value.origin == raw.value.origin && decoded.value.origin == raw.value.origin &&
                raw.value.origin->sequence == step && !decoded.value.media_timing,
                "codec elements did not preserve committed steps, source occurrence or absent media time");
        const auto payload = packet.value.encoded_bytes();
        require(payload.size() < 65536 && payload[0] == std::byte{0xff} && payload[1] == std::byte{0xd8} &&
                payload.back() == std::byte{0xd9}, "encoded observer did not receive one JPEG payload");
        require(decoded.value.image && decoded.value.image->pixel_format == s7::ImagePixelFormat::Gray8,
                "decoded output did not carry the expected image format");
        const auto original = raw.value.lease.values<s7::SignalType::U8>();
        const auto pixels = decoded.value.lease.values<s7::SignalType::U8>();
        require(pixels.size() == original.size(), "decoded image changed geometry");
        std::size_t totalError = 0;
        for (std::size_t i = 0; i < pixels.size(); ++i)
            totalError += static_cast<std::size_t>(std::abs(int(pixels[i]) - int(original[i])));
        require(totalError <= 5 * pixels.size(), "moving-bar image exceeds the MJPEG lossy error limit");
    }
}

// A stopped reader holds the only observation slot while the graph keeps decoding.
void checkVid02Stall(const boost::json::object& replay)
{
    s7::ArrayMailbox mailbox;
    {
        auto schema = s7::SchemaLibraryLoader::build_schema(replay);
        s7::NodeRuntime player(s7::Compiler::compile(schema));
        s7::ArrayPool::Retention admission;
        player.step();
        const auto* shape = player.array_output_descriptor("decode", 0);
        require(shape && shape->byte_size() == 65 * 33 &&
                player.admit_array_output("decode", 0, admission, 1, shape->byte_size()),
                "could not reserve a single decoded frame");
        mailbox.offer(player.try_retain_array_output("decode", 0, admission));
        auto held = mailbox.take();
        require(held && held->value.origin == s7::ArraySourceOccurrence{12, 0, 1}, "reader missed first frame");
        const auto firstPixels = held->value.lease.values<s7::SignalType::U8>();
        const std::vector<std::uint8_t> copy(firstPixels.begin(), firstPixels.end());
        for (unsigned step = 2; step <= 4; ++step) {
            player.step();
            auto next = player.try_retain_array_output("decode", 0, admission);
            require(!next && next.error() == s7::ArrayPoolError::Exhausted,
                    "stalled reader exceeded its one-frame allocation");
            mailbox.offer(std::move(next));
            require(player.committed_array_step("decode", 0) == step && !player.output_of<s7::SignalType::U8>("file", 1),
                    "observation backpressure interrupted decoding");
            require(std::ranges::equal(held->value.lease.values<s7::SignalType::U8>(), copy),
                    "stalled reader's pixels changed");
        }
        held.reset();
        player.step();
        require(player.output_of<s7::SignalType::U8>("file", 1) == 1, "last frame did not signal EOF");
        mailbox.offer(player.try_retain_array_output("decode", 0, admission));
    }
    // Producer is stopped. Drain the last queued lease exactly once.
    const auto final = mailbox.take();
    const auto counts = mailbox.counters();
    require(final && final->domain_step == 5 && final->value.origin == s7::ArraySourceOccurrence{12, 0, 5} &&
            final->value.media_timing == s7::ArrayMediaTiming{s7::MediaPresentationTime{4, {25, 1}}, false} &&
            final->value.lease.view().bytes().size() == 65 * 33, "could not drain final decoded frame");
    require(counts.admission_skips == 3 && counts.replaced == 0 && !mailbox.take(),
            "viewer gap accounting or final drain incorrect");
    mailbox.close();
}

class FixedRateFrameConsumer final : public s7::ArrayElement {
public:
    FixedRateFrameConsumer() : ArrayElement("FixedRateFrameConsumer")
    {
        register_array_input("in", s7::ArrayDescriptor(s7::SignalType::U8, std::array<std::int64_t, 2>{33, 65}));
    }
    std::optional<s7::Rate> declared_rate() const override { return s7::Rate{30, 1}; }
    void step() override {}
};

void checkVid02RateConflict(const boost::json::object& replay)
{
    auto schema = s7::SchemaLibraryLoader::build_schema(replay);
    schema.add_element("display", [] { return std::make_unique<FixedRateFrameConsumer>(); });
    schema.connect("decode", 0, "display", 0);
    try { static_cast<void>(s7::Compiler::compile_experimental_arrays(schema)); }
    catch (const std::invalid_argument& error) {
        const std::string_view message = error.what();
        require(message.contains("Rate conflict") && message.contains("25 Hz") && message.contains("30 Hz"),
                error.what());
        return;
    }
    throw std::runtime_error("25 Hz source and 30 Hz consumer compiled in the same frame domain");
}

void checkReplay(const boost::json::object& recording, boost::json::object replay, const char* truncated)
{
    checkVid02RateConflict(replay);
    checkVid02Stall(replay);
    auto source = s7::SchemaLibraryLoader::build_schema(recording);
    auto playback = s7::SchemaLibraryLoader::build_schema(replay);
    s7::NodeRuntime original(s7::Compiler::compile(source));
    s7::NodeRuntime player(s7::Compiler::compile(playback));
    s7::ArrayPool::Retention originalReader, replayReader, frameReader;
    for (std::uint64_t step = 1; step <= 5; ++step) {
        original.step();
        player.step();
        const auto expected = sample(original, "encode", originalReader);
        const auto packet = sample(player, "file", replayReader);
        const auto frame = sample(player, "decode", frameReader);
        require(std::ranges::equal(expected.value.encoded_bytes(), packet.value.encoded_bytes()),
                "recorded bytes differ from the committed encoder packet");
        require(packet.domain_step == step && frame.domain_step == step &&
                frame.value.media_timing == s7::ArrayMediaTiming{s7::MediaPresentationTime{
                    static_cast<std::int64_t>(step - 1), {25, 1}}, false} &&
                frame.value.origin == s7::ArraySourceOccurrence{12, 0, step} &&
                frame.value.lease.view().descriptor() == s7::ArrayDescriptor(s7::SignalType::U8,
                    std::array<std::int64_t, 2>{33, 65}),
                "replay lost presentation time, source identity or dimensions");
        require(player.output_of<s7::SignalType::U8>("file", 1) == (step == 5), "incorrect EOF flag");
    }

    const auto rejectNext = [](s7::NodeRuntime& runtime, std::string_view error, std::uint64_t steps) {
        try { runtime.step(); }
        catch (const std::exception& failure) {
            require(std::string_view(failure.what()).contains(error), failure.what());
            require(runtime.step_count() == steps, "invalid file packet advanced the committed step");
            return;
        }
        throw std::runtime_error("file replay accepted an invalid next step");
    };
    rejectNext(player, "End of MJPEG file", 5);

    auto& params = replay.at("elements").as_array().front().as_object().at("params").as_object();
    params["file"] = truncated;
    auto broken = s7::SchemaLibraryLoader::build_schema(replay);
    s7::NodeRuntime partial(s7::Compiler::compile(broken));
    for (int i = 0; i < 4; ++i) partial.step();
    rejectNext(partial, "Truncated or invalid", 4);

    params["file"] = "recording.mjpeg";
    for (auto& node : replay.at("elements").as_array())
        node.as_object().at("params").as_object()["packet_capacity"] = 64;
    auto small = s7::SchemaLibraryLoader::build_schema(replay);
    s7::NodeRuntime overflow(s7::Compiler::compile(small));
    rejectNext(overflow, "exceeds the configured capacity", 0);
}

void checkBadWires(boost::json::object json)
{
    const auto rejects = [](const auto& model) {
        auto schema = s7::SchemaLibraryLoader::build_schema(model);
        try { static_cast<void>(s7::Compiler::compile(schema)); }
        catch (const std::invalid_argument& error) {
            const std::string_view message = error.what();
            require(message.contains("Array port mismatch") && message.contains("MJPEG"), "wrong packet error");
            return;
        }
        throw std::runtime_error("invalid packet wire compiled");
    };
    auto& sink = json.at("elements").as_array()[2].as_object();
    sink.at("params").as_object()["packet_capacity"] = 32768;
    rejects(json);
    sink.at("params").as_object()["packet_capacity"] = 65536;
    sink.at("params").as_object()["height"] = 32;
    rejects(json);
    sink["type"] = "VectorPassThrough";
    sink["params"] = boost::json::object{{"type", "U8"}, {"components", 65536}};
    rejects(json);
}

void checkNestedPacket(boost::json::object json)
{
    using boost::json::array;
    using boost::json::object;
    auto& encoder = json.at("elements").as_array()[1];
    auto inner = encoder.as_object();
    inner["id"] = "codec";
    encoder = object{{"id", "encode"}, {"type", "Schema"}, {"schema", object{
        {"name", "wrapped_encoder"}, {"dt", 0.04}, {"elements", array{inner}}, {"connections", array{}},
        {"exposed_inputs", array{object{{"name", "frame"}, {"type", "U8"}, {"shape", array{33, 65}},
                                        {"element", "codec"}, {"port", 0}}}},
        {"exposed_outputs", array{object{{"name", "jpeg"}, {"type", "U8"}, {"shape", array{65536}},
            {"packet", object{{"codec", "mjpeg"}, {"width", 65}, {"height", 33}}}, {"element", "codec"}, {"port", 0}}}}
    }}};
    checkSavedGraph(json);
}

const s7::ArrayDescriptor imageShape(s7::SignalType::U8, std::array<std::int64_t, 2>{33, 65});
const s7::ArrayMediaTiming timestamp{s7::MediaPresentationTime{-2700, {90000, 1}}, true};

class TimedFrame final : public s7::ArrayElement {
public:
    TimedFrame() : ArrayElement("TimedFrame"),
        pool_(imageShape, 2, 0, std::make_shared<s7::ArrayMemoryBudget>(2 * imageShape.byte_size())),
        out_(register_array_output("out", imageShape)) {}

    void step() override
    {
        auto writer = pool_.try_acquire().value();
        std::ranges::fill(writer.bytes(), std::byte{96});
        static_cast<void>(out_.exchange({std::move(writer).seal(), s7::ArraySourceOccurrence{42, 2, 1},
            {}, {}, s7::ArrayImage{s7::ImagePixelFormat::Gray8}, {}, timestamp}));
    }

private:
    s7::ArrayPool pool_;
    s7::ArrayOutputSlot& out_;
};

class FaultSink final : public s7::ArrayElement {
public:
    explicit FaultSink(bool& fail) : ArrayElement("FaultSink"), fail_(fail)
    {
        register_array_input("in", imageShape);
    }
    void step() override
    {
        if (fail_) throw std::runtime_error("injected codec graph step failure");
    }
private:
    const bool& fail_;
};

void checkMediaTimingAndRollback(boost::json::object json)
{
    auto& source = json.at("elements").as_array()[0].as_object();
    source["type"] = "TimedFrame";
    source["params"] = boost::json::object{};
    auto& registry = s7::ElementRegistry::instance();
    s7::ElementMetadata metadata;
    metadata.type_name = "TimedFrame";
    registry.register_element(s7::ElementDescriptor("TimedFrame", [](const auto&) { return std::make_unique<TimedFrame>(); },
                                                   metadata, true));
    auto schema = s7::SchemaLibraryLoader::build_schema(json);
    bool fail = false;
    // The downstream test sink uses a non-registry array factory.
    schema.add_element("fault", [&] { return std::make_unique<FaultSink>(fail); });
    schema.connect("decode", 0, "fault", 0);
    s7::NodeRuntime runtime(s7::Compiler::compile_experimental_arrays(schema));
    runtime.step();
    s7::ArrayPool::Retention packetReader, imageReader;
    const auto keepPacket = sample(runtime, "encode", packetReader);
    const auto keepImage = sample(runtime, "decode", imageReader);
    const auto* oldPacket = keepPacket.value.encoded_bytes().data();
    const auto* oldImage = keepImage.value.lease.view().bytes().data();
    require(keepPacket.value.media_timing == timestamp && keepImage.value.media_timing == timestamp &&
            keepImage.value.origin == s7::ArraySourceOccurrence{42, 2, 1}, "explicit media provenance did not round-trip");

    fail = true;
    try { runtime.step(); }
    catch (const std::runtime_error& error) {
        require(std::string_view(error.what()) == "injected codec graph step failure", "unexpected step failure");
    }
    require(runtime.step_count() == 1 && runtime.committed_array_step("encode", 0) == 1 &&
            runtime.committed_array_step("decode", 0) == 1, "failed step published a codec candidate");
    fail = false;
    runtime.step();
    require(runtime.step_count() == 2 && keepPacket.value.encoded_bytes().data() == oldPacket &&
            keepImage.value.lease.view().bytes().data() == oldImage && keepImage.value.media_timing == timestamp,
            "retry changed a retained output from the preceding step");
}

} // namespace

int main(int argc, char** argv) try {
    require(argc == 3 || argc == 4 || argc == 5, "expected codec plugin and saved graph paths");
    auto& registry = s7::ElementRegistry::instance();
    s7::register_builtin_elements(registry);
    s7::PluginLoader loader;
    require(loader.load_plugin(argv[1], registry), "cannot load the codec plugin");
    const auto models = readFixture(argv[2]);
    if (argc == 4) {
        if (std::string_view(argv[3]) == "BR-V") {
            checkBrV(models.at("schema").as_object(), false);
            checkBrV(models.at("schema").as_object(), true);
            return 0;
        }
        require(std::string_view(argv[3]) == "VID01", "unknown test case");
        checkVid01(models);
        return 0;
    }
    if (argc == 5) {
        checkReplay(models, readFixture(argv[3]), argv[4]);
        return 0;
    }
    checkSavedGraph(models);
    checkBadWires(models);
    checkNestedPacket(models);
    checkMediaTimingAndRollback(models);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
