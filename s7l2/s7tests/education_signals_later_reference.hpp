// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Independent references for SP02, SP04, SP12 and SP13, never S7 element
// calls: closed-form sinusoids and discrete chirps, the documented pulse
// clock, sample-and-hold and mid-rise quantizer, RBJ cookbook coefficients
// with a direct-form-I recurrence, and Morlet taps and windowed sums built
// from their published formulas. Everything is long double.
#include <algorithm>
#include <cmath>
#include <complex>
#include <map>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace s7tests::education {
using LongTrace = std::vector<long double>;
// Observed channel key: "element:port".
using LaterTraces = std::map<std::string, std::vector<double>>;
inline std::string later_key(const std::string& element, std::size_t port) { return element + ":" + std::to_string(port); }

struct LaterEdit {
    std::string element, parameter;
    double value;
};
struct LaterLab {
    std::string id, file, slug;
    double rate, seconds;
    std::vector<std::string> scopes;
    std::vector<LaterEdit> edits; // the Studio test's F4 edits (one lesson change)
    bool plugins;                 // needs s7spectral and s7wavelet
};
inline const std::vector<LaterLab> signals_later_labs{
    {"SP02", "sp02_beats_phase", "SP02-beats-phase", 128, 2, {"tones_scope", "beat_scope"},
     {{"tone_high", "phase", std::numbers::pi / 2}}, false},
    {"SP04", "sp04_quantization_hold", "SP04-quantization-hold", 4096, 1, {"staircase_scope", "error_scope", "energy_scope"},
     {{"source", "amplitude", 1.2}}, false},
    {"SP13", "sp13_chirp_resonance", "SP13-chirp-resonance", 256, 12, {"response_scope", "envelope_scope"},
     {{"chirp_cos", "sweep_time", .75}, {"chirp_sin", "sweep_time", .75}}, false},
    {"SP12", "sp12_wavelet_stft", "SP12-wavelet-stft", 256, 4, {"input_scope", "wavelet_scope", "fourier_scope", "support_scope"},
     {{"wavelet32", "cycles", 12}}, true},
};
inline const LaterLab& later_lab(const std::string& id)
{
    for (const auto& lab : signals_later_labs) if (lab.id == id) return lab;
    throw std::runtime_error("Unknown lab " + id);
}

constexpr long double later_pi = std::numbers::pi_v<long double>;
inline std::vector<double> to_double(const LongTrace& v) { return {v.begin(), v.end()}; }

// ---- SP02: two tones, their sum and the product form of DLMF 4.21.6.
struct BeatParams {
    long double rate = 128, high_hz = 12, high_phase = 0, carrier_phase = 0, envelope_phase = later_pi / 2;
};
inline LaterTraces beat_traces(const BeatParams& p, std::size_t count)
{
    LongTrace low(count), high(count), sum(count), carrier(count), envelope(count), product(count), residual(count);
    for (std::size_t n = 0; n < count; ++n) {
        const long double t = static_cast<long double>(n) / p.rate;
        low[n] = std::sin(2 * later_pi * 10 * t);
        high[n] = std::sin(2 * later_pi * p.high_hz * t + p.high_phase);
        sum[n] = low[n] + high[n];
        carrier[n] = std::sin(2 * later_pi * 11 * t + p.carrier_phase);
        envelope[n] = 2 * std::sin(2 * later_pi * 1 * t + p.envelope_phase);
        product[n] = carrier[n] * envelope[n];
        residual[n] = sum[n] - product[n];
    }
    return {{later_key("tone_low", 0), to_double(low)}, {later_key("tone_high", 0), to_double(high)}, {later_key("sum", 0), to_double(sum)},
            {later_key("carrier", 0), to_double(carrier)}, {later_key("envelope", 0), to_double(envelope)},
            {later_key("product", 0), to_double(product)}, {later_key("residual", 0), to_double(residual)}};
}

