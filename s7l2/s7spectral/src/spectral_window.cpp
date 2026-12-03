// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: MIT-0

#include "s7spectral/spectral_window.hpp"
#include <stdexcept>
#include <numbers>
#include <array>
#include <complex>
#include <numeric>

namespace s7spectral {

namespace {
// Symmetric cosine-series windows. Coefficients include the alternating signs.
std::array<double, 4> cosine_series(WindowType type)
{
    switch (type) {
    case WindowType::RECTANGULAR: return {1, 0, 0, 0};
    case WindowType::HANN: return {.5, -.5, 0, 0};
    case WindowType::HAMMING: return {.54, -.46, 0, 0};
    case WindowType::BLACKMAN: return {.42, -.5, .08, 0};
    case WindowType::BLACKMAN_HARRIS: return {.35875, -.48829, .14128, -.01168};
    case WindowType::NUTTALL: return {.355768, -.487396, .144232, -.012604};
    }
    throw std::invalid_argument("Unknown window type");
}
} // namespace

SpectralWindow::SpectralWindow(size_t size, WindowType type)
{
    if (!size) throw std::invalid_argument("A spectral window needs at least one sample.");
    const auto terms = cosine_series(type);
    coefficients_.assign(size, 1.0f);
    if (size > 1 && type != WindowType::RECTANGULAR) {
        for (size_t i = 0; i < size; ++i) {
            const double phase = 2 * std::numbers::pi * i / (size - 1);
            double weight = terms[0];
            for (size_t k = 1; k < terms.size(); ++k)
                weight += terms[k] * std::cos(k * phase);
            coefficients_[i] = static_cast<float>(weight);
        }
        if (type == WindowType::HANN || type == WindowType::BLACKMAN || type == WindowType::NUTTALL)
            coefficients_.front() = coefficients_.back() = 0.0f;
    }
    normalization_ = static_cast<float>(std::accumulate(coefficients_.begin(), coefficients_.end(), 0.0) / size);
}

void SpectralWindow::apply(float* signal, size_t length) const {
    if (length > coefficients_.size()) {
        throw std::invalid_argument("Signal length exceeds window size");
    }

    for (size_t i = 0; i < length; ++i) {
        signal[i] *= coefficients_[i];
    }
}

float SpectralWindow::scallop_loss_db() const {
    // Half-bin response relative to DC, using the actual finite window.
    const double dc = std::accumulate(coefficients_.begin(), coefficients_.end(), 0.0);
    if (dc == 0) throw std::domain_error("Scalloping loss is undefined for a zero-sum window.");
    std::complex<double> response{};
    const double step = std::numbers::pi / coefficients_.size();
    for (size_t i = 0; i < coefficients_.size(); ++i)
        response += static_cast<double>(coefficients_[i]) * std::polar(1.0, step * i);
    return static_cast<float>(20.0 * std::log10(std::abs(response / dc)));
}

float SpectralWindow::coherent_gain() const {
    return normalization_;
}

} // namespace s7spectral

