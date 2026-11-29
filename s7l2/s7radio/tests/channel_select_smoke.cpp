// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

// SDR channel selection offline (docs/FREQUENCY_SHIFTER.md, check 7): a
// 672 kS/s capture holds two FM stations at -150 kHz (1 kHz tone) and
// +150 kHz (1.7 kHz tone). FrequencyShifter (+150 kHz) brings station A to
// 0 Hz, a Resampler declaring 336 kHz decimates (its anti-aliasing removes
// station B), and FmDemodulator recovers station A's tone. Measured: the
// recovered tone's amplitude and the residue of station B's tone.

#include "radio.hpp"

#include <s7/core.hpp>

#include <cmath>
#include <complex>
#include <cstdio>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>

namespace {
void require(const bool ok, const std::string& message)
{
    if (!ok) throw std::runtime_error(message);
}

boost::json::object element(const std::string& id, const std::string& type, boost::json::object params)
{
    return {{"id", id}, {"type", type}, {"params", std::move(params)}};
}

boost::json::object wire(const std::string& from, const std::string& to, int port = 0)
{
    return {{"from_element", from}, {"from_port", 0}, {"to_element", to}, {"to_port", port}};
}
} // namespace

int main()
{
    try {
        auto& registry = s7::ElementRegistry::instance();
        s7::register_builtin_elements(registry);
        s7::radio::register_elements(registry);
        constexpr double capture = 672000;
        boost::json::value json = boost::json::object{{"name", "channel_select"},
            {"elements", boost::json::array{
                element("tone_a", "AnalogOscillator", {{"type", "F64"}, {"amplitude", 0.5}, {"frequency_hz", 1000}}),
                element("fm_a", "FmModulator", {{"deviation_hz", 75000}}),
                element("place_a", "FrequencyShifter", {{"type", "C32"}, {"shift_hz", -150000.0}}),
                element("tone_b", "AnalogOscillator", {{"type", "F64"}, {"amplitude", 0.5}, {"frequency_hz", 1700}}),
                element("fm_b", "FmModulator", {{"deviation_hz", 75000}}),
                element("place_b", "FrequencyShifter", {{"type", "C32"}, {"shift_hz", 150000.0}}),
                element("capture", "Adder", {{"type", "C32"}}),
                element("select", "FrequencyShifter", {{"type", "C32"}, {"shift_hz", 150000.0}}),
                element("channel", "Resampler", {{"type", "C32"}, {"output_rate_hz", 336000}}),
                element("demod", "FmDemodulator", {{"deviation_hz", 75000}})}},
            {"connections", boost::json::array{
                wire("tone_a", "fm_a"), wire("fm_a", "place_a"), wire("tone_b", "fm_b"), wire("fm_b", "place_b"),
                wire("place_a", "capture", 0), wire("place_b", "capture", 1), wire("capture", "select"),
                wire("select", "channel"), wire("channel", "demod")}}};
        require(s7::configure_schema_discretization(json, 1 / capture), "configure the capture rate");
        auto schema = s7::SchemaLibraryLoader::build_schema(json);
        const auto checked = s7::Validator::validate(schema);
        std::string errors;
        for (const auto& e : checked.errors) errors += e + "\n";
        require(checked.ok(), "channel selection graph does not validate:\n" + errors);
        const auto graph = s7::Compiler::compile(schema);
        require(graph.rates.at("demod") == s7::Rate::from_hz(336000) && graph.rates.at("select") == s7::Rate::from_hz(672000),
                "the Resampler's declared 336 kHz reaches the demodulator");
        s7::NodeRuntime runtime(s7::Compiler::compile(schema));
        runtime.set_model_time_rate(s7::Rate::from_hz(capture));

        // Measure over 0.1 s (whole periods of both tones) after 0.05 s.
        const auto settle = static_cast<std::int64_t>(0.05 * capture), window = static_cast<std::int64_t>(0.1 * capture);
        std::complex<double> wanted{}, unwanted{};
        for (std::int64_t n = 0; n < settle + window; ++n) {
            runtime.step();
            if (n < settle) continue;
            const double t = static_cast<double>(n) / capture, y = runtime.real_output_of("demod");
            wanted += y * std::polar(1.0, -2 * std::numbers::pi * 1000 * t);
            unwanted += y * std::polar(1.0, -2 * std::numbers::pi * 1700 * t);
        }
        const double a = 2 * std::abs(wanted) / static_cast<double>(window), b = 2 * std::abs(unwanted) / static_cast<double>(window);
        std::printf("station A tone: %.6f (sent 0.5); station B tone residue: %.3g (%.1f dB below)\n", a, b, 20 * std::log10(a / b));
        require(std::abs(a - 0.5) < 0.005, "station A's tone is not recovered at its amplitude");
        require(20 * std::log10(a / b) > 60, "station B leaks into the selected channel");
        std::cout << "channel selection passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
