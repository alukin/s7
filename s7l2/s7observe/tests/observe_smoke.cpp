// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <cassert>
#include <array>
#include <cmath>
#include <complex>
#include <cstring>
#include <cstdint>
#include <exception>
#include <functional>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <vector>

#include "s7/observe.hpp"
#include "s7/array_port.hpp"
#include "s7/elements.hpp"
#include "s7/resampler.hpp"
#include "s7/sweep_results.hpp"

namespace {
constexpr std::array<std::int64_t, 1> extent{2};
const s7::ArrayDescriptor shape(s7::SignalType::F32, extent);

class MixedSource final : public s7::ArrayElement {
public:
    explicit MixedSource(std::optional<s7::Rate> rate = std::nullopt, const bool* fail = nullptr)
        : ArrayElement("mixed_source"),
          pool_(shape, 2, 1, std::make_shared<s7::ArrayMemoryBudget>(3 * shape.byte_size())),
          output_(register_array_output("array", shape)), rate_(rate), fail_(fail)
    {
        register_output(1, "scalar", s7::SignalType::F64, &value_);
    }

    s7::ArrayPool::Retention admit_reader() { return pool_.make_retention(1, shape.byte_size()); }
    std::optional<s7::Rate> declared_rate() const override { return rate_; }

    void step() override
    {
        auto write = pool_.try_acquire().value();
        ++value_;
        std::ranges::fill(write.values<s7::SignalType::F32>(), static_cast<float>(value_));
        static_cast<void>(output_.exchange({std::move(write).seal()}));
        if (fail_ && *fail_) throw std::runtime_error("later domain fault");
    }

private:
    s7::ArrayPool pool_;
    s7::ArrayOutputSlot& output_;
    std::optional<s7::Rate> rate_;
    const bool* fail_;
    double value_{};
};

using InspectCandidate = std::function<void(std::span<const float>, double)>;

class CandidateReader final : public s7::ArrayElement {
public:
    explicit CandidateReader(const InspectCandidate& inspect) : ArrayElement("candidate_reader"), inspect_(inspect)
    {
        register_array_input("array", shape);
        register_input(1, "scalar", s7::SignalType::F64, nullptr);
    }

