// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Independent references for SP15 and IN01–IN05, never S7 element calls:
//  * the PRBS7 sequence from its recurrence a[n] = a[n−7] XOR a[n−6]
//    (x⁷ + x⁶ + 1, ITU-T O.150), not from a shift register;
//  * exact relations between recorded channels (the graph's recurrences,
//    evaluated from the recorded noise, because std::normal_distribution
//    values are not portable across standard libraries);
//  * exact first and second moments of Gaussian linear models, the normal
//    tail Q(x) = erfc(x/√2)/2, the Poisson form of the Erlang tail, Wilson
//    intervals and chi-square bounds for the multi-seed checks.
// Conventions: n = 0 is the first sample (Scope time h); correlation lags as
// MATLAB xcorr: R_xy(m) = Σ x[n+m] y[n], positive m = x later than y.
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <map>
#include <numbers>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// A nested namespace: other education references in the same Studio test TU
// may define their own DFT, Wilson or Q helpers.
namespace s7tests::education::stochastic {
struct StochasticProbe {
    std::string element;
    std::size_t port;
};
struct StochasticLab {
    std::string id, file, slug;
    double h, seconds;
    std::vector<StochasticProbe> probes; // the Scope channels, in order
    bool spectral;                       // needs the s7spectral plugin
};
inline constexpr double stochastic_rate = 64;
inline const std::vector<StochasticLab> stochastic_labs{
    {"SP15", "sp15_noise_correlation", "SP15-noise-correlation", 1 / stochastic_rate, 8,
     {{"prbs", 0}, {"noise", 0}, {"prbs_mean", 0}, {"noise_mean", 0}, {"prbs_lag1", 0}, {"noise_lag1", 0}}, false},
    {"IN01", "in01_ensemble_statistics", "IN01-ensemble-statistics", 1 / stochastic_rate, 4,
     {{"noise", 0}, {"walk", 0}, {"time_average", 0}, {"normalized", 0}}, false},
    {"IN02", "in02_correlation_delay", "IN02-correlation-delay", 1 / stochastic_rate, 8,
     {{"source", 0}, {"interference", 0}, {"received", 0}, {"echo", 0}, {"peak", 0}, {"peak", 1}, {"xcorr", 1}}, true},
    {"IN03", "in03_power_spectral_density", "IN03-power-spectral-density", 1 / stochastic_rate, 16,
     {{"tone", 0}, {"noise", 0}, {"signal", 0}, {"mean_square", 0}}, false},
    {"IN04", "in04_random_lti", "IN04-random-lti", 1 / stochastic_rate, 16,
     {{"noise", 0}, {"system", 0}, {"output_power", 0}, {"h0", 0}, {"h1", 0}, {"h2", 0}}, false},
    {"IN05", "in05_matched_filter", "IN05-matched-filter", 1 / stochastic_rate, 32,
     {{"noise", 0}, {"pulse", 0}, {"received", 0}, {"matched", 0}, {"decision", 0}, {"mismatched", 0}, {"mismatched_decision", 0}},
     false},
};
inline const StochasticLab& stochastic_lab(const std::string& id)
{
    for (const auto& lab : stochastic_labs) if (lab.id == id) return lab;
    throw std::runtime_error("Unknown lab " + id);
}
inline std::string probe_key(const std::string& element, std::size_t port) { return element + ":" + std::to_string(port); }

// The saved parameters each relation depends on.
inline constexpr int in02_delay = 7, in02_window = 256, in02_max_lag = 16;
inline constexpr double in03_tone_hz = 8;
inline const std::vector<double> in04_taps{1, .5, -.25};
inline const std::vector<double> barker5{1, 1, 1, -1, 1};
inline constexpr int in05_period = 32; // samples between pulses (2 Hz at 64 Hz)

// The Studio test's one edit per lab (F4 on one scalar parameter).
struct StochasticEdit {
    std::string element, parameter;
    double value;
};
inline StochasticEdit stochastic_edit(const std::string& lab)
{
    if (lab == "SP15") return {"noise", "seed", 16};          // another realization; the PRBS is unchanged
    if (lab == "IN01") return {"noise", "seed", 102};
    if (lab == "IN02") return {"interference", "amplitude", 2}; // σv = 2 V
    if (lab == "IN03") return {"tone", "amplitude", 2};
    if (lab == "IN04") return {"noise", "amplitude", 2};       // σ = 2 V: every estimate ×4
    if (lab == "IN05") return {"threshold", "value", 5.2};     // the ROC point P_FA ≈ 0.01
    throw std::runtime_error("Unknown lab " + lab);
}

// ---- PRBS7 ------------------------------------------------------------------
// Bits a[0..6] are the seed's bits 6..0; then a[n] = a[n−7] XOR a[n−6]. Bit 1 → high.
inline std::vector<double> prbs7(unsigned seed, std::size_t count, double low = -1, double high = 1)
{
    std::vector<int> a;
    for (int i = 0; i < 7; ++i) a.push_back((seed >> (6 - i)) & 1u);
    while (a.size() < count) a.push_back(a[a.size() - 7] ^ a[a.size() - 6]);
    std::vector<double> out;
    for (std::size_t n = 0; n < count; ++n) out.push_back(a[n] ? high : low);
    return out;
}

// ---- Statistics -------------------------------------------------------------
inline double q_function(double x) { return .5 * std::erfc(x / std::numbers::sqrt2); }
// Two-sided 99.99 % normal quantile, scipy.stats.norm.isf(5e-5).
inline constexpr double z_9999 = 3.890591886413094;
// Wilson score interval for k successes in n trials (NIST/SEMATECH e-Handbook 7.2.4.1).
inline std::pair<double, double> wilson(double k, double n, double z = z_9999)
{
    const double p = k / n, d = 1 + z * z / n, c = p + z * z / (2 * n), r = z * std::sqrt(p * (1 - p) / n + z * z / (4 * n * n));
    return {(c - r) / d, (c + r) / d};
}
// 0.005 % and 99.995 % chi-square quantiles: scipy.stats.chi2.ppf(5e-5, k), chi2.ppf(1 − 5e-5, k).
inline std::pair<double, double> chi_square_9999(std::size_t dof)
{
    switch (dof) {
    case 40: return {14.124196266568987, 84.53175892901659};
    case 50: return {20.081043859249665, 98.61364512511918};
    case 100: return {54.11290540183, 164.65907024817517};
    case 200: return {131.4164478644724, 287.3940563252283};
    case 400: return {299.24756359733715, 519.5821709351806};
    default: throw std::runtime_error("No chi-square bound for " + std::to_string(dof) + " degrees of freedom");
    }
}
// P(Gamma(k, 1) > x) = e^{−x} Σ_{i<k} x^i / i! (the Erlang tail by its Poisson sum).
inline double erlang_tail(int k, double x)
{
    double term = std::exp(-x), sum = 0;
    for (int i = 0; i < k; ++i) {
        sum += term;
        term *= x / (i + 1);
    }
    return sum;
}

// K standardized values z = (x − mean)/sd from independent seeds: their average
// within z_9999/√K of 0 and Σz² within the chi-square(K) 99.99 % interval.
struct ZCheck {
    bool ok;
    double mean, sum_squares, low, high;
};
inline ZCheck z_check(std::span<const double> z)
{
    double sum = 0, squares = 0;
    for (const double v : z) {
        sum += v;
        squares += v * v;
    }
    const auto [low, high] = chi_square_9999(z.size());
    const double mean = sum / double(z.size());
    return {std::abs(mean) <= z_9999 / std::sqrt(double(z.size())) && squares >= low && squares <= high, mean, squares, low, high};
}

// ---- Spectra ----------------------------------------------------------------
inline std::vector<std::complex<double>> direct_dft(std::span<const double> x, std::span<const double> window = {})
{
    const auto n = x.size();
    std::vector<std::complex<double>> out(n);
    for (std::size_t k = 0; k < n; ++k) {
        std::complex<double> sum = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const double w = window.empty() ? 1. : window[i];
            sum += w * x[i] * std::polar(1.0, -2 * std::numbers::pi * double((k * i) % n) / double(n));
        }
        out[k] = sum;
    }
    return out;
}
// Periodic Hann, w[n] = sin²(πn/N) (= .5 − .5 cos 2πn/N), as Studio and scipy.signal.get_window('hann').
inline std::vector<double> periodic_hann(std::size_t n)
{
    std::vector<double> w(n);
    for (std::size_t i = 0; i < n; ++i) w[i] = std::pow(std::sin(std::numbers::pi * double(i) / double(n)), 2);
    return w;
}
// One-sided PSD bins k = 0..N/2 (N even): a|X|²/(Fs S2), a = 2 except DC and Nyquist,
// as scipy.signal.periodogram(scaling='density', detrend=False) and Studio Spectrum → PSD.
inline std::vector<double> one_sided_psd(std::span<const double> x, std::span<const double> window, double fs)
{
    const auto spectrum = direct_dft(x, window);
    double s2 = 0;
    for (std::size_t i = 0; i < x.size(); ++i) s2 += window.empty() ? 1. : window[i] * window[i];
    std::vector<double> psd;
    for (std::size_t k = 0; k <= x.size() / 2; ++k)
        psd.push_back((k == 0 || 2 * k == x.size() ? 1. : 2.) * std::norm(spectrum[k]) / (fs * s2));
    return psd;
}

