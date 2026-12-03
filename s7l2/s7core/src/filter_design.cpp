// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/filter_design.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <sstream>

namespace s7::filter_design {
namespace {
using Complex = std::complex<long double>;
constexpr long double kPi = std::numbers::pi_v<long double>;

long double hz(const Rate& rate)
{
    return static_cast<long double>(rate.numerator) / static_cast<long double>(rate.denominator);
}

std::string number(const long double value)
{
    std::ostringstream out;
    out.precision(10);
    out << value;
    return out.str();
}

template <typename Enum, std::size_t N>
Enum parse(const std::string_view name, const std::array<std::pair<std::string_view, Enum>, N>& names, const char* what)
{
    for (const auto& [text, value] : names) {
        if (text == name) return value;
    }
    std::string accepted;
    for (const auto& [text, value] : names) accepted += (accepted.empty() ? "" : ", ") + std::string(text);
    throw std::invalid_argument(std::string("Unknown ") + what + " '" + std::string(name) + "'; use one of: " + accepted + ".");
}

void require_positive(const double value, const char* name)
{
    if (!std::isfinite(value) || value <= 0) {
        throw std::invalid_argument(std::string(name) + " must be a positive finite number.");
    }
}

void require_below_nyquist(const long double frequency, const char* name, const long double rate_hz)
{
    if (!(frequency < rate_hz / 2)) {
        throw std::invalid_argument(std::string(name) + " = " + number(frequency) + " Hz is not below half the rate (" +
                                    number(rate_hz / 2) + " Hz).");
    }
}

// An analog or digital filter as zeros, poles and gain.
struct Zpk {
    std::vector<Complex> z, p;
    long double k{1};
};

Complex product_of_negated(const std::vector<Complex>& roots)
{
    Complex product{1};
    for (const auto& root : roots) product *= -root;
    return product;
}

// ---- normalized analog low-pass prototypes (cutoff 1 rad/s) ----------------

Zpk butterworth(const int n)
{
    Zpk prototype;
    for (int m = -n + 1; m < n; m += 2) prototype.p.push_back(-std::exp(Complex(0, kPi * m / (2.0L * n))));
    return prototype;  // k = 1
}

// Passband ripple between 0 and -ripple dB up to 1 rad/s.
Zpk chebyshev1(const int n, const long double ripple_db)
{
    const long double epsilon = std::sqrt(std::expm1(ripple_db * (std::numbers::ln10_v<long double> / 10)));
    const long double mu = std::asinh(1 / epsilon) / n;
    Zpk prototype;
    for (int m = -n + 1; m < n; m += 2) prototype.p.push_back(-std::sinh(Complex(mu, kPi * m / (2.0L * n))));
    prototype.k = product_of_negated(prototype.p).real();
    if (n % 2 == 0) prototype.k /= std::sqrt(1 + epsilon * epsilon);  // even orders start at the ripple bottom
    return prototype;
}

// Roots of a monic polynomial (coefficients[k] multiplies s^k) by the
// Aberth-Ehrlich iteration, then a few Newton polishing steps.
std::vector<Complex> polynomial_roots(const std::vector<long double>& coefficients)
{
    const auto degree = static_cast<int>(coefficients.size()) - 1;
    const auto evaluate = [&](const Complex s, Complex& derivative) {
        Complex value{coefficients[degree]};
        derivative = 0;
        for (int k = degree - 1; k >= 0; --k) {
            derivative = derivative * s + value;
            value = value * s + coefficients[k];
        }
        return value;
    };
    const long double radius = std::pow(std::abs(coefficients[0]), 1.0L / degree);
    std::vector<Complex> roots(degree);
    for (int k = 0; k < degree; ++k) roots[k] = std::polar(radius, 2 * kPi * k / degree + 0.4L);
    for (int iteration = 0; iteration < 500; ++iteration) {
        long double largest = 0;
        for (int i = 0; i < degree; ++i) {
            Complex derivative;
            const Complex value = evaluate(roots[i], derivative);
            if (value == Complex{}) continue;
            const Complex ratio = value / derivative;
            Complex repulsion{};
            for (int j = 0; j < degree; ++j) {
                if (j != i) repulsion += 1.0L / (roots[i] - roots[j]);
            }
            const Complex step = ratio / (1.0L - ratio * repulsion);
            roots[i] -= step;
            largest = std::max(largest, std::abs(step) / std::max(1.0L, std::abs(roots[i])));
        }
        if (largest < 1e-17L) break;
    }
    for (auto& root : roots) {
        for (int polish = 0; polish < 3; ++polish) {
            Complex derivative;
            const Complex value = evaluate(root, derivative);
            if (derivative != Complex{}) root -= value / derivative;
        }
    }
    return roots;
}

// Bessel-Thomson: maximally flat group delay, normalized so the gain is
// -3.01 dB at 1 rad/s (SciPy's norm='mag').
Zpk bessel(const int n)
{
    // Reverse Bessel polynomial: a_k = (2n - k)! / (2^(n - k) k! (n - k)!).
    const auto factorial = [](const int value) {
        long double result = 1;
        for (int i = 2; i <= value; ++i) result *= i;
        return result;
    };
    std::vector<long double> coefficients(n + 1);
    for (int k = 0; k <= n; ++k) {
        coefficients[k] = factorial(2 * n - k) / (std::pow(2.0L, n - k) * factorial(k) * factorial(n - k));
    }
    Zpk prototype;
    prototype.p = polynomial_roots(coefficients);  // unit group delay at DC
    const auto gain_squared = [&](const long double w) {
        long double numerator = 1, denominator = 1;
        for (const auto& pole : prototype.p) {
            numerator *= std::norm(pole);
            denominator *= std::norm(Complex(0, w) - pole);
        }
        return numerator / denominator;
    };
    long double low = 0, high = 1;
    while (gain_squared(high) > 0.5L) high *= 2;
    for (int i = 0; i < 200; ++i) {
        const long double middle = (low + high) / 2;
        (gain_squared(middle) > 0.5L ? low : high) = middle;
    }
    const long double cutoff = (low + high) / 2;
    for (auto& pole : prototype.p) pole /= cutoff;
    prototype.k = product_of_negated(prototype.p).real();  // unit DC gain
    return prototype;
}

// ---- analog frequency transformations (edges in rad/s, prewarped) ----------

Zpk to_lowpass(Zpk f, const long double w0)
{
    const auto degree = static_cast<int>(f.p.size() - f.z.size());
    for (auto& z : f.z) z *= w0;
    for (auto& p : f.p) p *= w0;
    f.k *= std::pow(w0, degree);
    return f;
}

Zpk to_highpass(Zpk f, const long double w0)
{
    const auto degree = f.p.size() - f.z.size();
    const Complex gain = product_of_negated(f.z) / product_of_negated(f.p);
    for (auto& z : f.z) z = w0 / z;
    for (auto& p : f.p) p = w0 / p;
    f.z.insert(f.z.end(), degree, Complex{});
    f.k *= gain.real();
    return f;
}

std::vector<Complex> split_band(const std::vector<Complex>& roots, const long double w0)
{
    std::vector<Complex> out;
    for (const auto& r : roots) out.push_back(r + std::sqrt(r * r - w0 * w0));
    for (const auto& r : roots) out.push_back(r - std::sqrt(r * r - w0 * w0));
    return out;
}

Zpk to_bandpass(Zpk f, const long double w0, const long double bandwidth)
{
    const auto degree = static_cast<int>(f.p.size() - f.z.size());
    for (auto& z : f.z) z *= bandwidth / 2;
    for (auto& p : f.p) p *= bandwidth / 2;
    Zpk out{split_band(f.z, w0), split_band(f.p, w0), f.k * std::pow(bandwidth, degree)};
    out.z.insert(out.z.end(), degree, Complex{});
    return out;
}

Zpk to_bandstop(Zpk f, const long double w0, const long double bandwidth)
{
    const auto degree = f.p.size() - f.z.size();
    const Complex gain = product_of_negated(f.z) / product_of_negated(f.p);
    for (auto& z : f.z) z = (bandwidth / 2) / z;
    for (auto& p : f.p) p = (bandwidth / 2) / p;
    Zpk out{split_band(f.z, w0), split_band(f.p, w0), f.k * gain.real()};
    out.z.insert(out.z.end(), degree, Complex(0, w0));
    out.z.insert(out.z.end(), degree, Complex(0, -w0));
    return out;
}

// s = 2 fs (z - 1) / (z + 1); zeros at infinity go to z = -1.
Zpk bilinear(const Zpk& analog, const long double fs)
{
    const long double fs2 = 2 * fs;
    Zpk digital;
    Complex numerator{1}, denominator{1};
    for (const auto& z : analog.z) {
        digital.z.push_back((fs2 + z) / (fs2 - z));
        numerator *= fs2 - z;
    }
    for (const auto& p : analog.p) {
        digital.p.push_back((fs2 + p) / (fs2 - p));
        denominator *= fs2 - p;
    }
    digital.z.insert(digital.z.end(), analog.p.size() - analog.z.size(), Complex(-1));
    digital.k = analog.k * (numerator / denominator).real();
    return digital;
}

// ---- second-order sections ---------------------------------------------------

using Group = std::vector<Complex>;  // one real root, two real roots or a conjugate pair

// Real roots and one representative of each conjugate pair. Tiny imaginary
// parts left by the transformations are rounding: such roots are real.
std::pair<std::vector<long double>, std::vector<Complex>> classify(const std::vector<Complex>& roots)
{
    std::vector<long double> real;
    std::vector<Complex> upper;
    std::size_t lower = 0;
    for (const auto& r : roots) {
        if (std::abs(r.imag()) <= 1e-13L * std::max(1.0L, std::abs(r))) {
            real.push_back(r.real());
        } else if (r.imag() > 0) {
            upper.push_back(r);
        } else {
            ++lower;
        }
    }
    if (lower != upper.size()) throw std::logic_error("Filter design produced roots without conjugates.");
    return {real, upper};
}

std::array<long double, 3> polynomial(const Group& roots)
{
    if (roots.size() == 1) return {1, -roots[0].real(), 0};
    return {1, -(roots[0] + roots[1]).real(), (roots[0] * roots[1]).real()};
}

Complex section_response(const Section& s, const Complex z1)
{
    return (s.b0 + s.b1 * z1 + s.b2 * z1 * z1) / (1.0L + s.a1 * z1 + s.a2 * z1 * z1);
}

// Pairs every pole group with the nearest zeros (the single real pole first,
// so a real zero is left for it), orders the sections from the least to the
// most resonant, and gives each the same gain at `reference` (rad/sample) so
// no section amplifies far more than the others.
std::vector<Section> to_sections(const Zpk& digital, const long double reference)
{
    auto [real_poles, pole_pairs] = classify(digital.p);
    auto [real_zeros, zero_pairs] = classify(digital.z);
    std::ranges::sort(real_poles, [](long double a, long double b) { return std::abs(a) > std::abs(b); });
    std::vector<Group> pole_groups;
    if (real_poles.size() % 2 == 1) {
        pole_groups.push_back({Complex(real_poles.back())});
        real_poles.pop_back();
    }
    std::vector<Group> paired;
    for (const auto& p : pole_pairs) paired.push_back({p, std::conj(p)});
    for (std::size_t i = 0; i + 1 < real_poles.size(); i += 2) paired.push_back({Complex(real_poles[i]), Complex(real_poles[i + 1])});
    // Most resonant (closest to the unit circle) chooses its zeros first.
    std::ranges::sort(paired, [](const Group& a, const Group& b) { return std::abs(a[0]) > std::abs(b[0]); });
    pole_groups.insert(pole_groups.end(), paired.begin(), paired.end());

    const auto take_nearest_real = [&](const Complex target) {
        if (real_zeros.empty()) throw std::logic_error("Filter design has no real zero for a real pole.");
        const auto nearest = std::ranges::min_element(real_zeros, {}, [&](long double z) { return std::abs(Complex(z) - target); });
        const Complex zero(*nearest);
        real_zeros.erase(nearest);
        return zero;
    };
    std::vector<std::pair<Group, Group>> sections;  // (zeros, poles)
    for (const auto& poles : pole_groups) {
        Group zeros;
        if (poles.size() == 1) {
            zeros.push_back(take_nearest_real(poles[0]));
        } else {
            const auto pair = std::ranges::min_element(zero_pairs, {}, [&](const Complex& z) { return std::abs(z - poles[0]); });
            const long double pair_distance = pair == zero_pairs.end() ? std::numeric_limits<long double>::infinity()
                                                                       : std::abs(*pair - poles[0]);
            long double real_distance = std::numeric_limits<long double>::infinity();
            if (real_zeros.size() >= 2) {
                std::vector<long double> distances;
                for (const auto z : real_zeros) distances.push_back(std::abs(Complex(z) - poles[0]));
                std::ranges::sort(distances);
                real_distance = distances[1];
            }
            if (pair_distance <= real_distance) {
                if (pair == zero_pairs.end()) throw std::logic_error("Filter design has too few zeros.");
                zeros = {*pair, std::conj(*pair)};
                zero_pairs.erase(pair);
            } else {
                zeros.push_back(take_nearest_real(poles[0]));
                zeros.push_back(take_nearest_real(poles[0]));
            }
        }
        sections.emplace_back(std::move(zeros), poles);
    }
    std::ranges::reverse(sections);  // least resonant first

    std::vector<Section> out;
    const Complex z1 = std::polar(1.0L, -reference);
    long double gain = digital.k;
    for (const auto& [zeros, poles] : sections) {
        const auto b = polynomial(zeros);
        const auto a = polynomial(poles);
        Section section{b[0], b[1], b[2], a[1], a[2]};
        const long double magnitude = std::abs(section_response(section, z1));
        if (magnitude > 1e-30L && std::isfinite(magnitude)) {
            section.b0 /= magnitude;
            section.b1 /= magnitude;
            section.b2 /= magnitude;
            gain *= magnitude;
        }
        out.push_back(section);
    }
    const long double each = std::pow(std::abs(gain), 1.0L / static_cast<long double>(out.size()));
    for (std::size_t i = 0; i < out.size(); ++i) {
        const long double factor = i == 0 && gain < 0 ? -each : each;
        out[i].b0 *= factor;
        out[i].b1 *= factor;
        out[i].b2 *= factor;
    }
    return out;
}
} // namespace

BiquadKind biquad_kind(const std::string_view name)
{
    static constexpr std::array<std::pair<std::string_view, BiquadKind>, 11> names{{
        {"lowpass", BiquadKind::Lowpass}, {"highpass", BiquadKind::Highpass}, {"bandpass", BiquadKind::Bandpass},
        {"notch", BiquadKind::Notch}, {"allpass", BiquadKind::Allpass}, {"peak", BiquadKind::Peak},
        {"lowshelf", BiquadKind::Lowshelf}, {"highshelf", BiquadKind::Highshelf},
        {"lowpass1", BiquadKind::Lowpass1}, {"highpass1", BiquadKind::Highpass1}, {"allpass1", BiquadKind::Allpass1}}};
    return parse(name, names, "Biquad kind");
}

Response response(const std::string_view name)
{
    static constexpr std::array<std::pair<std::string_view, Response>, 3> names{{
        {"butterworth", Response::Butterworth}, {"chebyshev1", Response::Chebyshev1}, {"bessel", Response::Bessel}}};
    return parse(name, names, "filter response");
}

Band band(const std::string_view name)
{
    static constexpr std::array<std::pair<std::string_view, Band>, 4> names{{
        {"lowpass", Band::Lowpass}, {"highpass", Band::Highpass}, {"bandpass", Band::Bandpass}, {"bandstop", Band::Bandstop}}};
    return parse(name, names, "filter band");
}

void validate(const BiquadSpec& spec)
{
    require_positive(spec.frequency_hz, "frequency_hz");
    require_positive(spec.q, "q");
    if (!std::isfinite(spec.gain_db)) throw std::invalid_argument("gain_db must be finite.");
}

void validate(const PrototypeSpec& spec)
{
    if (spec.order < 1 || spec.order > kMaxPrototypeOrder) {
        throw std::invalid_argument("order must be 1 to " + std::to_string(kMaxPrototypeOrder) + "; it is " +
                                    std::to_string(spec.order) + ".");
    }
    if (spec.band == Band::Lowpass || spec.band == Band::Highpass) {
        require_positive(spec.cutoff_hz, "cutoff_hz");
    } else {
        require_positive(spec.low_hz, "low_hz");
        require_positive(spec.high_hz, "high_hz");
        if (!(spec.low_hz < spec.high_hz)) throw std::invalid_argument("low_hz must be below high_hz.");
    }
    if (spec.response == Response::Chebyshev1) require_positive(spec.ripple_db, "ripple_db");
}

std::vector<Section> design(const BiquadSpec& spec, const Rate& rate)
{
    validate(spec);
    const long double fs = hz(rate);
    require_below_nyquist(spec.frequency_hz, "frequency_hz", fs);
    // RBJ audio-EQ cookbook (bilinear transform prewarped at the frequency).
    // First-order sections: 1/(1+s), s/(1+s) and (1-s)/(1+s) with
    // s = (1/t)(1 - z^-1)/(1 + z^-1), t = tan(pi f / fs).
    const long double t = std::tan(kPi * spec.frequency_hz / fs), pole = (t - 1) / (t + 1);
    switch (spec.kind) {
        case BiquadKind::Lowpass1: return {Section{t / (t + 1), t / (t + 1), 0, pole, 0}};
        case BiquadKind::Highpass1: return {Section{1 / (t + 1), -1 / (t + 1), 0, pole, 0}};
        case BiquadKind::Allpass1: return {Section{pole, 1, 0, pole, 0}};
        default: break;
    }
    const long double w0 = 2 * kPi * spec.frequency_hz / fs;
    const long double c = std::cos(w0), alpha = std::sin(w0) / (2.0L * spec.q);
    const long double a = std::pow(10.0L, static_cast<long double>(spec.gain_db) / 40);
    long double b0{}, b1{}, b2{}, a0{}, a1{}, a2{};
    switch (spec.kind) {
        case BiquadKind::Lowpass: b0 = (1 - c) / 2; b1 = 1 - c; b2 = (1 - c) / 2; a0 = 1 + alpha; a1 = -2 * c; a2 = 1 - alpha; break;
        case BiquadKind::Highpass: b0 = (1 + c) / 2; b1 = -(1 + c); b2 = (1 + c) / 2; a0 = 1 + alpha; a1 = -2 * c; a2 = 1 - alpha; break;
        case BiquadKind::Bandpass: b0 = alpha; b1 = 0; b2 = -alpha; a0 = 1 + alpha; a1 = -2 * c; a2 = 1 - alpha; break;
        case BiquadKind::Notch: b0 = 1; b1 = -2 * c; b2 = 1; a0 = 1 + alpha; a1 = -2 * c; a2 = 1 - alpha; break;
        case BiquadKind::Allpass: b0 = 1 - alpha; b1 = -2 * c; b2 = 1 + alpha; a0 = 1 + alpha; a1 = -2 * c; a2 = 1 - alpha; break;
        case BiquadKind::Peak:
            b0 = 1 + alpha * a; b1 = -2 * c; b2 = 1 - alpha * a; a0 = 1 + alpha / a; a1 = -2 * c; a2 = 1 - alpha / a;
            break;
        case BiquadKind::Lowshelf: {
            const long double s = 2 * std::sqrt(a) * alpha;
            b0 = a * ((a + 1) - (a - 1) * c + s); b1 = 2 * a * ((a - 1) - (a + 1) * c); b2 = a * ((a + 1) - (a - 1) * c - s);
            a0 = (a + 1) + (a - 1) * c + s; a1 = -2 * ((a - 1) + (a + 1) * c); a2 = (a + 1) + (a - 1) * c - s;
            break;
        }
        case BiquadKind::Highshelf: {
            const long double s = 2 * std::sqrt(a) * alpha;
            b0 = a * ((a + 1) + (a - 1) * c + s); b1 = -2 * a * ((a - 1) + (a + 1) * c); b2 = a * ((a + 1) + (a - 1) * c - s);
            a0 = (a + 1) - (a - 1) * c + s; a1 = 2 * ((a - 1) - (a + 1) * c); a2 = (a + 1) - (a - 1) * c - s;
            break;
        }
        case BiquadKind::Lowpass1:
        case BiquadKind::Highpass1:
        case BiquadKind::Allpass1: break;  // handled above
    }
    return {Section{b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0}};
}

std::vector<Section> design(const PrototypeSpec& spec, const Rate& rate)
{
    validate(spec);
    const long double fs = hz(rate);
    const auto warp = [fs](const long double f) { return 2 * fs * std::tan(kPi * f / fs); };
    Zpk prototype = spec.response == Response::Butterworth ? butterworth(spec.order)
                  : spec.response == Response::Chebyshev1 ? chebyshev1(spec.order, spec.ripple_db)
                                                          : bessel(spec.order);
    Zpk analog;
    long double reference = 0;  // digital rad/sample where each section gets the same gain
    switch (spec.band) {
        case Band::Lowpass:
            require_below_nyquist(spec.cutoff_hz, "cutoff_hz", fs);
            analog = to_lowpass(std::move(prototype), warp(spec.cutoff_hz));
            break;
        case Band::Highpass:
            require_below_nyquist(spec.cutoff_hz, "cutoff_hz", fs);
            analog = to_highpass(std::move(prototype), warp(spec.cutoff_hz));
            reference = kPi;
            break;
        case Band::Bandpass:
        case Band::Bandstop: {
            require_below_nyquist(spec.high_hz, "high_hz", fs);
            const long double low = warp(spec.low_hz), high = warp(spec.high_hz);
            const long double centre = std::sqrt(low * high), bandwidth = high - low;
            if (spec.band == Band::Bandpass) {
                analog = to_bandpass(std::move(prototype), centre, bandwidth);
                reference = 2 * std::atan(centre / (2 * fs));
            } else {
                analog = to_bandstop(std::move(prototype), centre, bandwidth);
            }
            break;
        }
    }
    return to_sections(bilinear(analog, fs), reference);
}

std::complex<long double> response_at(const std::span<const Section> sections, const long double frequency_hz, const Rate& rate)
{
    const Complex z1 = std::polar(1.0L, -2 * kPi * frequency_hz / hz(rate));
    Complex h{1};
    for (const auto& s : sections) h *= section_response(s, z1);
    return h;
}

} // namespace s7::filter_design