// ---- SP04: pulse clock (high while the phase n·f/F_s mod 1 is below the
// duty), rising-edge sample-and-hold, mid-rise uniform quantizer clamped
// like uencode(x, bits, full_scale, 'signed'), running energies.
struct AdcParams {
    long double rate = 4096, amplitude = .99L, hz = 31, phase = .25L, clock_hz = 512, full_scale = 1;
    int bits_a = 4, bits_b = 8;
};
inline long double quantize_mid_rise(long double x, int bits, long double full_scale)
{
    const long double step = 2 * full_scale / std::ldexp(1.0L, bits);
    const long double highest = std::ldexp(1.0L, bits - 1) - 1;
    const long double k = std::clamp(std::floor(x / step), -highest - 1, highest);
    return (k + .5L) * step;
}
inline long double quantizer_step(int bits, long double full_scale) { return 2 * full_scale / std::ldexp(1.0L, bits); }
// Distance of x from the nearest mid-rise decision threshold (multiples of the step).
inline long double threshold_distance(long double x, int bits, long double full_scale)
{
    const long double step = quantizer_step(bits, full_scale), s = x / step;
    return std::abs(s - std::round(s)) * step;
}
inline LaterTraces adc_traces(const AdcParams& p, std::size_t count)
{
    LongTrace source(count), hold(count), qa(count), qb(count), ea(count), eb(count), he(count), es(count), eea(count), eeb(count);
    long double held = 0, energy = 0, energy_a = 0, energy_b = 0;
    bool was_high = false;
    for (std::size_t n = 0; n < count; ++n) {
        source[n] = p.amplitude * std::sin(2 * later_pi * p.hz * n / p.rate + p.phase);
        const long double cycles = static_cast<long double>(n) * p.clock_hz / p.rate;
        const bool high = cycles - std::floor(cycles) < .5L;
        if (high && !was_high) held = source[n];
        was_high = high;
        hold[n] = held;
        qa[n] = quantize_mid_rise(held, p.bits_a, p.full_scale);
        qb[n] = quantize_mid_rise(held, p.bits_b, p.full_scale);
        ea[n] = qa[n] - held;
        eb[n] = qb[n] - held;
        he[n] = held - source[n];
        energy += held * held;
        energy_a += ea[n] * ea[n];
        energy_b += eb[n] * eb[n];
        es[n] = energy;
        eea[n] = energy_a;
        eeb[n] = energy_b;
    }
    return {{later_key("source", 0), to_double(source)}, {later_key("hold", 0), to_double(hold)},
            {later_key("adc4", 0), to_double(qa)},       {later_key("adc8", 0), to_double(qb)},
            {later_key("error4", 0), to_double(ea)},     {later_key("error8", 0), to_double(eb)},
            {later_key("hold_error", 0), to_double(he)}, {later_key("signal_energy", 0), to_double(es)},
            {later_key("error4_energy", 0), to_double(eea)}, {later_key("error8_energy", 0), to_double(eeb)}};
}
// The textbook ideal-converter SNR for a sine of the given fraction of full scale.
inline double textbook_sqnr_db(int bits, double amplitude_fraction)
{
    return 6.02 * bits + 1.76 + 20 * std::log10(amplitude_fraction);
}

