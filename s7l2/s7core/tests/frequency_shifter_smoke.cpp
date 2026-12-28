// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

// FrequencyShifter and ControlledFrequencyShifter (docs/FREQUENCY_SHIFTER.md)
// against references computed here from the exact rational phase
// 2 pi shift n / rate (integer arithmetic), not from the elements' 64-bit
// increments: exact samples for C32/C64/C128, spectrum, a 1e8-sample run of
// the oscillator, rate following, refusals, the controlled variant's phase
// continuity and faults.

#include <s7/core.hpp>
#include <s7/frequency_shifter.hpp>
#include <s7/signal_values.hpp>

#include <cmath>
#include <complex>
#include <cstdint>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>

namespace {
using Complex = std::complex<long double>;
constexpr long double kPi = std::numbers::pi_v<long double>;

void require(const bool ok, const std::string& message)
{
    if (!ok) throw std::runtime_error(message);
}

// exp(j 2 pi numerator / denominator), the fraction reduced exactly first.
Complex exact_phasor(std::int64_t numerator, const std::int64_t denominator)
{
    numerator %= denominator;
    return std::polar(1.0L, 2 * kPi * static_cast<long double>(numerator) / static_cast<long double>(denominator));
}

boost::json::object element(const std::string& id, const std::string& type, boost::json::object params)
{
    return {{"id", id}, {"type", type}, {"params", std::move(params)}};
}

boost::json::object wire(const std::string& from, const std::string& to, int port = 0)
{
    return {{"from_element", from}, {"from_port", 0}, {"to_element", to}, {"to_port", port}};
}

// A complex unit tone at `tone_hz` (cos + j sin from two oscillators) into
// `shifter`; the component type follows `complex_type`.
boost::json::value tone_graph(const std::string& complex_type, double tone_hz, const std::string& shifter, boost::json::object params,
                              boost::json::array extra_elements = {}, boost::json::array extra_connections = {})
{
    const std::string real_type = complex_type == "C32" ? "F32" : complex_type == "C128" ? "F128" : "F64";
    params["type"] = complex_type;
    boost::json::array elements{
        element("cos", "AnalogOscillator", {{"type", real_type}, {"frequency_hz", tone_hz}, {"phase", std::numbers::pi / 2}}),
        element("sin", "AnalogOscillator", {{"type", real_type}, {"frequency_hz", tone_hz}}),
        element("tone", "ReImToComplex", {{"type", complex_type}}), element("shift", shifter, params)};
    boost::json::array connections{wire("cos", "tone", 0), wire("sin", "tone", 1), wire("tone", "shift")};
    for (auto& e : extra_elements) elements.push_back(e);
    for (auto& c : extra_connections) connections.push_back(c);
    return boost::json::object{{"name", "shift"}, {"elements", elements}, {"connections", connections}};
}

std::string validation_errors(boost::json::value json, double rate)
{
    try {
        s7::configure_schema_discretization(json, 1.0 / rate);
        std::string errors;
        for (const auto& e : s7::Validator::validate(s7::SchemaLibraryLoader::build_schema(json)).errors) errors += e + "\n";
        return errors;
    } catch (const std::exception& error) {
        return error.what();
    }
}

s7::NodeRuntime compile(boost::json::value json, double rate)
{
    const auto errors = validation_errors(json, rate);
    require(errors.empty(), "graph does not validate: " + errors);
    s7::configure_schema_discretization(json, 1.0 / rate);
    return s7::NodeRuntime(s7::Compiler::compile(s7::SchemaLibraryLoader::build_schema(json)));
}

template <s7::SignalType T>
Complex read(const s7::NodeRuntime& runtime, const std::string& id)
{
    const auto v = runtime.output_of<T>(id);
    return {static_cast<long double>(v.real()), static_cast<long double>(v.imag())};
}

// 1 and 2: every output sample is input * exp(j(2 pi shift n / rate + phase)).
template <s7::SignalType T>
void exact_samples(const char* type, const long double tolerance)
{
    constexpr std::int64_t rate = 48000;
    for (const std::int64_t shift : {1234, -7000, 0}) {
        for (const double phase : {0.0, 0.75}) {
            auto runtime = compile(tone_graph(type, 1000, "FrequencyShifter", {{"shift_hz", static_cast<double>(shift)}, {"phase", phase}}), rate);
            Complex at_shifted{}, at_original{}, at_image{};
            constexpr int samples = 48000;
            for (std::int64_t n = 0; n < samples; ++n) {
                runtime.step();
                const Complex x = read<T>(runtime, "tone"), y = read<T>(runtime, "shift");
                const Complex expected = x * exact_phasor(shift * n, rate) * std::polar(1.0L, static_cast<long double>(phase));
                // The increment is shift/rate rounded to 2^-64 cycles: the phase may
                // lag the exact rational phase by up to 2 pi (n + 1) 2^-65 (the
                // documented resolution, ~1e-15 rad after 6000 samples), plus
                // the initial phase's own 2^-64-cycle quantization.
                const long double bound = tolerance + 2 * kPi * std::ldexp(static_cast<long double>(n + 2), -65) * std::abs(x);
                require(std::abs(y - expected) <= bound, std::string(type) + ": sample " + std::to_string(n) + " of shift " +
                                                                 std::to_string(shift) + " differs by " +
                                                                 std::to_string(static_cast<double>(std::abs(y - expected))));
                if (shift == 0 && phase == 0) require(y == x, std::string(type) + ": a zero shift is not a bit-exact pass-through");
                at_shifted += y * exact_phasor(-(1000 + shift) * n, rate);
                at_original += y * exact_phasor(-1000 * n, rate);
                at_image += y * exact_phasor(-(1000 - shift) * n, rate);
            }
            const long double amplitude = std::abs(at_shifted) / samples;
            require(std::abs(amplitude - 1) < 1e3 * tolerance, std::string(type) + ": shifted tone amplitude");
            if (shift != 0) {
                require(std::abs(at_original) / samples < 1e3 * tolerance && std::abs(at_image) / samples < 1e3 * tolerance,
                        std::string(type) + ": energy left at the original frequency or the image");
            }
        }
    }
}

// 3: the oscillator over 1e8 samples: exact phase, unit magnitude, no drift.
void long_run()
{
    constexpr std::int64_t rate = 48000, shift = 1234;
    s7::frequency_shifting::Oscillator<double> oscillator;
    oscillator.set_increment(s7::frequency_shifting::increment(static_cast<double>(shift), s7::Rate::from_hz(rate), "shift"));
    oscillator.set_phase(0);
    long double worst_phase = 0, worst_magnitude = 0;
    constexpr std::int64_t total = 100'000'000;
    for (std::int64_t n = 0; n < total; ++n) {
        const auto r = oscillator.next();
        if (n % 999'983 == 0 || n == total - 1) {  // a prime stride samples every resync position
            const Complex value(r.real(), r.imag());
            worst_magnitude = std::max(worst_magnitude, std::abs(std::abs(value) - 1));
            worst_phase = std::max(worst_phase, std::abs(std::arg(value * std::conj(exact_phasor(shift * n, rate)))));
        }
    }
    require(worst_phase < 1e-9L, "oscillator phase drifted: " + std::to_string(static_cast<double>(worst_phase)) + " rad");
    require(worst_magnitude < 1e-12L, "oscillator magnitude drifted");
    std::cout << "1e8 samples: largest phase error " << static_cast<double>(worst_phase) << " rad, magnitude error "
              << static_cast<double>(worst_magnitude) << "\n";
}

// 4: the same element shifts by the same Hz at two rates.
void rate_following()
{
    for (const std::int64_t rate : {336000, 672000}) {
        auto runtime = compile(tone_graph("C64", 10000, "FrequencyShifter", {{"shift_hz", -150000.0}}), static_cast<double>(rate));
        Complex at_shifted{};
        const std::int64_t samples = rate / 100;  // 10 ms, whole periods of 140 kHz
        for (std::int64_t n = 0; n < samples; ++n) {
            runtime.step();
            at_shifted += read<s7::SignalType::C64>(runtime, "shift") * exact_phasor((150000 - 10000) * n, rate);
        }
        require(std::abs(std::abs(at_shifted) / samples - 1) < 1e-9L, "shift by -150 kHz at " + std::to_string(rate) + " Hz");
    }
}

// 5: refusals.
void refusals()
{
    const auto expect = [](const std::string& errors, const std::string& fragment, const std::string& what) {
        require(errors.find(fragment) != std::string::npos, what + " not refused as expected: " + errors);
    };
    const auto at_half = validation_errors(tone_graph("C64", 1000, "FrequencyShifter", {{"shift_hz", 24000.0}}), 48000);
    expect(at_half, "Element 'shift'", "a shift of half the rate names the element");
    expect(at_half, "below half the rate", "a shift of half the rate");
    require(validation_errors(tone_graph("C64", 1000, "FrequencyShifter", {{"shift_hz", 24000.0}}), 96000).empty(),
            "the same shift is valid at a higher rate");
    boost::json::value real = boost::json::object{{"name", "real"},
        {"elements", boost::json::array{element("x", "AnalogOscillator", {{"type", "F64"}}),
                                        element("shift", "FrequencyShifter", {{"type", "F64"}})}},
        {"connections", boost::json::array{wire("x", "shift")}}};
    expect(validation_errors(real, 48000), "F64", "a real signal type");
}

// 6: the controlled variant.
void controlled()
{
    constexpr std::int64_t rate = 48000;
    {   // A constant input equals the fixed shifter, bit for bit.
        auto json = tone_graph("C64", 1000, "ControlledFrequencyShifter", {{"phase", 0.75}},
                               boost::json::array{element("amount", "Constant", {{"type", "F64"}, {"value", 1234.0}}),
                                                  element("fixed", "FrequencyShifter", {{"type", "C64"}, {"shift_hz", 1234.0}, {"phase", 0.75}})},
                               boost::json::array{wire("amount", "shift", 1), wire("tone", "fixed")});
        auto runtime = compile(json, rate);
        for (int n = 0; n < 5000; ++n) {
            runtime.step();
            require(read<s7::SignalType::C64>(runtime, "shift") == read<s7::SignalType::C64>(runtime, "fixed"),
                    "a constant control differs from FrequencyShifter");
        }
    }
    {   // A stepped shift: the phase is the exact sum of 2 pi shift[k] / rate.
        auto json = tone_graph("C64", 1000, "ControlledFrequencyShifter", {},
                               boost::json::array{element("amount", "StepGenerator",
                                                          {{"initial_value", 3000.0}, {"final_value", -5000.0}, {"start_time", 0.0103125}})},
                               boost::json::array{wire("amount", "shift", 1)});
        auto runtime = compile(json, rate);
        std::int64_t cycles_numerator = 0;  // sum of shift[k] over k < n (all whole Hz)
        for (std::int64_t n = 0; n < 2000; ++n) {
            runtime.step();
            const auto shift = static_cast<std::int64_t>(runtime.real_output_of("amount"));
            const Complex x = read<s7::SignalType::C64>(runtime, "tone"), y = read<s7::SignalType::C64>(runtime, "shift");
            require(std::abs(y - x * exact_phasor(cycles_numerator, rate)) < 1e-12L, "stepped shift lost phase continuity at " + std::to_string(n));
            cycles_numerator += shift;
        }
    }
    {   // An out-of-range shift faults the step.
        auto json = tone_graph("C64", 1000, "ControlledFrequencyShifter", {},
                               boost::json::array{element("amount", "Constant", {{"type", "F64"}, {"value", 30000.0}})},
                               boost::json::array{wire("amount", "shift", 1)});
        auto runtime = compile(json, rate);
        bool faulted = false;
        try { runtime.step(); } catch (const std::exception& error) {
            faulted = std::string(error.what()).find("below half the rate") != std::string::npos;
        }
        require(faulted, "an out-of-range control shift did not fault the step");
    }
}

void binary128_phase()
{
    using s7::SignalType;
    using F = s7::float128_t;
    // 1/8 + 2^-80 Hz and 2^-79 radians, respectively. Every eighth sample
    // is a whole base-frequency cycle, exposing the shift's tiny increment.
    constexpr auto shift = "0.125000000000000000000000827180612553027674871408692";
    constexpr auto negative = "-0.125000000000000000000000827180612553027674871408692";
    constexpr auto phase = "1.6543612251060553497428173841399257071316242218e-24";
    constexpr int change = 1536;
    constexpr F delta = 0x1p-80, initial = 2 * delta;
    boost::json::value graph = boost::json::object{{"name", "binary128 shifts"},
        {"elements", boost::json::array{
            element("one", "Constant", {{"type", "C128"}, {"value", boost::json::array{1, 0}}}),
            element("fixed", "FrequencyShifter", {{"shift_hz", shift}, {"phase", phase}}),
            element("tuning", "StepGenerator", {{"type", "F128"}, {"initial_value", shift}, {"final_value", negative},
                                                  {"start_time", change}}),
            element("controlled", "ControlledFrequencyShifter", {{"phase", phase}})}},
        {"connections", boost::json::array{wire("one", "fixed"), wire("one", "controlled"), wire("tuning", "controlled", 1)}}};
    auto runtime = compile(graph, 1);
    F worst{};
    for (int n = 0; n <= 4096; ++n) {
        runtime.step();
        const auto fixed = runtime.output_of<SignalType::C128>("fixed");
        const auto controlled = runtime.output_of<SignalType::C128>("controlled");
        if (n < change) require(fixed == controlled, "C128 fixed and controlled shifts differ at the same frequency");
        if (n % 8 != 0) continue;
        // For these samples the phase modulo a whole cycle is below 2^-65.
        // The linear sine approximation has error below 2^-195.
        const auto expected = [&](int steps) { return initial + 2 * s7::math::pi_v<F> * steps * delta; };
        const F error = std::max(s7::math::abs(fixed.imag() - expected(n)),
                                 s7::math::abs(controlled.imag() - expected(n <= change ? n : 2 * change - n)));
        const F bound = n == 0 ? 0x1p-125 : 0x1p-99;
        require(error < bound, "C128 phase lost precision at sample " + std::to_string(n) + ": " + s7::format_binary128(error));
        worst = std::max(error, worst);
    }
    std::cout << "C128 phase: maximum imaginary error " << s7::format_binary128(worst) << "\n";

    const auto narrow_amount = boost::json::array{element("amount", "Constant", {{"type", "F64"}, {"value", 0}})};
    const auto tuning_wire = boost::json::array{wire("amount", "shift", 1)};
    require(validation_errors(tone_graph("C32", 0, "ControlledFrequencyShifter", {}, narrow_amount, tuning_wire), 1).empty(),
            "C32 shifter no longer accepts an F64 control");
    require(!validation_errors(tone_graph("C128", 0, "ControlledFrequencyShifter", {}, narrow_amount, tuning_wire), 1).empty(),
            "C128 shifter accepted an F64 control without explicit conversion");
}
} // namespace

int main()
{
    try {
        s7::register_builtin_elements(s7::ElementRegistry::instance());
        exact_samples<s7::SignalType::C64>("C64", 1e-12L);
        exact_samples<s7::SignalType::C32>("C32", 1e-6L);
        exact_samples<s7::SignalType::C128>("C128", 1e-15L);
        long_run();
        rate_following();
        refusals();
        controlled();
        binary128_phase();
        std::cout << "frequency shifter checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