// ---- Correlation --------------------------------------------------------------
// Biased R_xy(m) = (1/N) Σ_n x[n+m] y[n] over x, y of length N (MATLAB xcorr 'biased').
inline double biased_correlation(std::span<const double> x, std::span<const double> y, int m)
{
    const auto n = static_cast<int>(x.size());
    double sum = 0;
    if (m >= 0) for (int k = 0; k + m < n; ++k) sum += x[std::size_t(k + m)] * y[std::size_t(k)];
    else for (int k = 0; k - m < n; ++k) sum += y[std::size_t(k - m)] * x[std::size_t(k)];
    return sum / n;
}
// Exact variance of the biased lag-m estimate over N samples of a stationary
// zero-mean Gaussian process with autocovariance r(d) (r(d) = 0 for |d| > r.size() − 1):
// Var = N⁻² Σ_{n,n'=m}^{N−1} [r(n−n')² + r(n−n'+m) r(n−n'−m)] (Isserlis' theorem).
inline double biased_lag_variance(const std::vector<double>& r, int n, int m)
{
    const auto at = [&](int d) { d = std::abs(d); return d < int(r.size()) ? r[std::size_t(d)] : 0.; };
    double sum = 0;
    for (int i = m; i < n; ++i) for (int j = m; j < n; ++j) sum += at(i - j) * at(i - j) + at(i - j + m) * at(i - j - m);
    return sum / (double(n) * n);
}

