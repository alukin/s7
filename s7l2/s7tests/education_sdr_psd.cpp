// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagram_harness.hpp"
#include "../s7spectral/tests/direct_dft.hpp"
#include <s7/builtin_element_registry.hpp>
#include <s7/plugin_loader.hpp>
#include <s7/schema_library.hpp>

#include <array>
#include <complex>
#include <filesystem>
#include <iostream>
#include <numbers>

namespace {
constexpr std::size_t count = 64;

void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

void verify(boost::json::object doc, unsigned sample_rate)
{
    auto& model = doc.at("schema").as_object();
    if (sample_rate != 64000)
        model.at("elements").as_array()[1].as_object().at("params").as_object()["sample_rate_hz"] = sample_rate;
    auto schema = s7::SchemaLibraryLoader::build_schema(model);
    schema.set_rate(s7::Rate::from_seconds(doc.at("dt").to_number<double>()));
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));

    std::array<std::complex<long double>, count> windowed{};
    long double energy = 0, weighted_power = 0;
    for (std::size_t n = 0; n < count; ++n) {
        const auto phase = 2 * std::numbers::pi_v<long double> * n / count;
        const auto tone = std::polar(.5L, 7.25L * phase) + std::polar(1.L / 64, -14 * phase);
        const std::complex<long double> iq{std::round(32768 * tone.real()) / 32768,
                                           std::round(32768 * tone.imag()) / 32768};
        const auto weight = std::pow(std::sin(phase / 2), 2);
        energy += weight * weight;
        windowed[n] = iq * weight;
        weighted_power += std::norm(windowed[n]);
    }
    const auto bins = s7spectral::test::direct_dft<long double>(windowed);
    s7::ArrayPool::Retention admission;
    for (unsigned step = 1; step <= 128; ++step) {
        runtime.step();
        if (step == 1) {
            const auto* descriptor = runtime.array_output_descriptor("psd", 0);
            require(descriptor && runtime.admit_array_output("psd", 0, admission, 1, descriptor->byte_size()).has_value(),
                    "PSD reader admission failed");
        }
        const auto sample = runtime.try_retain_array_output("psd", 0, admission);
        require(sample && sample->domain_step == step && sample->rate == s7::Rate{1000,1}, "wrong row timing");
        const auto& axis = sample->value.spectrum;
        require(axis && axis->window == s7::SpectrumWindow::PeriodicHann &&
                axis->units == s7::SpectrumUnits::PowerPerHz && axis->sample_rate == s7::Rate{sample_rate,1},
                "wrong window, units or physical frequency axis");
        const auto values = sample->value.lease.values<s7::SignalType::F32>();
        require(values.size() == count, "missing signed frequency bins");
        double integrated = 0;
        for (std::size_t k = 0; k < count; ++k) {
            const auto expected = std::norm(bins[k]) / (sample_rate * energy);
            require(std::abs(values[k] - expected) < 3e-6L * expected + 2e-13L, "bin differs from direct DFT");
            integrated += values[k] * (double(sample_rate) / count);
        }
        require(std::abs(integrated - weighted_power / energy) < 2e-7L, "integrated PSD differs from time-domain power");
    }
}
}

int main(int argc, char** argv) try {
    require(argc == 3, "expected plugin and saved diagram paths");
    if (!std::filesystem::exists(argv[1])) {
        std::cerr << "SDR03 requires the optional s7spectral SDK plugin\n";
        return 77;
    }
    auto& registry = s7::ElementRegistry::instance();
    s7::register_builtin_elements(registry);
    s7::PluginLoader plugins;
    require(plugins.load_plugin(argv[1], registry), "cannot load the spectral plugin");
    const auto doc = s7tests::read_json_object(argv[2]);
    verify(doc, 64000);
    verify(doc, 128000);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
