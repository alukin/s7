// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: MIT-0
#pragma once

// Windowed cross-correlation of two scalar streams and the peak of an array,
// with MATLAB xcorr's lag and scaling conventions
// (https://www.mathworks.com/help/signal/ref/xcorr.html).

#include <s7/array_port.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

namespace s7spectral {

enum class CorrelationScaling { None, Biased, Unbiased, Coeff };

/// Over the latest `window` samples x[0..N-1], y[0..N-1] (oldest first):
///   R(m) = sum_{n=0}^{N-m-1} x[n+m] y[n]   for m >= 0,
///   R(m) = R_yx(-m)                         for m < 0,
/// for lags m = -max_lag..max_lag (output index i is lag i - max_lag), as
/// MATLAB xcorr(x, y, max_lag): a positive lag means x is delayed relative to y.
/// Scaling: none, biased (/N), unbiased (/(N-|m|)), coeff (/sqrt(Rxx(0) Ryy(0))).
/// It computes every `hop` samples once the window is full; the array holds
/// zeros before, and the scalar output `valid` is 1 once it holds a result.
/// window, max_lag and hop are in samples, not seconds: they fix the output
/// array's shape when the element is created (as VectorFFT/VectorPSD take
/// sizes in samples); the run rate converts a lag to time.
class CrossCorrelation final : public s7::ArrayElement {
public:
    CrossCorrelation(std::size_t window, std::size_t max_lag, std::size_t hop, CorrelationScaling scaling)
        : ArrayElement("CrossCorrelation", true), window_(window), max_lag_(max_lag), hop_(hop), scaling_(scaling),
          descriptor_(s7::SignalType::F64, std::array{static_cast<std::int64_t>(2 * max_lag + 1)}),
          pool_(descriptor_, 2, 1, std::make_shared<s7::ArrayMemoryBudget>(3 * descriptor_.byte_size())),
          output_(register_array_output(s7::port_names::out, descriptor_)), x_(window), y_(window), lags_(2 * max_lag + 1)
    {
        if (window < 1 || window > 65536) throw std::invalid_argument("CrossCorrelation window must be 1 to 65536 samples.");
        if (max_lag >= window) throw std::invalid_argument("CrossCorrelation max_lag must be less than window.");
        if (hop < 1) throw std::invalid_argument("CrossCorrelation hop must be at least 1 sample.");
        register_input(0, "x", s7::SignalType::F64, nullptr);
        register_input(1, "y", s7::SignalType::F64, nullptr);
        register_output(1, "valid", s7::SignalType::F64, &valid_);
    }

    // A reader's admission to the output pool (tests and observers).
    [[nodiscard]] s7::ArrayPool::Retention make_retention() { return pool_.make_retention(1, descriptor_.byte_size()); }

    void step() override
    {
        const double x = read_input<double>(0), y = read_input<double>(1);
        if (!std::isfinite(x) || !std::isfinite(y)) throw std::domain_error("CrossCorrelation inputs must be finite.");
        x_[next_] = x;
        y_[next_] = y;
        next_ = (next_ + 1) % window_;
        if (filled_ < window_) ++filled_;
        if (filled_ < window_) {
            if (!published_) publish(); // zeros until the window is full
            return;
        }
        if (since_ % hop_ == 0) compute();
        ++since_;
        publish();
    }

private:
    // Sample n of the window, oldest first.
    [[nodiscard]] double at(const std::vector<double>& ring, std::size_t n) const { return ring[(next_ + n) % window_]; }

    void compute()
    {
        const auto n = static_cast<std::int64_t>(window_);
        const auto lag_sum = [&](const std::vector<double>& a, const std::vector<double>& b, std::int64_t m) {
            double sum = 0; // sum_{k=0}^{N-m-1} a[k+m] b[k], m >= 0
            for (std::int64_t k = 0; k + m < n; ++k) sum += at(a, static_cast<std::size_t>(k + m)) * at(b, static_cast<std::size_t>(k));
            return sum;
        };
        double norm = 1;
        if (scaling_ == CorrelationScaling::Coeff) {
            norm = std::sqrt(lag_sum(x_, x_, 0) * lag_sum(y_, y_, 0));
            if (!(norm > 0)) throw std::domain_error("CrossCorrelation coeff scaling needs nonzero signals in the window.");
        }
        const auto lag = static_cast<std::int64_t>(max_lag_);
        for (std::int64_t m = -lag; m <= lag; ++m) {
            double r = m >= 0 ? lag_sum(x_, y_, m) : lag_sum(y_, x_, -m);
            switch (scaling_) {
            case CorrelationScaling::None: break;
            case CorrelationScaling::Biased: r /= static_cast<double>(n); break;
            case CorrelationScaling::Unbiased: r /= static_cast<double>(n - (m < 0 ? -m : m)); break;
            case CorrelationScaling::Coeff: r /= norm; break;
            }
            lags_[static_cast<std::size_t>(m + lag)] = r;
        }
        valid_ = 1;
    }

    void publish()
    {
        auto writer = pool_.try_acquire();
        if (!writer) throw std::runtime_error("CrossCorrelation execution pool cannot supply an output.");
        auto values = writer->values<s7::SignalType::F64>();
        for (std::size_t i = 0; i < values.size(); ++i) values[i] = lags_[i];
        static_cast<void>(output_.exchange({std::move(*writer).seal()}));
        published_ = true;
    }

    std::size_t window_, max_lag_, hop_;
    CorrelationScaling scaling_;
    s7::ArrayDescriptor descriptor_;
    s7::ArrayPool pool_;
    s7::ArrayOutputSlot& output_;
    std::vector<double> x_, y_, lags_;
    std::size_t next_{}, filled_{}, since_{};
    bool published_{};
    double valid_{};
};

/// The index of an array's largest value (the first one when several are
/// equal, as numpy.argmax) plus `index_offset`, and that value. With the
/// output of CrossCorrelation and index_offset = -max_lag, `index` is the lag.
class ArgMax final : public s7::ArrayElement {
public:
    ArgMax(std::size_t length, s7::SignalType type, double index_offset)
        : ArrayElement("ArgMax"), type_(type), offset_(index_offset)
    {
        if (length < 1) throw std::invalid_argument("ArgMax length must be at least 1.");
        if (type != s7::SignalType::F32 && type != s7::SignalType::F64) throw std::invalid_argument("ArgMax input must be F32 or F64.");
        register_array_input(s7::port_names::in, s7::ArrayDescriptor(type, std::array{static_cast<std::int64_t>(length)}));
        register_output(0, "index", s7::SignalType::F64, &index_);
        register_output(1, "value", s7::SignalType::F64, &value_);
    }

    void step() override
    {
        const auto& input = array_input(0);
        if (type_ == s7::SignalType::F32) find(input.values<s7::SignalType::F32>());
        else find(input.values<s7::SignalType::F64>());
    }

private:
    template <typename Span> void find(const Span values)
    {
        std::size_t best = 0;
        for (std::size_t i = 0; i < values.size(); ++i) {
            if (!std::isfinite(static_cast<double>(values[i]))) throw std::domain_error("ArgMax input must be finite.");
            if (values[i] > values[best]) best = i;
        }
        index_ = static_cast<double>(best) + offset_;
        value_ = static_cast<double>(values[best]);
    }

    s7::SignalType type_;
    double offset_;
    double index_{}, value_{};
};

} // namespace s7spectral