// ---- IN04: Gaussian moments of a white input through an FIR, history zero ------
// y[n] = Σ h[i] w[n−i], w iid N(0, σ²) for n ≥ 0 and 0 before.
struct FirMoments {
    std::vector<double> h;
    double variance;
    [[nodiscard]] double tap(int i) const { return i >= 0 && i < int(h.size()) ? h[std::size_t(i)] : 0.; }
    [[nodiscard]] double yy(int n, int m) const // E[y_n y_m]
    {
        double sum = 0;
        for (int i = 0; i < int(h.size()); ++i) {
            const int source = n - i; // the w index, shared with y_m through tap m − source
            if (source >= 0) sum += h[std::size_t(i)] * tap(m - source);
        }
        return variance * sum;
    }
    [[nodiscard]] double yw(int n, int c) const { return c >= 0 ? variance * tap(n - c) : 0.; } // E[y_n w_c]
    [[nodiscard]] double ww(int a, int b) const { return a >= 0 && a == b ? variance : 0.; }
    // ĥ_k = (1/N) Σ_{n<N} y_n w_{n−k} (the graph divides by the count N): mean and variance.
    [[nodiscard]] std::pair<double, double> cross(int k, int count) const
    {
        double mean = 0, var = 0;
        const int reach = 2 * int(h.size()) + k;
        for (int n = 0; n < count; ++n) {
            mean += yw(n, n - k);
            for (int m = std::max(0, n - reach); m < std::min(count, n + reach + 1); ++m)
                var += yy(n, m) * ww(n - k, m - k) + yw(n, m - k) * yw(m, n - k);
        }
        return {mean / count, var / (double(count) * count)};
    }
    // Output mean square (1/N) Σ y_n²: mean and variance (2 Σ E[y_n y_m]²).
    [[nodiscard]] std::pair<double, double> power(int count) const
    {
        double mean = 0, var = 0;
        const int reach = int(h.size());
        for (int n = 0; n < count; ++n) {
            mean += yy(n, n);
            for (int m = std::max(0, n - reach); m < std::min(count, n + reach + 1); ++m) var += 2 * std::pow(yy(n, m), 2);
        }
        return {mean / count, var / (double(count) * count)};
    }
    // A rectangular N-sample segment far from the start: E|X_k|² and |E X_k²|
    // (Var |X_k|² = (E|X_k|²)² + |E X_k²|² for a Gaussian segment).
    [[nodiscard]] std::pair<double, double> segment_bin(int k, int n) const
    {
        std::complex<double> power = 0, square = 0;
        const int origin = 1000; // a stationary segment: all of its samples have full filter history
        for (int a = 0; a < n; ++a) for (int b = 0; b < n; ++b) {
            const double r = yy(origin + a, origin + b);
            power += r * std::polar(1.0, -2 * std::numbers::pi * k * (a - b) / n);
            square += r * std::polar(1.0, -2 * std::numbers::pi * k * (a + b) / n);
        }
        return {power.real(), std::abs(square)};
    }
};
// |H(e^{jω})|² for the FIR taps.
inline double fir_power_gain(const std::vector<double>& h, double omega)
{
    std::complex<double> sum = 0;
    for (std::size_t i = 0; i < h.size(); ++i) sum += h[i] * std::polar(1.0, -omega * double(i));
    return std::norm(sum);
}

