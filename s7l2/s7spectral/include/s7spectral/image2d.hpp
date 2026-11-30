// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: MIT-0
#pragma once

// Whole-frame 2D processing of [rows, cols] arrays: convolution as
// scipy.signal.convolve2d and the 2D DFT as numpy.fft.fft2.

#include <s7/array_port.hpp>

#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <vector>

namespace s7spectral {

enum class Conv2DMode { Full, Same, Valid };
enum class Conv2DBoundary { Fill, Wrap, Symm };

/// 2D linear convolution of a [rows, cols] frame with a kernel, as
/// scipy.signal.convolve2d(frame, kernel, mode, boundary, fillvalue)
/// (https://docs.scipy.org/doc/scipy/reference/generated/scipy.signal.convolve2d.html):
///   out[i, j] = sum_{k, l} frame[i - k, j - l] kernel[k, l]  (the kernel is flipped),
/// full: (R + K - 1) x (C + L - 1); same: R x C, centred on full; valid: (R - K + 1) x (C - L + 1).
/// Outside the frame: fill (fill_value), wrap (circular) or symm (mirrored, edge repeated).
/// Input U8 (a Gray8 frame) or F32; output F32, or U8 rounded half-even and
/// saturated to 0..255 and marked Gray8 so a Video Player can show it.
class Conv2D final : public s7::ArrayElement {
public:
    Conv2D(std::size_t rows, std::size_t cols, std::vector<std::vector<double>> kernel, Conv2DMode mode,
           Conv2DBoundary boundary, double fill_value, s7::SignalType input_type, s7::SignalType output_type);
    void step() override;
    // A reader's admission to the output pool (tests and observers).
    [[nodiscard]] s7::ArrayPool::Retention make_retention() { return pool_.make_retention(1, descriptor_.byte_size()); }

private:
    [[nodiscard]] double pixel(const std::vector<double>& frame, std::int64_t r, std::int64_t c) const;

    std::size_t rows_, cols_, krows_, kcols_;
    std::vector<double> kernel_;
    Conv2DMode mode_;
    Conv2DBoundary boundary_;
    double fill_;
    s7::SignalType input_type_, output_type_;
    std::size_t out_rows_{}, out_cols_{};
    std::int64_t row0_{}, col0_{}; // where the output starts in full-convolution coordinates
    s7::ArrayDescriptor descriptor_;
    s7::ArrayPool pool_;
    s7::ArrayOutputSlot& output_;
    std::vector<double> frame_;
};

enum class FFT2DNorm { Backward, Ortho, Forward };
enum class FFT2DOutput { Complex, Magnitude, LogMagnitudeU8 };

/// The 2D DFT of a [rows, cols] frame, as numpy.fft.fft2
/// (https://numpy.org/doc/stable/reference/routines.fft.html):
///   X[k, l] = s * sum_{m, n} x[m, n] exp(-2πi (m k / rows + n l / cols)),
/// s = 1 (backward), 1/sqrt(rows cols) (ortho) or 1/(rows cols) (forward);
/// with shift, the zero frequency is moved to the centre (numpy.fft.fftshift).
/// Output: complex (C32), magnitude |X| (F32), or for display a Gray8 U8 frame
/// 255 log(1 + |X|) / log(1 + max|X|) (the log transform of Gonzalez & Woods,
/// Digital Image Processing). Computed with FFTW in single precision.
class FFT2D final : public s7::ArrayElement {
public:
    FFT2D(std::size_t rows, std::size_t cols, s7::SignalType input_type, FFT2DNorm norm, bool shift, FFT2DOutput output);
    ~FFT2D() override;
    FFT2D(const FFT2D&) = delete;
    FFT2D& operator=(const FFT2D&) = delete;
    void step() override;
    // A reader's admission to the output pool (tests and observers).
    [[nodiscard]] s7::ArrayPool::Retention make_retention() { return pool_.make_retention(1, descriptor_.byte_size()); }

private:
    std::size_t rows_, cols_;
    s7::SignalType input_type_;
    FFT2DNorm norm_;
    bool shift_;
    FFT2DOutput output_kind_;
    s7::ArrayDescriptor descriptor_;
    s7::ArrayPool pool_;
    s7::ArrayOutputSlot& output_;
    void* in_{};   // fftwf_complex[rows * cols]
    void* out_{};  // fftwf_complex[rows * cols]
    void* plan_{}; // fftwf_plan
};

} // namespace s7spectral