// ---- SP13: discrete linear chirp (frequency f[n] used to advance the phase
// after sample n, held at end_hz from n = N), RBJ band-pass (0 dB peak),
// direct form I from zero state, quadrature envelope.
struct ChirpParams {
    long double rate = 256, start_hz = 8, end_hz = 56, sweep_time = 12, centre_hz = 32, q = 8;
};
inline long double chirp_frequency(const ChirpParams& p, std::size_t n)
{
    const auto samples = static_cast<std::size_t>(std::llround(p.sweep_time * p.rate));
    if (n >= samples) return p.end_hz;
    const long double fraction = static_cast<long double>(n) / samples;
    return (1 - fraction) * p.start_hz + fraction * p.end_hz;
}
struct Biquad {
    long double b0, b1, b2, a1, a2;
};
// Audio EQ Cookbook (W3C Note 2021): BPF, constant 0 dB peak gain, normalized by a0.
inline Biquad cookbook_bandpass(long double rate, long double hz, long double q)
{
    const long double w0 = 2 * later_pi * hz / rate, alpha = std::sin(w0) / (2 * q), a0 = 1 + alpha;
    return {alpha / a0, 0, -alpha / a0, -2 * std::cos(w0) / a0, (1 - alpha) / a0};
}
inline long double biquad_magnitude(const Biquad& c, long double rate, long double hz)
{
    const std::complex<long double> z1 = std::polar(1.0L, -2 * later_pi * hz / rate), z2 = z1 * z1;
    return std::abs((c.b0 + c.b1 * z1 + c.b2 * z2) / (1.0L + c.a1 * z1 + c.a2 * z2));
}
inline LongTrace filter(const Biquad& c, const LongTrace& x)
{
    LongTrace y(x.size());
    long double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    for (std::size_t n = 0; n < x.size(); ++n) {
        y[n] = c.b0 * x[n] + c.b1 * x1 + c.b2 * x2 - c.a1 * y1 - c.a2 * y2;
        x2 = x1; x1 = x[n]; y2 = y1; y1 = y[n];
    }
    return y;
}
inline LaterTraces chirp_traces(const ChirpParams& p, std::size_t count)
{
    LongTrace cosine(count), sine(count), envelope(count);
    const auto samples = static_cast<long double>(std::llround(p.sweep_time * p.rate));
    // Phase in cycles before sample n: Σ_{k<n} f[k]/F_s in closed form (arithmetic series).
    const auto cycles_before = [&](long double n) {
        if (n <= samples) return (p.start_hz * n + (p.end_hz - p.start_hz) * n * (n - 1) / (2 * samples)) / p.rate;
        return (p.start_hz * samples + (p.end_hz - p.start_hz) * samples * (samples - 1) / (2 * samples) + (n - samples) * p.end_hz) / p.rate;
    };
    for (std::size_t n = 0; n < count; ++n) {
        const long double cycles = cycles_before(static_cast<long double>(n));
        const long double theta = 2 * later_pi * (cycles - std::floor(cycles));
        cosine[n] = std::cos(theta);
        sine[n] = std::sin(theta);
    }
    const auto c = cookbook_bandpass(p.rate, p.centre_hz, p.q);
    const auto yc = filter(c, cosine), ys = filter(c, sine);
    LongTrace square_c(count), square_s(count), power(count);
    for (std::size_t n = 0; n < count; ++n) {
        square_c[n] = yc[n] * yc[n];
        square_s[n] = ys[n] * ys[n];
        power[n] = square_c[n] + square_s[n];
        envelope[n] = std::sqrt(power[n]);
    }
    return {{later_key("chirp_cos", 0), to_double(cosine)}, {later_key("chirp_sin", 0), to_double(sine)},
            {later_key("resonator_cos", 0), to_double(yc)}, {later_key("resonator_sin", 0), to_double(ys)},
            {later_key("square_cos", 0), to_double(square_c)}, {later_key("square_sin", 0), to_double(square_s)},
            {later_key("power", 0), to_double(power)}, {later_key("envelope", 0), to_double(envelope)}};
}