    void step() override { inspect_(array_input(0).values<s7::SignalType::F32>(), read_input<double>(1)); }

private:
    const InspectCandidate& inspect_;
};

void check_committed_array_observation()
{
    InspectCandidate inspect;
    s7::Schema schema("array_publication");
    const auto rate = s7::Rate::from_hz(100);
    schema.set_rate(rate);
    schema.add_element("source", [] { return std::make_unique<MixedSource>(); });
    schema.add_element("reader", [&] { return std::make_unique<CandidateReader>(inspect); });
    schema.connect("source", 0, "reader", 0);
    schema.connect("source", 1, "reader", 1);
    auto graph = s7::Compiler::compile_experimental_arrays(schema);
    auto retention = static_cast<MixedSource&>(*graph.elements.at("source")).admit_reader();
    s7::NodeRuntime runtime(std::move(graph));
    const s7::ObservationService observation(runtime);
    const s7::ProbePoint probe{"source", 0};
    const float* candidate_address{};
    const float* committed_address{};
    std::uint64_t checked{};
    inspect = [&](std::span<const float> values, double scalar) {
        ++checked;
        assert(scalar == static_cast<double>(checked) && values.front() == scalar);
        candidate_address = values.data();
        const auto sample = observation.try_retain_array_output(probe, retention);
        if (checked == 1) {
            assert(!sample && sample.error() == s7::ArrayPoolError::InvalidLease);
        } else {
            assert(sample && sample->domain_step == checked - 1 && sample->rate == rate);
            auto previous = sample->value.lease.values<s7::SignalType::F32>();
            assert(previous.data() == committed_address && previous.data() != candidate_address);
            assert(previous.front() == static_cast<float>(checked - 1));
        }
    };

    const auto initial = observation.try_retain_array_output(probe, retention);
    assert(!initial && initial.error() == s7::ArrayPoolError::InvalidLease);
    for (std::uint64_t step = 1; step <= 3; ++step) {
        runtime.step();
        const auto sample = observation.try_retain_array_output(probe, retention).value();
        const auto values = sample.value.lease.values<s7::SignalType::F32>();
        assert(sample.domain_step == step && sample.rate == rate && checked == step);
        assert(values.data() == candidate_address && values.front() == static_cast<float>(step));
        assert(observation.sample_output("source", 1).as_real() == static_cast<double>(step));
        committed_address = values.data();
    }
    bool refused = false;
    std::thread other([&] {
        try { static_cast<void>(observation.try_retain_array_output(probe, retention)); }
        catch (const std::logic_error&) { refused = true; }
    });
    other.join();
    assert(refused);
}

void check_array_snapshot()
{
    bool fail = false;
    const auto fast = s7::Rate::from_hz(100);
    const auto slow = s7::Rate::from_hz(50);
    s7::Schema schema("array_snapshot");
    schema.add_element("fast", [&] { return std::make_unique<MixedSource>(fast); });
    schema.add_element("slow", [&] { return std::make_unique<MixedSource>(slow, &fail); });
    // A run has one model-time rate; the 100 Hz domain is joined to the
    // 50 Hz one through a Resampler (doc/S7_Sample_Rate_Model.md section 8.3).
    schema.add_element("down", [] { return std::make_unique<s7::Resampler>(0); });
    schema.add_element("slow_sink", [] { return std::make_unique<s7::EulerIntegrator>(0.02); });
    schema.connect("fast", 1, "down", 0);
    schema.connect("down", 0, "slow_sink", 0);
    auto graph = s7::Compiler::compile_experimental_arrays(schema);
    std::array admissions{
        static_cast<MixedSource&>(*graph.elements.at("fast")).admit_reader(),
        static_cast<MixedSource&>(*graph.elements.at("slow")).admit_reader()
    };
    s7::NodeRuntime runtime(std::move(graph));
    runtime.set_model_time_rate(slow); // each run step: one 50 Hz sample, every 100 Hz sample up to it
    const s7::ObservationService observation(runtime);
    const std::array probes{s7::ArrayProbePoint{{"fast", 0}, admissions},
                            s7::ArrayProbePoint{{"slow", 0}, admissions}};
    runtime.step();
    fail = true;
    bool threw = false;
    try { runtime.step(); }
    catch (const std::runtime_error& error) {
        threw = std::string_view(error.what()) == "later domain fault";
    }
    assert(threw);
    {
        const auto snapshot = observation.array_snapshot(probes).value();
        assert(snapshot.outer_step == 1 && snapshot.samples.size() == 2);
        // The 100 Hz domain committed samples 2 and 3 before the 50 Hz one failed.
        assert(snapshot.samples[0].rate == fast && snapshot.samples[0].domain_step == 3);
        assert(snapshot.samples[1].rate == slow && snapshot.samples[1].domain_step == 1);

        fail = false;
        runtime.step();
        for (int index = 0; index < 12; ++index) runtime.step();
        const auto skipped = observation.array_snapshot(probes);
        assert(!skipped && skipped.error() == s7::ArrayPoolError::Exhausted);
        assert(runtime.step_count() == 14);
        assert(snapshot.samples[0].value.lease.values<s7::SignalType::F32>().front() == 3.0f);
        assert(snapshot.samples[1].value.lease.values<s7::SignalType::F32>().front() == 1.0f);
    }
    admissions[1].close();
    const auto cancelled = observation.array_snapshot(probes);
    assert(!cancelled && cancelled.error() == s7::ArrayPoolError::Closed);
    const auto still_available = observation.try_retain_array_output(probes[0]);
    assert(still_available && still_available->domain_step == 27); // 2*13 + 1 at run step 13
}
void check_wide_sweep_roundtrip()
{
    using namespace s7;
    const auto rate = Rate::from_hz(1);
    const auto delta = math::ldexp(float128_t{1}, -80);
    const auto wide = float128_t{1} + delta;
    const std::complex<float128_t> pair{wide, -delta};
    const auto setting = "1.000000000000000000000000827180612553";
    Schema schema("wide_sweep_roundtrip");
    schema.set_rate(rate);
    schema.add_element("wide", [=] { return std::make_unique<ConstantT<SignalType::F128>>(wide); });
    schema.add_element("pair", [=] { return std::make_unique<ConstantT<SignalType::C128>>(pair); });
    NodeRuntime runtime(Compiler::compile(schema));
    runtime.set_model_time_rate(rate);
    const auto probes = ObservationService(runtime).compile({ProbePoint{"wide", 0}, ProbePoint{"pair", 0}});
    const SweepHeader header{.model = schema.name(), .steps = 1, .runs = 1,
                             .parameters = {"wide:value"},
                             .probes = {{"wide", {"wide", 0}, SignalType::F128}, {"pair", {"pair", 0}, SignalType::C128}}};
    std::stringstream stream(std::ios::in | std::ios::out | std::ios::binary);
    write_sweep_header(stream, header);
    write_sweep_run(stream, rate, {setting});
    runtime.step();
    write_sweep_sample(stream, probes);
    stream.seekg(0);
    const auto saved = SweepResults::read(stream);
    assert(saved.available_steps(0) == 1);
    const auto& row = saved.runs().front();
    assert(row.rate == rate && row.settings == boost::json::array{setting});
    assert(row.samples.size() == sizeof(wide) + sizeof(pair));
    float128_t restored_wide{};
    std::complex<float128_t> restored_pair{};
    std::memcpy(&restored_wide, row.samples.data(), sizeof(wide));
    std::memcpy(&restored_pair, row.samples.data() + sizeof(wide), sizeof(pair));
    assert(restored_wide == wide && restored_pair == pair);
}

void check_variable_sweep_roundtrip()
{
    using namespace s7;
    Schema schema("variable_sweep");
    schema.set_rate(Rate::from_hz(10));
    schema.add_element("value", [] { return std::make_unique<Constant>(1.25); });
    NodeRuntime runtime(Compiler::compile(schema));
    runtime.step();
    const auto probes = ObservationService(runtime).compile({ProbePoint{"value", 0}});
    const SweepHeader header{.model = schema.name(), .steps = 4, .runs = 2,
        .parameters = {"sampling_rate_hz"}, .probes = {{"value", {"value", 0}, SignalType::F64}},
        .duration_seconds = 0.2, .rate_axis = true};
    std::stringstream stream(std::ios::in | std::ios::out | std::ios::binary);
    write_sweep_header(stream, header);
    const std::vector<std::string> warnings{"Adjusted start_time from 0.125 s to 0.15 s."};
    for (const auto hz : {10, 20}) {
        const auto steps = static_cast<std::size_t>(hz / 5);
        write_sweep_run(stream, Rate::from_hz(hz), {hz}, steps,
                        hz == 20 ? std::span<const std::string>(warnings) : std::span<const std::string>());
        for (std::size_t step = 0; step < steps; ++step) write_sweep_sample(stream, probes);
        if (hz == 20) {
            const auto prefix_size = static_cast<std::uint64_t>(stream.tellp());
            const auto prefix = SweepResults::read_prefix(stream, prefix_size);
            assert(prefix && prefix->runs().front().complete && !prefix->runs().back().complete);
            assert(prefix->available_steps(1) == 4);
            assert(prefix->runs().back().timing_warnings == warnings);
        }
        write_sweep_completion(stream, steps);
    }
    stream.seekg(0);
    const auto saved = SweepResults::read(stream);
    assert(saved.runs()[0].complete && saved.runs()[1].complete);
    assert(saved.runs()[0].expected_steps == 2 && saved.available_steps(0) == 2);
    assert(saved.runs()[1].expected_steps == 4 && saved.available_steps(1) == 4);
    assert(saved.runs()[0].timing_warnings.empty() && saved.runs()[1].timing_warnings == warnings);
    assert(saved.display_value(1, 3, 0) == 1.25);
    std::istringstream truncated(stream.str().substr(0, stream.str().size() - 1));
    bool rejected = false;
    try { (void)SweepResults::read(truncated); } catch (const std::runtime_error&) { rejected = true; }
    assert(rejected);
}
} // namespace

