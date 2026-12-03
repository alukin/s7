// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: MIT-0

#include "s7spectral/audio_block_psd.hpp"
#include "s7spectral/block_convolver.hpp"
#include "s7spectral/correlation.hpp"
#include "s7spectral/image2d.hpp"
#include "s7spectral/fft_element.hpp"
#include "s7spectral/fourier_element.hpp"
#include "s7spectral/spectral_window.hpp"
#include "s7spectral/vector_fft.hpp"
#include "s7spectral/vector_psd.hpp"

#include "s7/metadata_json.hpp"
#include "spectral_metadata.hpp"
#include "s7/element_plugin.hpp"
#include "s7/element_registry.hpp"

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

// s7spectral is built out of tree against the installed S7 SDK
// (find_package(s7core)); it is the reference third-party plugin.

static const S7PluginInfo plugin_info{
    .api_version = S7_PLUGIN_API_VERSION,
    .element_count = 10,
    .plugin_name = "s7spectral",
    .plugin_version = "1.0.0",
    .author = "S7 Project",
};

static const char plugin_manifest_json[] = R"json(
{
  "plugin_name": "s7spectral",
  "plugin_version": "1.0.0",
  "author": "S7 Project",
  "description": "Spectral analysis elements; reference out-of-tree plugin.",
  "element_count": 10,
  "elements": ["WindowedFFT", "FourierCoefficient", "VectorFFT", "VectorPSD", "AudioBlockPSD", "CrossCorrelation", "ArgMax", "Conv2D", "FFT2D", "FFTBlockConvolver"]
}
)json";

extern "C" {

const S7PluginInfo* s7_plugin_query()
{
    return &plugin_info;
}

const char* s7_plugin_manifest_json()
{
    return plugin_manifest_json;
}

} // extern "C"

namespace {

s7spectral::WindowType window_type_from_name(const std::string& name)
{
    using s7spectral::WindowType;
    if (name == "RECTANGULAR") return WindowType::RECTANGULAR;
    if (name == "HANN") return WindowType::HANN;
    if (name == "HAMMING") return WindowType::HAMMING;
    if (name == "BLACKMAN") return WindowType::BLACKMAN;
    if (name == "BLACKMAN_HARRIS") return WindowType::BLACKMAN_HARRIS;
    if (name == "NUTTALL") return WindowType::NUTTALL;
    throw std::invalid_argument("WindowedFFT: unknown window_type '" + name + "'.");
}

} // namespace