// ---- SP12: gated tone plus a one-sample click; Morlet coefficients and
// rectangular-window Fourier coefficients at one frequency each.
struct WaveletParams {
    long double rate = 256, tone_amplitude = .1L, tone_hz = 8, gate_end = 1.5L, click_area = 1.0L / 64, click_time = 2.5L;
    long double low_hz = 8, high_hz = 32, low_cycles = 6, high_cycles = 6, window = .5L;
    // The Fourier elements are separate; a wavelet edit leaves them at 8 and 32 Hz.
    long double fourier_low_hz = 8, fourier_high_hz = 32;
};
// DC-corrected Morlet (Wikipedia "Morlet wavelet": e^{-u²/2}(e^{iσu} − e^{−σ²/2})),
// σ = cycles, conjugated for correlation, truncated at ±4 standard deviations
// (h = ⌈4·cycles/(2πf)·F_s⌉), normalized to Σ|w|² = 1; tap j weights x[n−j],
// which lies (h − j)/F_s after the centre n − h.
struct Morlet {
    std::vector<std::complex<long double>> taps;
    std::size_t half;
};
inline Morlet morlet_taps(long double rate, long double hz, long double cycles)
{
    if (!(hz > 0 && hz < rate / 2 && cycles >= 5 && cycles <= 16)) throw std::invalid_argument("Morlet outside its contract");
    const long double sigma = cycles / (2 * later_pi * hz);
    Morlet m{{}, static_cast<std::size_t>(std::ceil(4 * sigma * rate))};
    long double energy = 0;
    for (std::size_t j = 0; j <= 2 * m.half; ++j) {
        const long double t = (static_cast<long double>(m.half) - static_cast<long double>(j)) / rate, u = t / sigma;
        const auto value = std::exp(-u * u / 2) * (std::polar(1.0L, -2 * later_pi * hz * t) - std::exp(-cycles * cycles / 2));
        m.taps.push_back(value);
        energy += std::norm(value);
    }
    for (auto& tap : m.taps) tap /= std::sqrt(energy);
    return m;
}
inline LongTrace wavelet_input(const WaveletParams& p, std::size_t count)
{
    LongTrace x(count);
    const auto gate = static_cast<std::size_t>(std::llround(p.gate_end * p.rate)), click = static_cast<std::size_t>(std::llround(p.click_time * p.rate));
    for (std::size_t n = 0; n < count; ++n) {
        x[n] = (n < gate ? p.tone_amplitude * std::sin(2 * later_pi * p.tone_hz * n / p.rate) : 0) + (n == click ? p.click_area * p.rate : 0);
    }
    return x;
}
struct Coefficients {
    std::vector<std::complex<long double>> value;
    LongTrace valid;
    std::size_t half = 0;
};
inline Coefficients wavelet_coefficients(const LongTrace& x, long double rate, long double hz, long double cycles)
{
    const auto m = morlet_taps(rate, hz, cycles);
    Coefficients c{{}, {}, m.half};
    for (std::size_t n = 0; n < x.size(); ++n) {
        std::complex<long double> sum{};
        for (std::size_t j = 0; j < m.taps.size() && j <= n; ++j) sum += m.taps[j] * x[n - j];
        c.value.push_back(sum);
        c.valid.push_back(n + 1 >= m.taps.size() ? 1 : 0);
    }
    return c;
}
// Peak-amplitude DFT bin (2/N, rectangular window) of the window ending at n,
// hop one sample; zero before the first full window.
inline Coefficients fourier_coefficients(const LongTrace& x, long double rate, long double hz, std::size_t size)
{
    Coefficients c;
    for (std::size_t n = 0; n < x.size(); ++n) {
        std::complex<long double> sum{};
        if (n + 1 >= size) {
            for (std::size_t i = 0; i < size; ++i) sum += x[n + 1 - size + i] * std::polar(1.0L, -2 * later_pi * hz * i / rate);
            sum *= 2.0L / size;
        }
        c.value.push_back(sum);
        c.valid.push_back(n + 1 >= size ? 1 : 0);
    }
    return c;
}
inline LaterTraces wavelet_traces(const WaveletParams& p, std::size_t count)
{
    const auto x = wavelet_input(p, count);
    const auto size = static_cast<std::size_t>(std::llround(p.window * p.rate));
    const auto magnitude = [](const Coefficients& c) {
        std::vector<double> m;
        for (const auto& v : c.value) m.push_back(static_cast<double>(std::abs(v)));
        return m;
    };
    const auto w8 = wavelet_coefficients(x, p.rate, p.low_hz, p.low_cycles), w32 = wavelet_coefficients(x, p.rate, p.high_hz, p.high_cycles);
    return {{later_key("input", 0), to_double(x)},
            {later_key("wavelet8_magnitude", 0), magnitude(w8)},
            {later_key("wavelet32_magnitude", 0), magnitude(w32)},
            {later_key("fourier8_magnitude", 0), magnitude(fourier_coefficients(x, p.rate, p.fourier_low_hz, size))},
            {later_key("fourier32_magnitude", 0), magnitude(fourier_coefficients(x, p.rate, p.fourier_high_hz, size))},
            {later_key("wavelet8", 1), to_double(w8.valid)},
            {later_key("wavelet32", 1), to_double(w32.valid)},
            {later_key("wavelet8", 2), std::vector<double>(count, double(w8.half))},
            {later_key("wavelet32", 2), std::vector<double>(count, double(w32.half))}};
}

// The saved lesson (edited = false) or the Studio test's edit (edited = true).
inline LaterTraces later_traces(const std::string& lab, std::size_t count, bool edited)
{
    if (lab == "SP02") {
        BeatParams p;
        if (edited) p.high_phase = later_pi / 2;
        return beat_traces(p, count);
    }
    if (lab == "SP04") {
        AdcParams p;
        if (edited) p.amplitude = 1.2L;
        return adc_traces(p, count);
    }
    if (lab == "SP13") {
        ChirpParams p;
        if (edited) p.sweep_time = .75L;
        return chirp_traces(p, count);
    }
    if (lab == "SP12") {
        WaveletParams p;
        if (edited) p.high_cycles = 12;
        return wavelet_traces(p, count);
    }
    throw std::runtime_error("Unknown lab " + lab);
}
// Absolute tolerance of an observed channel, scaled by max(1, |reference|).
inline double later_tolerance(const std::string& lab) { return lab == "SP13" ? 1e-9 : 1e-10; }
} // namespace s7tests::education