int main() try
{
    s7::Schema schema{"observe_smoke"};
    schema.set_rate(s7::Rate::from_hz(1000)); // the model-time step set below
    schema.add_element("unit", [] { return std::make_unique<s7::Constant>(1.0); });
    schema.add_element("sum", [] { return std::make_unique<s7::Adder>(); });
    schema.add_element("memory", [] { return std::make_unique<s7::Delay>(0.0); });
    schema.connect("unit", 0, "sum", 0);
    schema.connect("memory", 0, "sum", 1);
    schema.connect("sum", 0, "memory", 0);

    const auto validation = s7::Validator::validate(schema);
    assert(validation.ok());

    s7::NodeRuntime runtime{s7::Compiler::compile(schema)};
    const s7::ObservationService observation{runtime};

    runtime.step();
    assert(runtime.real_output_of("sum") == 1.0);
    assert(observation.sample_output("sum").as_real() == 1.0);
    assert(!observation.sample_output("sum").model_time_ns.has_value());

    // With a model-time base, samples carry the model time of their step.
    runtime.set_model_time_step_ns(1'000'000);

    runtime.step();
    assert(runtime.real_output_of("sum") == 2.0);

    const auto snapshot = observation.snapshot({s7::ProbePoint{"memory", 0}, s7::ProbePoint{"sum", 0}});
    assert(snapshot.step == 2);
    assert(snapshot.model_time_ns == 2'000'000);
    assert(snapshot.model_time_seconds == .002);
    assert(snapshot.samples[0].model_time_seconds == snapshot.model_time_seconds);
    assert(snapshot.samples[0].model_time_ns == 2'000'000);
    const auto& samples = snapshot.samples;
    assert(samples.size() == 2);
    assert(samples[0].step == 2 && samples[1].step == 2);
    // Samples belong to one step: memory holds the value sum consumed in step 2.
    assert(samples[0].as_real() == 1.0);
    assert(samples[1].as_real() == 2.0);

    // Outputs keep their exact type; reading them as another type is refused.
    {
        s7::Schema typed{"typed"};
        typed.set_rate(s7::Rate::from_hz(1));
        typed.add_element("x", [] { return std::make_unique<s7::Constant>(0.75); });
        typed.add_element("q", [] { return std::make_unique<s7::ConvertT<s7::SignalType::F64, s7::SignalType::I12>>(s7::ConvertOptions{s7::ConvertMode::Normalized}); });
        typed.connect("x", 0, "q", 0);
        s7::NodeRuntime typedRuntime{s7::Compiler::compile(typed)};
        typedRuntime.step();
        const auto sample = s7::ObservationService{typedRuntime}.sample_output("q");
        assert(sample.type == s7::SignalType::I12);
        assert(sample.as<s7::SignalType::I12>() == 1536);
        assert(sample.to_display_double() == 1536.0);
        bool rejected = false;
        try {
            static_cast<void>(sample.as_real());
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        assert(rejected);
    }

    // Compiled probes read the same storage as output_of, bitwise, without
    // per-step lookups: real, narrow integer, nested-schema alias, complex.
    {
        s7::Schema compiled{"compiled"};
        compiled.set_rate(s7::Rate::from_hz(1000));
        compiled.add_element("unit", [] { return std::make_unique<s7::Constant>(1.0); });
        compiled.add_element("sum", [] { return std::make_unique<s7::Adder>(); });
        compiled.add_element("memory", [] { return std::make_unique<s7::Delay>(0.0); });
        compiled.add_element("q", [] { return std::make_unique<s7::ConvertT<s7::SignalType::F64, s7::SignalType::I12>>(s7::ConvertOptions{}); });
        compiled.add_element("nested", [] {
            auto inner = std::make_unique<s7::Schema>("halve");
            inner->add_element("gain", [] { return std::make_unique<s7::Gain>(0.5); });
            inner->expose_input("in", s7::SignalType::F64, "gain", 0);
            inner->expose_output("out", s7::SignalType::F64, "gain", 0);
            return inner;
        });
        compiled.add_element("phasor", [] { return std::make_unique<s7::ComplexConstant>(s7::ComplexValue{1.0, -2.0}); });
        compiled.connect("unit", 0, "sum", 0);
        compiled.connect("memory", 0, "sum", 1);
        compiled.connect("sum", 0, "memory", 0);
        compiled.connect("sum", 0, "q", 0);
        compiled.connect("sum", 0, "nested", 0);
        s7::NodeRuntime runtime2{s7::Compiler::compile(compiled)};
        runtime2.set_model_time_step_ns(1'000'000);
        const s7::ObservationService service{runtime2};
        const auto probes = service.compile({{"sum", 0}, {"memory", 0}, {"q", 0}, {"nested", 0}});
        assert(probes.size() == 4 && probes.displayable());
        std::vector<double> values(probes.size());
        for (int step = 1; step <= 5; ++step) {
            runtime2.step();
            probes.read_display(values);
            assert(probes.step() == static_cast<std::size_t>(step));
            assert(probes.model_time_seconds() == runtime2.model_time_seconds());
            assert(values[0] == runtime2.real_output_of("sum"));
            assert(values[1] == runtime2.real_output_of("memory"));
            assert(values[2] == service.sample_output("q").to_display_double());
            assert(values[3] == runtime2.real_output_of("nested"));
            assert(values[3] == 0.5 * values[0]);
            std::int16_t raw{};
            probes.read(2, &raw);
            assert(raw == service.sample_output("q").as<s7::SignalType::I12>());
        }
        // Complex values have no single display value; raw reads still work.
        const auto complex = service.compile({{"sum", 0}, {"phasor", 0}});
        assert(!complex.displayable() && complex.point(1).type == s7::SignalType::C64);
        bool complexRefused = false;
        try { complex.read_display(values); } catch (const std::invalid_argument&) { complexRefused = true; }
        assert(complexRefused);
        s7::ComplexValue phasor{};
        complex.read(1, &phasor);
        assert(phasor == runtime2.complex_output_of("phasor"));
        // Unknown outputs fail when compiling, not on every read.
        bool unknown = false;
        try { static_cast<void>(service.compile({{"missing", 0}})); } catch (const std::out_of_range&) { unknown = true; }
        assert(unknown);
        // Reading from another thread than the stepping thread is refused.
        bool otherThread = false;
        std::thread reader([&] {
            std::vector<double> buffer(probes.size());
            try { probes.read_display(buffer); } catch (const std::logic_error&) { otherThread = true; }
        });
        reader.join();
        assert(otherThread);
    }

    // Observation from another thread than the stepping thread is refused.
    bool refused = false;
    std::thread other([&] {
        try {
            static_cast<void>(observation.snapshot({s7::ProbePoint{"sum", 0}}));
        } catch (const std::logic_error&) {
            refused = true;
        }
    });
    other.join();
    assert(refused);

    check_committed_array_observation();
    check_array_snapshot();
    check_wide_sweep_roundtrip();
    check_variable_sweep_roundtrip();
    return 0;
} catch (const std::exception& ex) {
    std::cerr << "s7observe smoke: fatal error: " << ex.what() << '\n';
    return 1;
} catch (...) {
    std::cerr << "s7observe smoke: unknown fatal error\n";
    return 1;
}

