// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: MIT-0

// CrossCorrelation, ArgMax, Conv2D and FFT2D in the runtime against fixtures
// from independent implementations (tools/gen_element_reference_fixtures.py):
// numpy.correlate (MATLAB xcorr's R_xy), scipy.signal.convolve2d, and
// numpy.fft.fft2 / fftshift.

#include "s7spectral/correlation.hpp"
#include "s7spectral/image2d.hpp"

#include <s7/core.hpp>
#include <s7/json_parse.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace s7;
namespace json = boost::json;

void require(bool ok, const std::string& message)
{
    if (!ok) throw std::runtime_error(message);
}

json::object fixture()
{
    std::ifstream in(S7_SPECTRAL_REFERENCE_FIXTURE);
    std::stringstream text;
    text << in.rdbuf();
    return parse_json(text.str()).as_object();
}

std::vector<double> numbers(const json::value& value)
{
    std::vector<double> out;
    for (const auto& v : value.as_array()) {
        if (v.is_array()) {
            for (const auto& w : v.as_array()) out.push_back(w.to_number<double>());
        } else {
            out.push_back(v.to_number<double>());
        }
    }
    return out;
}

// Two scalar streams played back one sample per step.
class Pair final : public Element {
public:
    Pair(std::vector<double> x, std::vector<double> y) : Element("Pair", true), x_(std::move(x)), y_(std::move(y))
    {
        register_output(0, "x", SignalType::F64, &out_[0]);
        register_output(1, "y", SignalType::F64, &out_[1]);
    }
    void step() override
    {
        out_[0] = x_.at(next_);
        out_[1] = y_.at(next_++);
    }

private:
    std::vector<double> x_, y_;
    double out_[2]{};
    std::size_t next_{};
};

// One fixed frame, published every step.
class Frame final : public ArrayElement {
public:
    Frame(ArrayDescriptor descriptor, const std::vector<double>& pixels)
        : ArrayElement("Frame"), descriptor_(descriptor),
          pool_(descriptor_, 1, 0, std::make_shared<ArrayMemoryBudget>(descriptor_.byte_size())),
          out_(register_array_output("out", descriptor_))
    {
        auto writer = pool_.try_acquire().value();
        if (descriptor_.type() == SignalType::U8) {
            auto v = writer.values<SignalType::U8>();
            for (std::size_t i = 0; i < v.size(); ++i) v[i] = static_cast<std::uint8_t>(pixels[i]);
        } else {
            auto v = writer.values<SignalType::F32>();
            for (std::size_t i = 0; i < v.size(); ++i) v[i] = static_cast<float>(pixels[i]);
        }
        value_ = std::move(writer).seal();
    }
    void step() override { static_cast<void>(out_.exchange({value_})); }

private:
    ArrayDescriptor descriptor_;
    ArrayPool pool_;
    ArrayOutputSlot& out_;
    ArrayPool::ReadLease value_;
};

