// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "radio.hpp"
#include <s7/element_registry.hpp>
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <limits>
#include <numbers>
#include <stdexcept>

int main() {
    auto& registry = s7::ElementRegistry::instance();
    s7::radio::register_elements(registry);
    const auto create = [&](const char* type, const boost::json::object& overrides = {}) {
        const auto& descriptor = *registry.find(type);
        const auto params = s7::checked_params(type, descriptor.metadata(), overrides);
        return descriptor.create({descriptor.metadata(), params});
    };

    double message{};
    const std::array input{s7::bind_input<s7::SignalType::F64>(message)};
    auto am = create("AmModulator", {{"depth", 1}});
    am->bind_inputs(input);
    for (const double sample : {-1.0, 0.0, 1.0}) {
        message = sample;
        am->step();
        if (am->output_ports().front().as<std::complex<float>>() !=
            std::complex<float>(static_cast<float>((1 + sample) / 2), 0)) return 1;
    }

    am = create("AmModulator", {{"depth", 0.6}});
    am->bind_inputs(input);
    auto am_demod = create("AmDemodulator", {{"depth", 0.6}});
    std::complex<float> received{};
    const std::array am_iq{s7::bind_input<s7::SignalType::C32>(received)};
    am_demod->bind_inputs(am_iq);
    for (const double sample : {-1.0, -0.25, 0.0, 0.5, 1.0}) {
        message = sample;
        am->step();
        received = am->output_ports().front().as<std::complex<float>>() * std::complex<float>(0, 1);
        am_demod->step();
        if (std::abs(am_demod->output_ports().front().as<double>() - sample) > 1e-6) return 5;
    }

    // The FM elements follow the run's rate: no declared rate, coefficients
    // computed in adopt_rate (which compilation calls before the first step).
    const boost::json::object fm_params{{"deviation_hz", 12000}};
    const auto rate = s7::Rate::reduced(48000, 1);
    auto fm = create("FmModulator", fm_params);
    if (fm->declared_rate()) return 2;
    fm->bind_inputs(input);
    try { fm->step(); return 13; } catch (const std::logic_error&) {}  // no rate adopted yet
    fm->adopt_rate(rate);
    auto demod = create("FmDiscriminator");
    auto fm_demod = create("FmDemodulator", fm_params);
    if (fm_demod->declared_rate() || demod->declared_rate()) return 6;
    fm_demod->adopt_rate(rate);
    const std::array iq{s7::bind_input<s7::SignalType::C32>(
        fm->output_ports().front().as<std::complex<float>>())};
    demod->bind_inputs(iq);
    fm_demod->bind_inputs(iq);
    message = 0;
    fm->step();
    demod->step();
    fm_demod->step();
    if (demod->output_ports().front().as<double>() != 0 || fm_demod->output_ports().front().as<double>() != 0) return 3;
    for (const double sample : {1.0, 0.5, 1.0, -1.0, -1.0, -1.0, -1.0}) {
        message = sample;
        fm->step();
        demod->step();
        fm_demod->step();
        if (std::abs(demod->output_ports().front().as<double>() - sample * std::numbers::pi / 2) > 1e-6 ||
            std::abs(std::abs(fm->output_ports().front().as<std::complex<float>>()) - 1) > 1e-6) return 4;
        if (std::abs(fm_demod->output_ports().front().as<double>() - sample) > 1e-6) return 7;
    }
    fm_demod->bind_inputs(am_iq);
    received = {};
    fm_demod->step();
    if (fm_demod->output_ports().front().as<double>() != 0) return 8;
    received = {1, 0};
    fm_demod->step();
    if (fm_demod->output_ports().front().as<double>() != 0) return 9;
    try { (void)create("AmDemodulator", {{"depth", 0}}); return 10; }
    catch (const std::invalid_argument&) {}
    // A deviation of half the rate is refused at that rate, accepted at a higher one.
    auto wide = create("FmDemodulator", {{"deviation_hz", 24000}});
    try { wide->adopt_rate(rate); return 11; }
    catch (const std::invalid_argument&) {}
    wide->adopt_rate(s7::Rate::reduced(96000, 1));
    received = {std::numeric_limits<float>::infinity(), 0};
    for (auto* receiver : {am_demod.get(), fm_demod.get()}) {
        try { receiver->step(); return 12; }
        catch (const std::domain_error&) {}
    }

    // FM stereo: refused below 160 kHz; at two rates it separates a left-only
    // 1 kHz tone from a generated ITU-R BS.450 multiplex (19 kHz sine pilot,
    // sine-phase 38 kHz subcarrier) and gives the same level at both.
    auto decoder = create("FmStereoDecoder", {{"deemphasis_us", 50}});
    if (decoder->declared_rate()) return 20;
    try { decoder->adopt_rate(s7::Rate::reduced(100000, 1)); return 21; }
    catch (const std::invalid_argument&) {}
    double levels[2]{};
    int index = 0;
    for (const std::uint64_t hz : {192000u, 240000u}) {
        decoder = create("FmStereoDecoder", {{"deemphasis_us", 50}});
        decoder->adopt_rate(s7::Rate::reduced(hz, 1));
        double multiplex{};
        const std::array mpx{s7::bind_input<s7::SignalType::F64>(multiplex)};
        decoder->bind_inputs(mpx);
        const double tau = 2 * std::numbers::pi;
        const auto settle = static_cast<std::uint64_t>(0.4 * hz), window = static_cast<std::uint64_t>(0.2 * hz);
        std::complex<double> left{}, right{};
        for (std::uint64_t n = 0; n < settle + window; ++n) {
            const double t = static_cast<double>(n) / static_cast<double>(hz);
            const double l = 0.5 * std::sin(tau * 1000 * t), r = 0;
            multiplex = 0.45 * (l + r) + 0.1 * std::sin(tau * 19000 * t) + 0.45 * (l - r) * std::sin(tau * 38000 * t);
            decoder->step();
            if (n < settle) continue;
            const auto tone = std::polar(1.0, -tau * 1000 * t);
            left += static_cast<double>(decoder->output_ports()[0].as<float>()) * tone;
            right += static_cast<double>(decoder->output_ports()[1].as<float>()) * tone;
        }
        const double l_amplitude = 2 * std::abs(left) / static_cast<double>(window);
        const double r_amplitude = 2 * std::abs(right) / static_cast<double>(window);
        std::printf("FM stereo at %llu Hz: left %.5f, right %.6f, separation %.1f dB\n", static_cast<unsigned long long>(hz),
                    l_amplitude, r_amplitude, 20 * std::log10(l_amplitude / r_amplitude));
        if (!(l_amplitude > 0.3 && 20 * std::log10(l_amplitude / r_amplitude) > 30)) return 22;
        levels[index++] = l_amplitude;
    }
    if (std::abs(levels[0] - levels[1]) > 0.01 * levels[0]) return 23;  // the same physical response at both rates
    return 0;
}