// ---- Exact relations between recorded channels ----------------------------------
// series: probe_key(element, port) → recorded values, n = 0, 1, …
// Returns the largest violation |actual − reference| / max(1, |reference|) and its description.
using Series = std::map<std::string, std::vector<double>>;
struct Violation {
    double worst = 0;
    std::string where;
    void note(double actual, double reference, const std::string& what, std::size_t n)
    {
        const double e = std::abs(actual - reference) / std::max(1.0, std::abs(reference));
        if (!(e <= worst)) { // NaN counts as a violation
            worst = std::isnan(e) ? INFINITY : e;
            where = what + " n=" + std::to_string(n) + ": " + std::to_string(actual) + " vs " + std::to_string(reference);
        }
    }
};
inline const std::vector<double>& series_of(const Series& s, const std::string& element, std::size_t port = 0)
{
    const auto it = s.find(probe_key(element, port));
    if (it == s.end()) throw std::runtime_error("Missing recorded channel " + probe_key(element, port));
    return it->second;
}
// Running mean of a[n]·b[n] (b = nullptr: of a[n]); `lag` delays b with a zero history.
inline std::vector<double> running_product_mean(const std::vector<double>& a, const std::vector<double>* b = nullptr, int lag = 0)
{
    std::vector<double> out;
    double sum = 0;
    for (std::size_t n = 0; n < a.size(); ++n) {
        const auto j = int(n) - lag;
        const double other = b ? (j >= 0 ? (*b)[std::size_t(j)] : 0.) : 1.;
        sum += a[n] * other;
        out.push_back(sum / double(n + 1));
    }
    return out;
}
inline std::vector<double> fir(const std::vector<double>& x, const std::vector<double>& taps)
{
    std::vector<double> y(x.size());
    for (std::size_t n = 0; n < x.size(); ++n)
        for (std::size_t i = 0; i < taps.size() && i <= n; ++i) y[n] += taps[i] * x[n - i];
    return y;
}