void cross_correlation(const json::array& cases)
{
    for (const auto& value : cases) {
        const auto& c = value.as_object();
        const auto window = static_cast<std::size_t>(c.at("window").to_number<std::int64_t>());
        const auto max_lag = static_cast<std::size_t>(c.at("max_lag").to_number<std::int64_t>());
        const auto scaling_name = std::string(c.at("scaling").as_string());
        const auto scaling = scaling_name == "biased" ? s7spectral::CorrelationScaling::Biased
                           : scaling_name == "unbiased" ? s7spectral::CorrelationScaling::Unbiased
                           : scaling_name == "coeff" ? s7spectral::CorrelationScaling::Coeff : s7spectral::CorrelationScaling::None;
        const auto x = numbers(c.at("x")), y = numbers(c.at("y")), expected = numbers(c.at("output"));
        Schema schema("xcorr");
        schema.set_rate(Rate::from_hz(1));
        schema.add_element("pair", [=] { return std::make_unique<Pair>(x, y); });
        schema.add_element("xcorr", [=] { return std::make_unique<s7spectral::CrossCorrelation>(window, max_lag, 1, scaling); });
        schema.add_element("peak", [=] { return std::make_unique<s7spectral::ArgMax>(2 * max_lag + 1, SignalType::F64, -double(max_lag)); });
        schema.connect("pair", 0, "xcorr", 0);
        schema.connect("pair", 1, "xcorr", 1);
        schema.connect("xcorr", 0, "peak", 0);
        auto graph = Compiler::compile_experimental_arrays(schema);
        auto admission = static_cast<s7spectral::CrossCorrelation&>(*graph.elements.at("xcorr")).make_retention();
        NodeRuntime runtime(std::move(graph));
        for (std::size_t n = 0; n < x.size(); ++n) {
            runtime.step();
            require((runtime.real_output_of("xcorr", 1) == 1) == (n + 1 >= window), "CrossCorrelation valid once the window is full");
        }
        const auto out = runtime.try_retain_array_output("xcorr", 0, admission).value();
        const auto values = out.value.lease.values<SignalType::F64>();
        double worst = 0;
        for (std::size_t i = 0; i < values.size(); ++i) {
            worst = std::max(worst, std::abs(values[i] - expected[i]) / std::max(1.0, std::abs(expected[i])));
        }
        require(worst <= 1e-12, "CrossCorrelation " + scaling_name + " differs from numpy.correlate by " + std::to_string(worst));
        require(runtime.real_output_of("peak", 0) == c.at("peak_lag").to_number<double>(), "ArgMax gives the lag of the peak");
        std::cout << "CrossCorrelation window " << window << " " << scaling_name << ": max relative |S7 - numpy| = " << worst
                  << ", peak lag " << runtime.real_output_of("peak", 0) << '\n';
    }
}

void conv2d(const json::array& cases)
{
    std::size_t count = 0;
    for (const auto& value : cases) {
        const auto& c = value.as_object();
        const auto frame = c.at("frame").as_array();
        const auto rows = frame.size(), cols = frame.front().as_array().size();
        const auto pixels = numbers(c.at("frame")), expected = numbers(c.at("output"));
        std::vector<std::vector<double>> kernel;
        for (const auto& row : c.at("kernel").as_array()) kernel.push_back(numbers(row));
        const auto input_type = c.at("input_type").as_string() == "U8" ? SignalType::U8 : SignalType::F32;
        const auto mode_name = std::string(c.at("mode").as_string()), boundary_name = std::string(c.at("boundary").as_string());
        const auto mode = mode_name == "full" ? s7spectral::Conv2DMode::Full : mode_name == "valid" ? s7spectral::Conv2DMode::Valid
                                                                                                    : s7spectral::Conv2DMode::Same;
        const auto boundary = boundary_name == "wrap" ? s7spectral::Conv2DBoundary::Wrap
                            : boundary_name == "symm" ? s7spectral::Conv2DBoundary::Symm : s7spectral::Conv2DBoundary::Fill;
        const auto fill = c.at("fill_value").to_number<double>();
        for (const auto output_type : {SignalType::F32, SignalType::U8}) {
            Schema schema("conv2d");
            schema.set_rate(Rate::from_hz(1));
            const ArrayDescriptor shape(input_type, std::array{std::int64_t(rows), std::int64_t(cols)});
            schema.add_element("frame", [=] { return std::make_unique<Frame>(shape, pixels); });
            schema.add_element("conv", [=] {
                return std::make_unique<s7spectral::Conv2D>(rows, cols, kernel, mode, boundary, fill, input_type, output_type);
            });
            schema.connect("frame", 0, "conv", 0);
            auto graph = Compiler::compile_experimental_arrays(schema);
            auto admission = static_cast<s7spectral::Conv2D&>(*graph.elements.at("conv")).make_retention();
            NodeRuntime runtime(std::move(graph));
            runtime.step();
            const auto out = runtime.try_retain_array_output("conv", 0, admission).value();
            if (output_type == SignalType::F32) {
                const auto values = out.value.lease.values<SignalType::F32>();
                require(values.size() == expected.size(), "Conv2D output size as scipy " + mode_name);
                for (std::size_t i = 0; i < values.size(); ++i) {
                    // F32 output: within one F32 rounding of the F64 reference.
                    require(std::abs(values[i] - expected[i]) <= 1e-6 * std::max(1.0, std::abs(expected[i])),
                            "Conv2D " + std::string(c.at("kernel_name").as_string()) + " " + mode_name + " " + boundary_name + " pixel " +
                                std::to_string(i));
                }
            } else {
                const auto values = out.value.lease.values<SignalType::U8>();
                require(out.value.image && out.value.image->pixel_format == ImagePixelFormat::Gray8, "Conv2D U8 output is a Gray8 frame");
                for (std::size_t i = 0; i < values.size(); ++i) {
                    const double clamped = std::clamp(std::nearbyint(expected[i]), 0.0, 255.0);
                    require(values[i] == clamped, "Conv2D U8 output is the reference rounded half-even and saturated");
                }
            }
            ++count;
        }
    }
    std::cout << "Conv2D: " << count << " configurations match scipy.signal.convolve2d\n";
}

