// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: MIT-0

#ifndef S7SPECTRAL_INCLUDE_S7SPECTRAL_SPECTRAL_WINDOW_HPP
#define S7SPECTRAL_INCLUDE_S7SPECTRAL_SPECTRAL_WINDOW_HPP

#include <vector>
#include <cstdint>
#include <cmath>

namespace s7spectral {

// Window function types for spectral analysis
enum class WindowType : uint8_t {
    RECTANGULAR,
    HANN,
    HAMMING,
    BLACKMAN,
    BLACKMAN_HARRIS,
    NUTTALL
};

// Windowing for FFT analysis
class SpectralWindow {
public:
    explicit SpectralWindow(size_t size, WindowType type = WindowType::HANN);

    // Apply window to signal (element-wise multiply)
    void apply(float* signal, size_t length) const;

    // Get window coefficients
    [[nodiscard]] const std::vector<float>& coefficients() const { return coefficients_; }

    // Mean coefficient (amplitude normalization for a bin-centred tone)
    [[nodiscard]] float normalization_factor() const { return normalization_; }

    // Half-bin amplitude relative to DC in dB. Undefined for zero-sum windows.
    [[nodiscard]] float scallop_loss_db() const;

    // Get coherent gain (for constant input)
    [[nodiscard]] float coherent_gain() const;

private:
    std::vector<float> coefficients_;
    float normalization_;
};

} // namespace s7spectral

#endif // S7SPECTRAL_INCLUDE_S7SPECTRAL_SPECTRAL_WINDOW_HPP

