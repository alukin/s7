// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: MIT-0

#include "fftw_planner.hpp"
#include "s7spectral/image2d.hpp"

#include <fftw3.h>

#include <algorithm>
#include <limits>

namespace s7spectral {
namespace {

constexpr std::size_t kMaxSide = 2048;

void check_frame(std::size_t rows, std::size_t cols, const char* who)
{
    if (rows < 1 || cols < 1 || rows > kMaxSide || cols > kMaxSide) {
        throw std::invalid_argument(std::string(who) + " frame rows and cols must be 1 to 2048.");
    }
}

void check_input_type(s7::SignalType type, const char* who)
{
    if (type != s7::SignalType::U8 && type != s7::SignalType::F32) throw std::invalid_argument(std::string(who) + " input must be U8 or F32.");
}

s7::ArrayDescriptor frame(s7::SignalType type, std::size_t rows, std::size_t cols)
{
    return s7::ArrayDescriptor(type, std::array{static_cast<std::int64_t>(rows), static_cast<std::int64_t>(cols)});
}

std::shared_ptr<s7::ArrayMemoryBudget> budget(const s7::ArrayDescriptor& descriptor)
{
    return std::make_shared<s7::ArrayMemoryBudget>(3 * descriptor.byte_size());
}

// Reads a U8 or F32 [rows, cols] frame as doubles.
void read_frame(const s7::ArrayInputBinding& input, s7::SignalType type, std::vector<double>& out)
{
    if (type == s7::SignalType::U8) {
        const auto values = input.values<s7::SignalType::U8>();
        for (std::size_t i = 0; i < values.size(); ++i) out[i] = values[i];
    } else {
        const auto values = input.values<s7::SignalType::F32>();
        for (std::size_t i = 0; i < values.size(); ++i) {
            if (!std::isfinite(values[i])) throw std::domain_error("2D processing needs finite pixel values.");
            out[i] = values[i];
        }
    }
}

std::uint8_t to_u8(double value)
{
    const double rounded = std::nearbyint(value); // half-even in the default rounding mode
    return static_cast<std::uint8_t>(std::clamp(rounded, 0.0, 255.0));
}

} // namespace

Conv2D::Conv2D(std::size_t rows, std::size_t cols, std::vector<std::vector<double>> kernel, Conv2DMode mode,
               Conv2DBoundary boundary, double fill_value, s7::SignalType input_type, s7::SignalType output_type)
    : ArrayElement("Conv2D"), rows_(rows), cols_(cols), krows_(kernel.size()), kcols_(kernel.empty() ? 0 : kernel[0].size()),
      mode_(mode), boundary_(boundary), fill_(fill_value), input_type_(input_type), output_type_(output_type),
      descriptor_([&] {
          check_frame(rows, cols, "Conv2D");
          if (krows_ < 1 || kcols_ < 1 || krows_ > 64 || kcols_ > 64) throw std::invalid_argument("Conv2D kernel must be 1x1 to 64x64.");
          switch (mode) {
          case Conv2DMode::Full: out_rows_ = rows + krows_ - 1; out_cols_ = cols + kcols_ - 1; break;
          case Conv2DMode::Same: out_rows_ = rows; out_cols_ = cols; break;
          case Conv2DMode::Valid:
              if (krows_ > rows || kcols_ > cols) throw std::invalid_argument("Conv2D valid mode needs a kernel no larger than the frame.");
              out_rows_ = rows - krows_ + 1; out_cols_ = cols - kcols_ + 1; break;
          }
          if (output_type != s7::SignalType::U8 && output_type != s7::SignalType::F32) throw std::invalid_argument("Conv2D output must be U8 or F32.");
          return frame(output_type, out_rows_, out_cols_);
      }()),
      pool_(descriptor_, 2, 1, budget(descriptor_)), output_(register_array_output(s7::port_names::out, descriptor_)),
      frame_(rows * cols)
{
    check_input_type(input_type, "Conv2D");
    for (const auto& row : kernel) {
        if (row.size() != kcols_) throw std::invalid_argument("Conv2D kernel rows must all have the same length.");
        for (const double v : row) {
            if (!std::isfinite(v)) throw std::invalid_argument("Conv2D kernel must be finite.");
            kernel_.push_back(v);
        }
    }
    if (!std::isfinite(fill_value)) throw std::invalid_argument("Conv2D fill_value must be finite.");
    // scipy's 'same' output is centred on 'full': it starts at ((K-1)/2, (L-1)/2) rounded down.
    if (mode == Conv2DMode::Same) { row0_ = static_cast<std::int64_t>((krows_ - 1) / 2); col0_ = static_cast<std::int64_t>((kcols_ - 1) / 2); }
    if (mode == Conv2DMode::Valid) { row0_ = static_cast<std::int64_t>(krows_ - 1); col0_ = static_cast<std::int64_t>(kcols_ - 1); }
    register_array_input(s7::port_names::in, frame(input_type, rows, cols));
}

double Conv2D::pixel(const std::vector<double>& frame_values, std::int64_t r, std::int64_t c) const
{
    const auto rows = static_cast<std::int64_t>(rows_), cols = static_cast<std::int64_t>(cols_);
    if (r >= 0 && r < rows && c >= 0 && c < cols) return frame_values[static_cast<std::size_t>(r * cols + c)];
    switch (boundary_) {
    case Conv2DBoundary::Fill: return fill_;
    case Conv2DBoundary::Wrap:
        r = ((r % rows) + rows) % rows;
        c = ((c % cols) + cols) % cols;
        break;
    case Conv2DBoundary::Symm: {
        // Mirror with the edge repeated: index -1 -> 0, rows -> rows - 1 (period 2·rows).
        const auto mirror = [](std::int64_t i, std::int64_t n) {
            const auto period = 2 * n;
            i = ((i % period) + period) % period;
            return i < n ? i : period - 1 - i;
        };
        r = mirror(r, rows);
        c = mirror(c, cols);
        break;
    }
    }
    return frame_values[static_cast<std::size_t>(r * cols + c)];
}

void Conv2D::step()
{
    read_frame(array_input(0), input_type_, frame_);
    auto writer = pool_.try_acquire();
    if (!writer) throw std::runtime_error("Conv2D execution pool cannot supply an output.");
    std::vector<double> result(out_rows_ * out_cols_);
    for (std::size_t i = 0; i < out_rows_; ++i) {
        for (std::size_t j = 0; j < out_cols_; ++j) {
            const auto fr = static_cast<std::int64_t>(i) + row0_, fc = static_cast<std::int64_t>(j) + col0_;
            double sum = 0;
            for (std::size_t k = 0; k < krows_; ++k) {
                for (std::size_t l = 0; l < kcols_; ++l) {
                    sum += pixel(frame_, fr - static_cast<std::int64_t>(k), fc - static_cast<std::int64_t>(l)) * kernel_[k * kcols_ + l];
                }
            }
            result[i * out_cols_ + j] = sum;
        }
    }
    if (output_type_ == s7::SignalType::U8) {
        auto out = writer->values<s7::SignalType::U8>();
        for (std::size_t i = 0; i < out.size(); ++i) out[i] = to_u8(result[i]);
        static_cast<void>(output_.exchange({std::move(*writer).seal(), {}, {}, {}, s7::ArrayImage{s7::ImagePixelFormat::Gray8}}));
    } else {
        auto out = writer->values<s7::SignalType::F32>();
        for (std::size_t i = 0; i < out.size(); ++i) out[i] = static_cast<float>(result[i]);
        static_cast<void>(output_.exchange({std::move(*writer).seal()}));
    }
}

FFT2D::FFT2D(std::size_t rows, std::size_t cols, s7::SignalType input_type, FFT2DNorm norm, bool shift, FFT2DOutput output)
    : ArrayElement("FFT2D"), rows_(rows), cols_(cols), input_type_(input_type), norm_(norm), shift_(shift), output_kind_(output),
      descriptor_([&] {
          check_frame(rows, cols, "FFT2D");
          switch (output) {
          case FFT2DOutput::Complex: return frame(s7::SignalType::C32, rows, cols);
          case FFT2DOutput::Magnitude: return frame(s7::SignalType::F32, rows, cols);
          case FFT2DOutput::LogMagnitudeU8: return frame(s7::SignalType::U8, rows, cols);
          }
          throw std::invalid_argument("FFT2D output is not known.");
      }()),
      pool_(descriptor_, 2, 1, budget(descriptor_)), output_(register_array_output(s7::port_names::out, descriptor_))
{
    check_input_type(input_type, "FFT2D");
    register_array_input(s7::port_names::in, frame(input_type, rows, cols));
    auto* in = fftwf_alloc_complex(rows * cols);
    auto* out = fftwf_alloc_complex(rows * cols);
    if (!in || !out) {
        fftwf_free(in);
        fftwf_free(out);
        throw std::bad_alloc();
    }
    fftwf_plan plan;
    {
        std::lock_guard lock(detail::planner_mutex);
        plan = fftwf_plan_dft_2d(static_cast<int>(rows), static_cast<int>(cols), in, out, FFTW_FORWARD, FFTW_ESTIMATE);
    }
    if (!plan) {
        fftwf_free(in);
        fftwf_free(out);
        throw std::runtime_error("FFT2D could not plan the transform.");
    }
    in_ = in;
    out_ = out;
    plan_ = plan;
}

FFT2D::~FFT2D()
{
    std::lock_guard lock(detail::planner_mutex);
    fftwf_destroy_plan(static_cast<fftwf_plan>(plan_));
    fftwf_free(in_);
    fftwf_free(out_);
}

void FFT2D::step()
{
    auto* in = static_cast<fftwf_complex*>(in_);
    auto* out = static_cast<fftwf_complex*>(out_);
    std::vector<double> pixels(rows_ * cols_);
    read_frame(array_input(0), input_type_, pixels);
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        in[i][0] = static_cast<float>(pixels[i]);
        in[i][1] = 0;
    }
    fftwf_execute(static_cast<fftwf_plan>(plan_));
    const double count = static_cast<double>(rows_ * cols_);
    const double scale = norm_ == FFT2DNorm::Backward ? 1.0 : norm_ == FFT2DNorm::Ortho ? 1.0 / std::sqrt(count) : 1.0 / count;
    // Output position of bin (k, l): fftshift moves bin k to (k + rows/2) mod rows.
    const auto place = [&](std::size_t k, std::size_t l) {
        const std::size_t r = shift_ ? (k + rows_ / 2) % rows_ : k;
        const std::size_t c = shift_ ? (l + cols_ / 2) % cols_ : l;
        return r * cols_ + c;
    };
    auto writer = pool_.try_acquire();
    if (!writer) throw std::runtime_error("FFT2D execution pool cannot supply an output.");
    if (output_kind_ == FFT2DOutput::Complex) {
        auto values = writer->values<s7::SignalType::C32>();
        for (std::size_t k = 0; k < rows_; ++k) {
            for (std::size_t l = 0; l < cols_; ++l) {
                const auto& bin = out[k * cols_ + l];
                values[place(k, l)] = std::complex<float>(static_cast<float>(bin[0] * scale), static_cast<float>(bin[1] * scale));
            }
        }
        static_cast<void>(output_.exchange({std::move(*writer).seal()}));
        return;
    }
    std::vector<double> magnitude(rows_ * cols_);
    double largest = 0;
    for (std::size_t k = 0; k < rows_; ++k) {
        for (std::size_t l = 0; l < cols_; ++l) {
            const auto& bin = out[k * cols_ + l];
            const double m = std::hypot(static_cast<double>(bin[0]), static_cast<double>(bin[1])) * scale;
            magnitude[place(k, l)] = m;
            largest = std::max(largest, m);
        }
    }
    if (output_kind_ == FFT2DOutput::Magnitude) {
        auto values = writer->values<s7::SignalType::F32>();
        for (std::size_t i = 0; i < magnitude.size(); ++i) values[i] = static_cast<float>(magnitude[i]);
        static_cast<void>(output_.exchange({std::move(*writer).seal()}));
        return;
    }
    auto values = writer->values<s7::SignalType::U8>();
    const double denominator = std::log1p(largest);
    for (std::size_t i = 0; i < magnitude.size(); ++i) {
        values[i] = denominator > 0 ? to_u8(255.0 * std::log1p(magnitude[i]) / denominator) : 0;
    }
    static_cast<void>(output_.exchange({std::move(*writer).seal(), {}, {}, {}, s7::ArrayImage{s7::ImagePixelFormat::Gray8}}));
}

} // namespace s7spectral