void fft2d(const json::array& cases)
{
    for (const auto& value : cases) {
        const auto& c = value.as_object();
        const auto rows = static_cast<std::size_t>(c.at("rows").to_number<std::int64_t>());
        const auto cols = static_cast<std::size_t>(c.at("cols").to_number<std::int64_t>());
        const auto pixels = numbers(c.at("frame")), real = numbers(c.at("real")), imag = numbers(c.at("imag"));
        const auto norm_name = std::string(c.at("norm").as_string());
        const auto norm = norm_name == "ortho" ? s7spectral::FFT2DNorm::Ortho : norm_name == "forward" ? s7spectral::FFT2DNorm::Forward
                                                                                                       : s7spectral::FFT2DNorm::Backward;
        const bool shift = c.at("shift").as_bool();
        Schema schema("fft2d");
        schema.set_rate(Rate::from_hz(1));
        const ArrayDescriptor shape(SignalType::U8, std::array{std::int64_t(rows), std::int64_t(cols)});
        schema.add_element("frame", [=] { return std::make_unique<Frame>(shape, pixels); });
        schema.add_element("fft", [=] {
            return std::make_unique<s7spectral::FFT2D>(rows, cols, SignalType::U8, norm, shift, s7spectral::FFT2DOutput::Complex);
        });
        schema.connect("frame", 0, "fft", 0);
        auto graph = Compiler::compile_experimental_arrays(schema);
        auto admission = static_cast<s7spectral::FFT2D&>(*graph.elements.at("fft")).make_retention();
        NodeRuntime runtime(std::move(graph));
        runtime.step();
        const auto out = runtime.try_retain_array_output("fft", 0, admission).value();
        const auto values = out.value.lease.values<SignalType::C32>();
        double largest = 0, worst = 0;
        for (std::size_t i = 0; i < values.size(); ++i) largest = std::max(largest, std::hypot(real[i], imag[i]));
        for (std::size_t i = 0; i < values.size(); ++i) {
            worst = std::max(worst, std::hypot(values[i].real() - real[i], values[i].imag() - imag[i]) / largest);
        }
        // Single-precision FFTW against numpy's double: relative to the largest bin.
        require(worst <= 2e-6, "FFT2D " + norm_name + (shift ? " shifted" : "") + " differs from numpy.fft.fft2 by " + std::to_string(worst));
        std::cout << "FFT2D " << rows << "x" << cols << " " << norm_name << (shift ? " shift" : "") << ": max |S7 - numpy| / max|X| = "
                  << worst << '\n';
    }
}

} // namespace

int main()
try {
    const auto f = fixture();
    cross_correlation(f.at("cross_correlation").as_array());
    conv2d(f.at("conv2d").as_array());
    fft2d(f.at("fft2d").as_array());
    std::cout << "correlation and 2D elements: OK\n";
    return 0;
} catch (const std::exception& ex) {
    std::cerr << "correlation_image_smoke: " << ex.what() << '\n';
    return 1;
}