extern "C" {

void s7_register_elements(void* registry_ptr)
{
    auto* registry = static_cast<s7::ElementRegistry*>(registry_ptr);
    static const s7::ElementMetadataLibrary metadata(s7::resources::spectral_metadata);
    if (!registry->find("FourierCoefficient")) registry->register_element(s7::ElementDescriptor(
        "FourierCoefficient", [](const s7::ElementCreationContext& ctx) {
            return std::make_unique<s7spectral::FourierCoefficient>(ctx.get_real("frequency_hz"),ctx.get_real("window_time"),ctx.get_real("hop_time"));
        }, metadata.at("FourierCoefficient")));
    if (!registry->find("FFTBlockConvolver")) registry->register_element(s7::ElementDescriptor(
        "FFTBlockConvolver", [](const s7::ElementCreationContext& ctx) {
            std::vector<double> taps;
            if (ctx.has_param("taps")) {
                const auto& values = ctx.params.at("taps").as_array();
                taps.reserve(values.size());
                for (const auto& value : values) taps.push_back(value.to_number<double>());
            } else {
                taps.push_back(1.);
            }
            return std::make_unique<s7spectral::FFTBlockConvolver>(
                ctx.has_param("fft_size") ? ctx.get_int("fft_size") : 128,
                ctx.has_param("block_size") ? ctx.get_int("block_size") : 64, taps);
        }, metadata.at("FFTBlockConvolver")));
    if (!registry->find("VectorFFT")) registry->register_element(s7::ElementDescriptor(
        "VectorFFT", [](const s7::ElementCreationContext& ctx) {
            return std::make_unique<s7spectral::VectorFFT>(
                static_cast<std::size_t>(ctx.get_int("components")), ctx.params.at("inverse").as_bool(),
                static_cast<std::size_t>(ctx.get_int("execution_slots")));
        }, metadata.at("VectorFFT"), true));
    if (!registry->find("AudioBlockPSD")) registry->register_element(s7::ElementDescriptor(
        "AudioBlockPSD", [](const s7::ElementCreationContext& ctx) {
            return std::make_unique<s7spectral::AudioBlockPSD>(
                static_cast<std::size_t>(ctx.get_int("channels")), static_cast<std::size_t>(ctx.get_int("components")));
        }, metadata.at("AudioBlockPSD"), true));
    if (!registry->find("VectorPSD")) registry->register_element(s7::ElementDescriptor(
        "VectorPSD", [](const s7::ElementCreationContext& ctx) {
            const auto sample_rate = ctx.get_real("sample_rate_hz");
            const auto rate = sample_rate > 0 ? std::optional{s7::Rate::from_hz(sample_rate)} : std::nullopt;
            const auto units = ctx.get_string("units") == "per_hz" ? s7::SpectrumUnits::PowerPerHz
                                                                  : s7::SpectrumUnits::PowerPerBin;
            return std::make_unique<s7spectral::VectorPSD>(
                static_cast<std::size_t>(ctx.get_int("components")), units, rate,
                static_cast<std::size_t>(ctx.get_int("execution_slots")));
        }, metadata.at("VectorPSD"), true));
    if (!registry->find("CrossCorrelation")) registry->register_element(s7::ElementDescriptor(
        "CrossCorrelation", [](const s7::ElementCreationContext& ctx) {
            const auto scaling = ctx.get_string("scaling");
            const auto kind = scaling == "biased" ? s7spectral::CorrelationScaling::Biased
                            : scaling == "unbiased" ? s7spectral::CorrelationScaling::Unbiased
                            : scaling == "coeff" ? s7spectral::CorrelationScaling::Coeff : s7spectral::CorrelationScaling::None;
            return std::make_unique<s7spectral::CrossCorrelation>(
                static_cast<std::size_t>(ctx.get_int("window")), static_cast<std::size_t>(ctx.get_int("max_lag")),
                static_cast<std::size_t>(ctx.get_int("hop")), kind);
        }, metadata.at("CrossCorrelation"), true));
    if (!registry->find("ArgMax")) registry->register_element(s7::ElementDescriptor(
        "ArgMax", [](const s7::ElementCreationContext& ctx) {
            return std::make_unique<s7spectral::ArgMax>(
                static_cast<std::size_t>(ctx.get_int("length")),
                ctx.get_string("element_type") == "F32" ? s7::SignalType::F32 : s7::SignalType::F64, ctx.get_real("index_offset"));
        }, metadata.at("ArgMax"), true));
    if (!registry->find("Conv2D")) registry->register_element(s7::ElementDescriptor(
        "Conv2D", [](const s7::ElementCreationContext& ctx) {
            std::vector<std::vector<double>> kernel;
            const auto* rows = ctx.params.at("kernel").if_array();
            if (!rows) throw std::invalid_argument("Conv2D kernel must be an array of rows.");
            for (const auto& row : *rows) {
                const auto* values = row.if_array();
                if (!values) throw std::invalid_argument("Conv2D kernel rows must be arrays of numbers.");
                auto& out = kernel.emplace_back();
                for (const auto& value : *values) {
                    if (!value.is_number()) throw std::invalid_argument("Conv2D kernel entries must be numbers.");
                    out.push_back(value.to_number<double>());
                }
            }
            const auto mode = ctx.get_string("mode"), boundary = ctx.get_string("boundary");
            const auto type = [](const std::string& name) { return name == "F32" ? s7::SignalType::F32 : s7::SignalType::U8; };
            return std::make_unique<s7spectral::Conv2D>(
                static_cast<std::size_t>(ctx.get_int("rows")), static_cast<std::size_t>(ctx.get_int("cols")), std::move(kernel),
                mode == "full" ? s7spectral::Conv2DMode::Full : mode == "valid" ? s7spectral::Conv2DMode::Valid : s7spectral::Conv2DMode::Same,
                boundary == "wrap" ? s7spectral::Conv2DBoundary::Wrap : boundary == "symm" ? s7spectral::Conv2DBoundary::Symm
                                                                                       : s7spectral::Conv2DBoundary::Fill,
                ctx.get_real("fill_value"), type(ctx.get_string("input_type")), type(ctx.get_string("output_type")));
        }, metadata.at("Conv2D"), true));
    if (!registry->find("FFT2D")) registry->register_element(s7::ElementDescriptor(
        "FFT2D", [](const s7::ElementCreationContext& ctx) {
            const auto norm = ctx.get_string("norm"), output = ctx.get_string("output");
            return std::make_unique<s7spectral::FFT2D>(
                static_cast<std::size_t>(ctx.get_int("rows")), static_cast<std::size_t>(ctx.get_int("cols")),
                ctx.get_string("input_type") == "F32" ? s7::SignalType::F32 : s7::SignalType::U8,
                norm == "ortho" ? s7spectral::FFT2DNorm::Ortho : norm == "forward" ? s7spectral::FFT2DNorm::Forward
                                                                                   : s7spectral::FFT2DNorm::Backward,
                ctx.params.at("shift").as_bool(),
                output == "complex" ? s7spectral::FFT2DOutput::Complex
                : output == "log_magnitude_u8" ? s7spectral::FFT2DOutput::LogMagnitudeU8 : s7spectral::FFT2DOutput::Magnitude);
        }, metadata.at("FFT2D"), true));
    if (!registry->find("WindowedFFT")) registry->register_element(s7::ElementDescriptor(
        "WindowedFFT",
        [](const s7::ElementCreationContext& ctx) {
            const auto fft_size = ctx.has_param("fft_size") ? ctx.get_int("fft_size") : 1024;
            const auto hop_size = ctx.has_param("hop_size") ? ctx.get_int("hop_size") : 512;
            if (fft_size <= 0 || hop_size <= 0) {
                throw std::invalid_argument("WindowedFFT: fft_size and hop_size must be positive.");
            }
            return std::make_unique<s7spectral::WindowedFFT>(
                static_cast<std::uint32_t>(fft_size),
                static_cast<std::uint32_t>(hop_size),
                std::nullopt,  // follows its domain's rate
                window_type_from_name(ctx.has_param("window_type") ? ctx.get_string("window_type") : "HANN"));
        },
        metadata.at("WindowedFFT")));
}

} // extern "C"
