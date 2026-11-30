// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Independent references for IN06–IN08 and SP16, never S7 element calls:
// the Wiener–Hopf normal equations solved by Cholesky factorisation (the
// generator uses Gaussian elimination, the library fixture Levinson–Durbin),
// the scalar Riccati recurrence and its closed-form limit, a direct
// coefficient-normalised cross-correlation, the TestPatternFrame definition,
// direct 2D convolution and a direct (separable) 2D DFT.
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace s7tests::education {
struct EstimationLab {
    std::string id, file, slug;
    double h, seconds;
    bool spectral; // needs the s7spectral plugin
};
inline const std::vector<EstimationLab> estimation_labs{
    {"IN06", "in06_wiener_filter", "IN06-wiener-filter", .01, 40, false},
    {"IN07", "in07_kalman_filter", "IN07-kalman-filter", .1, 60, false},
    {"IN08", "in08_time_delay", "IN08-time-delay", 1.0 / 8000, .25, true},
    {"SP16", "sp16_image_filtering", "SP16-image-filtering", .25, 8, true},
};

// ---------------------------------------------------------------- statistics
// Two-sided 99.99 % Student-t quantile for 19 degrees of freedom (20 seeds):
// scipy.stats.t.ppf(0.99995, 19).
inline constexpr double t_9999_df19 = 4.897461588862216;
struct Summary {
    double mean{}, sd{};
    std::size_t n{};
};
inline Summary summarize(const std::vector<double>& values)
{
    Summary s{0, 0, values.size()};
    if (values.size() < 2) throw std::runtime_error("a confidence interval needs at least two trials");
    for (const double v : values) s.mean += v;
    s.mean /= double(values.size());
    for (const double v : values) s.sd += (v - s.mean) * (v - s.mean);
    s.sd = std::sqrt(s.sd / double(values.size() - 1));
    return s;
}
// Whether `value` lies in the t interval of the mean (plus `extra`, e.g. the
// uncertainty of a Monte Carlo reference).
inline bool contains(const Summary& s, double value, double extra = 0, double t = t_9999_df19)
{
    return std::abs(s.mean - value) <= t * s.sd / std::sqrt(double(s.n)) + extra;
}

// ---------------------------------------------------------------- IN06
// s[n] = a s[n−1] + w[n], w ~ (0, σw²); x[n] = s[n] + v[n], v ~ (0, σv²).
struct Ar1Model {
    double pole = .8, drive_std = .75, sensor_std = 1;
    [[nodiscard]] double signal_variance() const { return drive_std * drive_std / (1 - pole * pole); }
    [[nodiscard]] double r_s(int k) const { return signal_variance() * std::pow(pole, std::abs(k)); }
};

// Solves the symmetric positive-definite system A x = b by Cholesky, A = L Lᵀ.
inline std::vector<double> cholesky_solve(std::vector<std::vector<double>> a, std::vector<double> b)
{
    const std::size_t n = b.size();
    for (std::size_t j = 0; j < n; ++j) {
        double d = a[j][j];
        for (std::size_t k = 0; k < j; ++k) d -= a[j][k] * a[j][k];
        if (!(d > 0)) throw std::runtime_error("the normal equations are not positive definite");
        a[j][j] = std::sqrt(d);
        for (std::size_t i = j + 1; i < n; ++i) {
            double s = a[i][j];
            for (std::size_t k = 0; k < j; ++k) s -= a[i][k] * a[j][k];
            a[i][j] = s / a[j][j];
        }
    }
    for (std::size_t i = 0; i < n; ++i) { // L y = b
        for (std::size_t k = 0; k < i; ++k) b[i] -= a[i][k] * b[k];
        b[i] /= a[i][i];
    }
    for (std::size_t i = n; i-- > 0;) { // Lᵀ x = y
        for (std::size_t k = i + 1; k < n; ++k) b[i] -= a[k][i] * b[k];
        b[i] /= a[i][i];
    }
    return b;
}

// Causal FIR Wiener filter: Σ_j h[j] R_x(k − j) = R_sx(k), k = 0..M−1, with
// R_x(k) = R_s(k) + σv² δ[k] and R_sx(k) = R_s(k).
inline std::vector<double> wiener_taps(const Ar1Model& m, std::size_t taps)
{
    std::vector<std::vector<double>> r(taps, std::vector<double>(taps));
    std::vector<double> rhs(taps);
    for (std::size_t i = 0; i < taps; ++i) {
        rhs[i] = m.r_s(int(i));
        for (std::size_t j = 0; j < taps; ++j) r[i][j] = m.r_s(int(i) - int(j)) + (i == j ? m.sensor_std * m.sensor_std : 0);
    }
    return cholesky_solve(r, rhs);
}
// Stationary MSE of any FIR estimate ŝ = h ∗ x: σs² − 2 hᵀr + hᵀ R_x h.
inline double fir_mse(const std::vector<double>& h, const Ar1Model& m)
{
    double j = m.signal_variance();
    for (std::size_t i = 0; i < h.size(); ++i) {
        j -= 2 * h[i] * m.r_s(int(i));
        for (std::size_t k = 0; k < h.size(); ++k)
            j += h[i] * h[k] * (m.r_s(int(i) - int(k)) + (i == k ? m.sensor_std * m.sensor_std : 0));
    }
    return j;
}
// ŝ[n] = Σ_k h[k] x[n−k] with zero history.
inline double fir_output(const std::vector<double>& h, const std::vector<double>& x, std::size_t n)
{
    double y = 0;
    for (std::size_t k = 0; k < h.size() && k <= n; ++k) y += h[k] * x[n - k];
    return y;
}

// ---------------------------------------------------------------- IN07
// x[n] = x[n−1] + w[n], w ~ (0, Q); z[n] = x[n] + v[n], v ~ (0, R).
inline double steady_prior(double q, double r) { return (q + std::sqrt(q * q + 4 * q * r)) / 2; }
inline double steady_gain(double q, double r) { const double p = steady_prior(q, r); return p / (p + r); }
inline double steady_variance(double q, double r) { return steady_gain(q, r) * r; }
// Posterior variances P[0..n−1] of the scalar filter with prior P⁻[0] = p0:
// K = P⁻/(P⁻ + R), P = (1 − K)² P⁻ + K² R, P⁻ ← P + Q.
inline std::vector<double> riccati_variances(std::size_t n, double q, double r, double p0)
{
    std::vector<double> out;
    double prior = p0;
    for (std::size_t i = 0; i < n; ++i) {
        const double k = prior / (prior + r), p = (1 - k) * (1 - k) * prior + k * k * r;
        out.push_back(p);
        prior = p + q;
    }
    return out;
}
// The estimates x̂[n] for measurements z, prior x⁻[0] = x0, P⁻[0] = p0.
inline std::vector<double> kalman_estimates(const std::vector<double>& z, double q, double r, double p0, double x0 = 0)
{
    std::vector<double> out;
    double prior = p0, x = x0;
    for (const double zn : z) {
        const double k = prior / (prior + r);
        x += k * (zn - x);
        out.push_back(x);
        prior = (1 - k) * (1 - k) * prior + k * k * r + q;
    }
    return out;
}
// Steady error variance with a fixed gain K when the true sensor variance is
// r_true: e[n] = (1 − K)(e[n−1] + w[n]) − K v[n].
inline double fixed_gain_error_variance(double k, double q, double r_true)
{
    return ((1 - k) * (1 - k) * q + k * k * r_true) / (1 - (1 - k) * (1 - k));
}

// ---------------------------------------------------------------- IN08
// R(m) = Σ x[n+m] y[n] over the window of `window` samples ending at sample
// `end` (0-based), m = −max_lag..max_lag, divided by √(Σx² Σy²) (MATLAB xcorr
// 'coeff'; a positive lag means x is delayed relative to y).
inline std::vector<double> xcorr_coeff(const std::vector<double>& x, const std::vector<double>& y, std::size_t end,
                                       std::size_t window, std::size_t max_lag)
{
    const std::size_t first = end + 1 - window;
    double xx = 0, yy = 0;
    for (std::size_t n = 0; n < window; ++n) xx += x[first + n] * x[first + n], yy += y[first + n] * y[first + n];
    std::vector<double> r;
    const auto lag = static_cast<long>(max_lag);
    for (long m = -lag; m <= lag; ++m) {
        double s = 0;
        for (long n = 0; n < static_cast<long>(window); ++n) {
            const long shifted = n + m;
            if (shifted < 0 || shifted >= static_cast<long>(window)) continue;
            s += x[first + std::size_t(shifted)] * y[first + std::size_t(n)];
        }
        r.push_back(s / std::sqrt(xx * yy));
    }
    return r;
}
// The last update at or before sample n (0-based): the window is full at
// window − 1, then every hop samples. Negative when none yet.
inline long last_update(std::size_t n, std::size_t window, std::size_t hop)
{
    if (n + 1 < window) return -1;
    return static_cast<long>(window - 1 + (n + 1 - window) / hop * hop);
}

// ---------------------------------------------------------------- SP16
using Image = std::vector<std::vector<double>>;
// TestPatternFrame gray8 (its metadata description): 2×2-pixel checkerboard of
// 32 and 208, with column (seq − 1) mod width set to 255.
inline Image test_pattern(std::size_t seq, std::size_t rows, std::size_t cols)
{
    Image f(rows, std::vector<double>(cols));
    for (std::size_t r = 0; r < rows; ++r)
        for (std::size_t c = 0; c < cols; ++c) f[r][c] = c == (seq - 1) % cols ? 255 : ((r / 2 + c / 2) % 2 ? 208 : 32);
    return f;
}
// Round half to even, then saturate to 0..255 (the U8 output rule).
inline double to_u8(double v)
{
    const double lower = std::floor(v), fraction = v - lower;
    double rounded = fraction > .5 ? lower + 1 : fraction < .5 ? lower : (std::fmod(lower, 2.0) == 0 ? lower : lower + 1);
    return std::clamp(rounded, 0.0, 255.0);
}
enum class Border { Fill, Symmetric };
// 'same' 2D convolution, out[i][j] = Σ f[i + c_r − k][j + c_c − l] h[k][l],
// centred as scipy.signal.convolve2d: c = (K − 1)/2 rounded down.
inline Image convolve_same(const Image& f, const Image& h, Border border, double fill = 0)
{
    const long rows = long(f.size()), cols = long(f[0].size()), kr = long(h.size()), kc = long(h[0].size());
    const auto mirror = [](long i, long n) { // edge repeated: −1 → 0, n → n − 1
        while (i < 0 || i >= n) i = i < 0 ? -1 - i : 2 * n - 1 - i;
        return i;
    };
    Image out(f.size(), std::vector<double>(f[0].size()));
    for (long i = 0; i < rows; ++i)
        for (long j = 0; j < cols; ++j) {
            double s = 0;
            for (long k = 0; k < kr; ++k)
                for (long l = 0; l < kc; ++l) {
                    long r = i + (kr - 1) / 2 - k, c = j + (kc - 1) / 2 - l;
                    double v;
                    if (r >= 0 && r < rows && c >= 0 && c < cols) v = f[std::size_t(r)][std::size_t(c)];
                    else if (border == Border::Fill) v = fill;
                    else v = f[std::size_t(mirror(r, rows))][std::size_t(mirror(c, cols))];
                    s += v * h[std::size_t(k)][std::size_t(l)];
                }
            out[std::size_t(i)][std::size_t(j)] = s;
        }
    return out;
}
// |X[k, l]| of the 2D DFT (rows first, then columns; direct sums), with the
// zero frequency moved to (rows/2, cols/2) as numpy.fft.fftshift.
inline Image dft2_magnitude_shifted(const Image& f)
{
    using C = std::complex<double>;
    const std::size_t rows = f.size(), cols = f[0].size();
    const auto twiddle = [](std::size_t product, std::size_t n) {
        return std::polar(1.0, -2 * std::numbers::pi * double(product % n) / double(n));
    };
    std::vector<std::vector<C>> along(rows, std::vector<C>(cols));
    for (std::size_t r = 0; r < rows; ++r)
        for (std::size_t l = 0; l < cols; ++l)
            for (std::size_t c = 0; c < cols; ++c) along[r][l] += f[r][c] * twiddle(l * c, cols);
    Image out(rows, std::vector<double>(cols));
    for (std::size_t k = 0; k < rows; ++k)
        for (std::size_t l = 0; l < cols; ++l) {
            C s = 0;
            for (std::size_t r = 0; r < rows; ++r) s += along[r][l] * twiddle(k * r, rows);
            out[(k + rows / 2) % rows][(l + cols / 2) % cols] = std::abs(s);
        }
    return out;
}
// The Gray8 log display, 255 log(1 + |X|)/log(1 + max|X|), before rounding.
inline double log_display(double magnitude, double largest) { return 255 * std::log1p(magnitude) / std::log1p(largest); }

// ---------------------------------------------------------------- shared
// The Studio test's one F4 edit per lab.
struct EstimationEdit {
    std::string element, parameter;
    double value;
};
inline EstimationEdit estimation_edit(const std::string& lab)
{
    if (lab == "IN06") return {"sensor_noise", "amplitude", 2}; // σv = 2: the saved taps are mismatched
    if (lab == "IN07") return {"sensor_noise", "amplitude", 1}; // R_true = 1, the filter still assumes 0.25
    if (lab == "IN08") return {"noise_b", "amplitude", 8};      // −18 dB at microphone B
    if (lab == "SP16") return {"blur", "fill_value", 120};      // mean-grey padding
    throw std::runtime_error("Unknown lab " + lab);
}
// Exponential meter m[n] = α e[n]² + (1 − α) m[n−1], m[−1] = 0, as IirFilter
// y = b0 x − a1 y[n−1] with b0 = α, a1 = −(1 − α).
inline std::vector<double> squared_meter(const std::vector<double>& e, double alpha)
{
    std::vector<double> out;
    double m = 0;
    for (const double v : e) out.push_back(m = alpha * (v * v) - (-(1 - alpha)) * m);
    return out;
}
} // namespace s7tests::education