// lab parameters a relation needs beyond the saved diagram (the headless failure cases)
struct RelationOptions {
    bool edited = false;     // the Studio edit of stochastic_edit()
    int max_lag = in02_max_lag;
    bool swapped = false;    // IN02 with the CrossCorrelation inputs exchanged
    double threshold = 2.5;  // IN05
};
inline Violation stochastic_relations(const std::string& lab, const Series& s, const RelationOptions& o = {})
{
    Violation v;
    if (lab == "SP15") {
        const auto& prbs = series_of(s, "prbs");
        const auto& noise = series_of(s, "noise");
        const auto reference = prbs7(1, prbs.size());
        const auto prbs_mean = running_product_mean(prbs), noise_mean = running_product_mean(noise);
        const auto prbs_lag = running_product_mean(prbs, &prbs, 1), noise_lag = running_product_mean(noise, &noise, 1);
        for (std::size_t n = 0; n < prbs.size(); ++n) {
            v.note(prbs[n], reference[n], "SP15 PRBS7 sequence", n);
            v.note(series_of(s, "prbs_mean")[n], prbs_mean[n], "SP15 PRBS running mean", n);
            v.note(series_of(s, "noise_mean")[n], noise_mean[n], "SP15 noise running mean", n);
            v.note(series_of(s, "prbs_lag1")[n], prbs_lag[n], "SP15 PRBS lag-1 mean", n);
            v.note(series_of(s, "noise_lag1")[n], noise_lag[n], "SP15 noise lag-1 mean", n);
        }
    } else if (lab == "IN01") {
        const auto& w = series_of(s, "noise");
        double walk = 0;
        for (std::size_t n = 0; n < w.size(); ++n) {
            walk += w[n];
            v.note(series_of(s, "walk")[n], walk, "IN01 random walk", n);
            v.note(series_of(s, "time_average")[n], walk / double(n + 1), "IN01 time average", n);
            v.note(series_of(s, "normalized")[n], walk / std::sqrt(double(n + 1)), "IN01 normalized walk", n);
        }
    } else if (lab == "IN02") {
        const auto& source = series_of(s, "source");
        const auto& interference = series_of(s, "interference");
        const auto& received = series_of(s, "received");
        for (std::size_t n = 0; n < source.size(); ++n) {
            const double late = n >= std::size_t(in02_delay) ? source[n - in02_delay] : 0.;
            v.note(received[n], late + interference[n], "IN02 received = s[n−7] + v", n);
            v.note(series_of(s, "echo")[n], source[n] + .5 * late, "IN02 echo = s + 0.5 s[n−7]", n);
            const bool valid = n + 1 >= std::size_t(in02_window);
            v.note(series_of(s, "xcorr", 1)[n], valid ? 1. : 0., "IN02 valid once the window is full", n);
            const double lag = series_of(s, "peak", 0)[n], value = series_of(s, "peak", 1)[n];
            if (!valid) {
                v.note(lag, -o.max_lag, "IN02 lag while filling (first of equal zeros)", n);
                v.note(value, 0, "IN02 peak while filling", n);
                continue;
            }
            const auto x = std::span(o.swapped ? source : received).subspan(n + 1 - in02_window, in02_window);
            const auto y = std::span(o.swapped ? received : source).subspan(n + 1 - in02_window, in02_window);
            double best = -INFINITY;
            for (int m = -o.max_lag; m <= o.max_lag; ++m) best = std::max(best, biased_correlation(x, y, m));
            v.note(value, best, "IN02 peak value = largest direct correlation", n);
            // The reported lag must hold that largest value (robust to rounding ties).
            v.note(biased_correlation(x, y, int(std::lround(lag))), best, "IN02 correlation at the reported lag", n);
            v.note(lag, std::round(lag), "IN02 lag is a whole number of samples", n);
        }
    } else if (lab == "IN03") {
        const auto& tone = series_of(s, "tone");
        const auto& noise = series_of(s, "noise");
        const auto& signal = series_of(s, "signal");
        const double amplitude = o.edited ? 2 : 1;
        const auto mean_square = running_product_mean(signal, &signal);
        for (std::size_t n = 0; n < tone.size(); ++n) {
            v.note(tone[n], amplitude * std::sin(2 * std::numbers::pi * in03_tone_hz * double(n) / stochastic_rate), "IN03 tone", n);
            v.note(signal[n], tone[n] + noise[n], "IN03 signal = tone + noise", n);
            v.note(series_of(s, "mean_square")[n], mean_square[n], "IN03 running mean square", n);
        }
    } else if (lab == "IN04") {
        const auto& w = series_of(s, "noise");
        const auto y = fir(w, in04_taps);
        const auto power = running_product_mean(y, &y);
        std::vector<std::vector<double>> h;
        for (int k = 0; k < 3; ++k) h.push_back(running_product_mean(y, &w, k));
        for (std::size_t n = 0; n < w.size(); ++n) {
            v.note(series_of(s, "system")[n], y[n], "IN04 FIR output", n);
            v.note(series_of(s, "output_power")[n], power[n], "IN04 output mean square", n);
            for (int k = 0; k < 3; ++k) v.note(series_of(s, "h" + std::to_string(k))[n], h[std::size_t(k)][n], "IN04 cross-correlation ĥ" + std::to_string(k), n);
        }
    } else if (lab == "IN05") {
        const auto& noise = series_of(s, "noise");
        const auto& received = series_of(s, "received");
        std::vector<double> reversed(barker5.rbegin(), barker5.rend());
        const auto matched = fir(received, reversed), mismatched = fir(received, barker5);
        const double threshold = o.edited ? 5.2 : o.threshold;
        for (std::size_t n = 0; n < noise.size(); ++n) {
            const auto phase = n % in05_period;
            const double pulse = phase < barker5.size() ? barker5[phase] : 0.;
            v.note(series_of(s, "pulse")[n], pulse, "IN05 Barker-5 pulse every 32 samples", n);
            v.note(received[n], pulse + noise[n], "IN05 received = pulse + noise", n);
            v.note(series_of(s, "matched")[n], matched[n], "IN05 matched filter", n);
            v.note(series_of(s, "mismatched")[n], mismatched[n], "IN05 unreversed filter", n);
            v.note(series_of(s, "decision")[n], series_of(s, "matched")[n] > threshold ? 1. : 0., "IN05 decision", n);
            v.note(series_of(s, "mismatched_decision")[n], series_of(s, "mismatched")[n] > threshold ? 1. : 0., "IN05 unreversed decision", n);
        }
    } else {
        throw std::runtime_error("Unknown lab " + lab);
    }
    return v;
}
} // namespace s7tests::education::stochastic
