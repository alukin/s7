// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/filter_design.hpp"
#include "s7/signal_values.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <sstream>

namespace s7::filter_design {
namespace {
template <typename Real>
using Complex = std::complex<Real>;

template <typename Real>
Complex<Real> polar(const Real magnitude, const Real angle)
{
    if constexpr (std::is_same_v<Real, float128_t>) {
        return {magnitude * math::cos(angle), magnitude * math::sin(angle)};
    } else {
        return std::polar(magnitude, angle);
    }
}

template <typename Real>
Complex<Real> complex_sqrt(const Complex<Real>& z)
{
    if constexpr (std::is_same_v<Real, float128_t>) {
        if (z == Complex<Real>{}) return z;
        // Compute the large component without cancellation, then recover the small one.
        const auto large = math::sqrt(math::abs(z) / 2 + math::abs(z.real()) / 2);
        if (z.real() >= 0) return {large, z.imag() / (2 * large)};
        return {math::abs(z.imag()) / (2 * large), math::copysign(large, z.imag())};
    } else {
        return std::sqrt(z);
    }
}

template <typename Real>
Real ln10()
{
    if constexpr (std::is_same_v<Real, float128_t>) {
        return math::log(Real{10});
    } else {
        return std::numbers::ln10_v<Real>;
    }
}

template <typename Real>
Real hz(const Rate& rate)
{
    return static_cast<Real>(rate.numerator) / static_cast<Real>(rate.denominator);
}

template <typename Real>
std::string number(const Real value)
{
    if constexpr (std::is_same_v<Real, float128_t>) {
        return format_binary128(value);
    } else {
        std::ostringstream out;
        out.precision(10);
        out << value;
        return out.str();
    }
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

template <typename Real>
void require_positive(const Real value, const char* name)
{
    if (!math::isfinite(value) || value <= 0) {
        throw std::invalid_argument(std::string(name) + " must be a positive finite number.");
    }
}

template <typename Real>
void require_below_nyquist(const Real frequency, const char* name, const Real rate_hz)
{
    if (!(frequency < rate_hz / 2)) {
        throw std::invalid_argument(std::string(name) + " = " + number(frequency) + " Hz is not below half the rate (" +
                                    number(rate_hz / 2) + " Hz).");
    }
}

// An analog or digital filter as zeros, poles and gain.
template <typename Real>
struct Zpk {
    std::vector<Complex<Real>> z, p;
    Real k{1};
};

template <typename Real>
Complex<Real> product_of_negated(const std::vector<Complex<Real>>& roots)
{
    Complex<Real> product{1};
    for (const auto& root : roots) product *= -root;
    return product;
}

// ---- normalized analog low-pass prototypes (cutoff 1 rad/s) ----------------

template <typename Real>
Zpk<Real> butterworth(const int n)
{
    Zpk<Real> prototype;
    for (int m = -n + 1; m < n; m += 2) prototype.p.push_back(-polar(Real{1}, math::pi_v<Real> * m / (2 * n)));
    return prototype;  // k = 1
}

// Passband ripple between 0 and -ripple dB up to 1 rad/s.
template <typename Real>
Zpk<Real> chebyshev1(const int n, const Real ripple_db)
{
    const Real epsilon = math::sqrt(math::expm1(ripple_db * (ln10<Real>() / 10)));
    const Real mu = math::asinh(1 / epsilon) / n;
    Zpk<Real> prototype;
    for (int m = -n + 1; m < n; m += 2) {
        const Real angle = math::pi_v<Real> * m / (2 * n);
        if constexpr (std::is_same_v<Real, float128_t>) {
            prototype.p.emplace_back(-math::sinh(mu) * math::cos(angle), -math::cosh(mu) * math::sin(angle));
        } else {
            prototype.p.push_back(-std::sinh(Complex<Real>(mu, angle)));
        }
    }
    prototype.k = product_of_negated(prototype.p).real();
    if (n % 2 == 0) prototype.k /= math::sqrt(1 + epsilon * epsilon);  // even orders start at the ripple bottom
    return prototype;
}

// Roots of a monic polynomial (coefficients[k] multiplies s^k) by the
// Aberth-Ehrlich iteration, then a few Newton polishing steps.
template <typename Real>
std::vector<Complex<Real>> polynomial_roots(const std::vector<Real>& coefficients)
{
    const auto degree = static_cast<int>(coefficients.size()) - 1;
    const auto evaluate = [&](const Complex<Real> s, Complex<Real>& derivative) {
        Complex<Real> value{coefficients[degree]};
        derivative = 0;
        for (int k = degree - 1; k >= 0; --k) {
            derivative = derivative * s + value;
            value = value * s + coefficients[k];
        }
        return value;
    };
    const Real radius = math::pow(math::abs(coefficients[0]), Real{1} / degree);
    std::vector<Complex<Real>> roots(degree);
    for (int k = 0; k < degree; ++k) roots[k] = polar(radius, 2 * math::pi_v<Real> * k / degree + Real{0.4L});
    for (int iteration = 0; iteration < 500; ++iteration) {
        Real largest = 0;
        for (int i = 0; i < degree; ++i) {
            Complex<Real> derivative;
            const Complex<Real> value = evaluate(roots[i], derivative);
            if (value == Complex<Real>{}) continue;
            const Complex<Real> ratio = value / derivative;
            Complex<Real> repulsion{};
            for (int j = 0; j < degree; ++j) {
                if (j != i) repulsion += Real{1} / (roots[i] - roots[j]);
            }
            const Complex<Real> step = ratio / (Real{1} - ratio * repulsion);
            roots[i] -= step;
            largest = std::max(largest, math::abs(step) / std::max(Real{1}, math::abs(roots[i])));
        }
        constexpr Real tolerance = std::is_same_v<Real, float128_t> ? Real{0x1p-109} : Real{1e-17L};
        if (largest < tolerance) break;
    }
    for (auto& root : roots) {
        for (int polish = 0; polish < 3; ++polish) {
            Complex<Real> derivative;
            const Complex<Real> value = evaluate(root, derivative);
            if (derivative != Complex<Real>{}) root -= value / derivative;
        }
    }
    return roots;
}

// Bessel-Thomson: maximally flat group delay, normalized so the gain is
// -3.01 dB at 1 rad/s (SciPy's norm='mag').
template <typename Real>
Zpk<Real> bessel(const int n)
{
    // Reverse Bessel polynomial: a_k = (2n - k)! / (2^(n - k) k! (n - k)!).
    const auto factorial = [](const int value) {
        Real result = 1;
        for (int i = 2; i <= value; ++i) result *= i;
        return result;
    };
    std::vector<Real> coefficients(n + 1);
    for (int k = 0; k <= n; ++k) {
        coefficients[k] = factorial(2 * n - k) / (math::ldexp(Real{1}, n - k) * factorial(k) * factorial(n - k));
    }
    Zpk<Real> prototype;
    prototype.p = polynomial_roots(coefficients);  // unit group delay at DC
    const auto gain_squared = [&](const Real w) {
        Real numerator = 1, denominator = 1;
        for (const auto& pole : prototype.p) {
            numerator *= std::norm(pole);
            denominator *= std::norm(Complex<Real>(0, w) - pole);
        }
        return numerator / denominator;
    };
    Real low = 0, high = 1;
    while (gain_squared(high) > Real{0.5}) high *= 2;
    for (int i = 0; i < 200; ++i) {
        const Real middle = (low + high) / 2;
        (gain_squared(middle) > Real{0.5} ? low : high) = middle;
    }
    const Real cutoff = (low + high) / 2;
    for (auto& pole : prototype.p) pole /= cutoff;
    prototype.k = product_of_negated(prototype.p).real();  // unit DC gain
    return prototype;
}

// ---- analog frequency transformations (edges in rad/s, prewarped) ----------

template <typename Real>
Zpk<Real> to_lowpass(Zpk<Real> f, const Real w0)
{
    const auto degree = static_cast<int>(f.p.size() - f.z.size());
    for (auto& z : f.z) z *= w0;
    for (auto& p : f.p) p *= w0;
    f.k *= math::pow(w0, static_cast<Real>(degree));
    return f;
}

template <typename Real>
Zpk<Real> to_highpass(Zpk<Real> f, const Real w0)
{
    const auto degree = f.p.size() - f.z.size();
    const Complex<Real> gain = product_of_negated(f.z) / product_of_negated(f.p);
    for (auto& z : f.z) z = w0 / z;
    for (auto& p : f.p) p = w0 / p;
    f.z.insert(f.z.end(), degree, Complex<Real>{});
    f.k *= gain.real();
    return f;
}

template <typename Real>
std::vector<Complex<Real>> split_band(const std::vector<Complex<Real>>& roots, const Real w0)
{
    std::vector<Complex<Real>> out;
    for (const auto& r : roots) out.push_back(r + complex_sqrt(r * r - w0 * w0));
    for (const auto& r : roots) out.push_back(r - complex_sqrt(r * r - w0 * w0));
    return out;
}

template <typename Real>
Zpk<Real> to_bandpass(Zpk<Real> f, const Real w0, const Real bandwidth)
{
    const auto degree = static_cast<int>(f.p.size() - f.z.size());
    for (auto& z : f.z) z *= bandwidth / 2;
    for (auto& p : f.p) p *= bandwidth / 2;
    Zpk<Real> out{split_band(f.z, w0), split_band(f.p, w0), f.k * math::pow(bandwidth, static_cast<Real>(degree))};
    out.z.insert(out.z.end(), degree, Complex<Real>{});
    return out;
}

template <typename Real>
Zpk<Real> to_bandstop(Zpk<Real> f, const Real w0, const Real bandwidth)
{
    const auto degree = f.p.size() - f.z.size();
    const Complex<Real> gain = product_of_negated(f.z) / product_of_negated(f.p);
    for (auto& z : f.z) z = (bandwidth / 2) / z;
    for (auto& p : f.p) p = (bandwidth / 2) / p;
    Zpk<Real> out{split_band(f.z, w0), split_band(f.p, w0), f.k * gain.real()};
    out.z.insert(out.z.end(), degree, Complex<Real>(0, w0));
    out.z.insert(out.z.end(), degree, Complex<Real>(0, -w0));
    return out;
}

// s = 2 fs (z - 1) / (z + 1); zeros at infinity go to z = -1.
template <typename Real>
Zpk<Real> bilinear(const Zpk<Real>& analog, const Real fs)
{
    const Real fs2 = 2 * fs;
    Zpk<Real> digital;
    Complex<Real> numerator{1}, denominator{1};
    for (const auto& z : analog.z) {
        digital.z.push_back((fs2 + z) / (fs2 - z));
        numerator *= fs2 - z;
    }
    for (const auto& p : analog.p) {
        digital.p.push_back((fs2 + p) / (fs2 - p));
        denominator *= fs2 - p;
    }
    digital.z.insert(digital.z.end(), analog.p.size() - analog.z.size(), Complex<Real>(-1));
    digital.k = analog.k * (numerator / denominator).real();
    return digital;
}

// ---- second-order sections ---------------------------------------------------

template <typename Real>
using Group = std::vector<Complex<Real>>;  // one real root, two real roots or a conjugate pair

// Real roots and one representative of each conjugate pair. Tiny imaginary
// parts left by the transformations are rounding: such roots are real.
template <typename Real>
std::pair<std::vector<Real>, std::vector<Complex<Real>>> classify(const std::vector<Complex<Real>>& roots)
{
    std::vector<Real> real;
    std::vector<Complex<Real>> upper;
    std::size_t lower = 0;
    // The Bessel polynomial roots can lose digits to cancellation at high order.
    constexpr Real real_tolerance = std::is_same_v<Real, float128_t> ? Real{0x1p-95} : Real{1e-13L};
    for (const auto& r : roots) {
        if (math::abs(r.imag()) <= real_tolerance * std::max(Real{1}, math::abs(r))) {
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

template <typename Real>
std::array<Real, 3> polynomial(const Group<Real>& roots)
{
    if (roots.size() == 1) return {1, -roots[0].real(), 0};
    return {1, -(roots[0] + roots[1]).real(), (roots[0] * roots[1]).real()};
}

template <typename Real>
Complex<Real> section_response(const SectionT<Real>& s, const Complex<Real> z1)
{
    return (s.b0 + s.b1 * z1 + s.b2 * z1 * z1) / (Real{1} + s.a1 * z1 + s.a2 * z1 * z1);
}

// Pairs every pole group with the nearest zeros (the single real pole first,
// so a real zero is left for it), orders the sections from the least to the
// most resonant, and gives each the same gain at `reference` (rad/sample) so
// no section amplifies far more than the others.
template <typename Real>
std::vector<SectionT<Real>> to_sections(const Zpk<Real>& digital, const Real reference)
{
    auto [real_poles, pole_pairs] = classify(digital.p);
    auto [real_zeros, zero_pairs] = classify(digital.z);
    std::ranges::sort(real_poles, [](Real a, Real b) { return math::abs(a) > math::abs(b); });
    std::vector<Group<Real>> pole_groups;
    if (real_poles.size() % 2 == 1) {
        pole_groups.push_back({Complex<Real>(real_poles.back())});
        real_poles.pop_back();
    }
    std::vector<Group<Real>> paired;
    for (const auto& p : pole_pairs) paired.push_back({p, std::conj(p)});
    for (std::size_t i = 0; i + 1 < real_poles.size(); i += 2) paired.push_back({Complex<Real>(real_poles[i]), Complex<Real>(real_poles[i + 1])});
    // Most resonant (closest to the unit circle) chooses its zeros first.
    std::ranges::sort(paired, [](const Group<Real>& a, const Group<Real>& b) { return math::abs(a[0]) > math::abs(b[0]); });
    pole_groups.insert(pole_groups.end(), paired.begin(), paired.end());

    const auto take_nearest_real = [&](const Complex<Real> target) {
        if (real_zeros.empty()) throw std::logic_error("Filter design has no real zero for a real pole.");
        const auto nearest = std::ranges::min_element(real_zeros, {}, [&](Real z) { return math::abs(Complex<Real>(z) - target); });
        const Complex<Real> zero(*nearest);
        real_zeros.erase(nearest);
        return zero;
    };
    std::vector<std::pair<Group<Real>, Group<Real>>> sections;  // (zeros, poles)
    for (const auto& poles : pole_groups) {
        Group<Real> zeros;
        if (poles.size() == 1) {
            zeros.push_back(take_nearest_real(poles[0]));
        } else {
            const auto pair = std::ranges::min_element(zero_pairs, {}, [&](const Complex<Real>& z) { return math::abs(z - poles[0]); });
            const Real pair_distance = pair == zero_pairs.end() ? std::numeric_limits<Real>::infinity()
                                                                       : math::abs(*pair - poles[0]);
            Real real_distance = std::numeric_limits<Real>::infinity();
            if (real_zeros.size() >= 2) {
                std::vector<Real> distances;
                for (const auto z : real_zeros) distances.push_back(math::abs(Complex<Real>(z) - poles[0]));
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

    std::vector<SectionT<Real>> out;
    const Complex<Real> z1 = polar(Real{1}, -reference);
    Real gain = digital.k;
    for (const auto& [zeros, poles] : sections) {
        const auto b = polynomial(zeros);
        const auto a = polynomial(poles);
        SectionT<Real> section{b[0], b[1], b[2], a[1], a[2]};
        const Real magnitude = math::abs(section_response(section, z1));
        if (magnitude > Real{1e-30L} && math::isfinite(magnitude)) {
            section.b0 /= magnitude;
            section.b1 /= magnitude;
            section.b2 /= magnitude;
            gain *= magnitude;
        }
        out.push_back(section);
    }
    const Real each = math::pow(math::abs(gain), Real{1} / static_cast<Real>(out.size()));
    for (std::size_t i = 0; i < out.size(); ++i) {
        const Real factor = i == 0 && gain < 0 ? -each : each;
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

namespace {

template <typename Param>
void validate_spec(const BiquadSpecT<Param>& spec)
{
    require_positive(spec.frequency_hz, "frequency_hz");
    require_positive(spec.q, "q");
    if (!math::isfinite(spec.gain_db)) throw std::invalid_argument("gain_db must be finite.");
}

template <typename Param>
void validate_spec(const PrototypeSpecT<Param>& spec)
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

template <typename Param>
auto design_filter(const BiquadSpecT<Param>& spec, const Rate& rate) -> std::vector<SectionT<DesignReal<Param>>>
{
    using Real = DesignReal<Param>;
    validate_spec(spec);
    const Real fs = hz<Real>(rate);
    require_below_nyquist<Real>(spec.frequency_hz, "frequency_hz", fs);
    // RBJ audio-EQ cookbook (bilinear transform prewarped at the frequency).
    // First-order sections: 1/(1+s), s/(1+s) and (1-s)/(1+s) with
    // s = (1/t)(1 - z^-1)/(1 + z^-1), t = tan(pi f / fs).
    const Real t = math::tan(math::pi_v<Real> * spec.frequency_hz / fs), pole = (t - 1) / (t + 1);
    switch (spec.kind) {
        case BiquadKind::Lowpass1: return {SectionT<Real>{t / (t + 1), t / (t + 1), 0, pole, 0}};
        case BiquadKind::Highpass1: return {SectionT<Real>{1 / (t + 1), -1 / (t + 1), 0, pole, 0}};
        case BiquadKind::Allpass1: return {SectionT<Real>{pole, 1, 0, pole, 0}};
        default: break;
    }
    const Real w0 = 2 * math::pi_v<Real> * spec.frequency_hz / fs;
    const Real c = math::cos(w0), alpha = math::sin(w0) / (2 * static_cast<Real>(spec.q));
    const Real a = math::pow(Real{10}, static_cast<Real>(spec.gain_db) / 40);
    Real b0{}, b1{}, b2{}, a0{}, a1{}, a2{};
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
            const Real s = 2 * math::sqrt(a) * alpha;
            b0 = a * ((a + 1) - (a - 1) * c + s); b1 = 2 * a * ((a - 1) - (a + 1) * c); b2 = a * ((a + 1) - (a - 1) * c - s);
            a0 = (a + 1) + (a - 1) * c + s; a1 = -2 * ((a - 1) + (a + 1) * c); a2 = (a + 1) + (a - 1) * c - s;
            break;
        }
        case BiquadKind::Highshelf: {
            const Real s = 2 * math::sqrt(a) * alpha;
            b0 = a * ((a + 1) + (a - 1) * c + s); b1 = -2 * a * ((a - 1) + (a + 1) * c); b2 = a * ((a + 1) + (a - 1) * c - s);
            a0 = (a + 1) - (a - 1) * c + s; a1 = 2 * ((a - 1) - (a + 1) * c); a2 = (a + 1) - (a - 1) * c - s;
            break;
        }
        case BiquadKind::Lowpass1:
        case BiquadKind::Highpass1:
        case BiquadKind::Allpass1: break;  // handled above
    }
    return {SectionT<Real>{b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0}};
}

template <typename Param>
auto design_filter(const PrototypeSpecT<Param>& spec, const Rate& rate) -> std::vector<SectionT<DesignReal<Param>>>
{
    using Real = DesignReal<Param>;
    validate_spec(spec);
    const Real fs = hz<Real>(rate);
    const auto warp = [fs](const Real f) { return 2 * fs * math::tan(math::pi_v<Real> * f / fs); };
    Zpk<Real> prototype = spec.response == Response::Butterworth ? butterworth<Real>(spec.order)
                  : spec.response == Response::Chebyshev1 ? chebyshev1<Real>(spec.order, spec.ripple_db)
                                                          : bessel<Real>(spec.order);
    Zpk<Real> analog;
    Real reference = 0;  // digital rad/sample where each section gets the same gain
    switch (spec.band) {
        case Band::Lowpass:
            require_below_nyquist<Real>(spec.cutoff_hz, "cutoff_hz", fs);
            analog = to_lowpass(std::move(prototype), warp(spec.cutoff_hz));
            break;
        case Band::Highpass:
            require_below_nyquist<Real>(spec.cutoff_hz, "cutoff_hz", fs);
            analog = to_highpass(std::move(prototype), warp(spec.cutoff_hz));
            reference = math::pi_v<Real>;
            break;
        case Band::Bandpass:
        case Band::Bandstop: {
            require_below_nyquist<Real>(spec.high_hz, "high_hz", fs);
            const Real low = warp(spec.low_hz), high = warp(spec.high_hz);
            const Real centre = math::sqrt(low * high), bandwidth = high - low;
            if (spec.band == Band::Bandpass) {
                analog = to_bandpass(std::move(prototype), centre, bandwidth);
                reference = 2 * math::atan(centre / (2 * fs));
            } else {
                analog = to_bandstop(std::move(prototype), centre, bandwidth);
            }
            break;
        }
    }
    return to_sections(bilinear(analog, fs), reference);
}

} // namespace

void validate(const BiquadSpec& spec) { validate_spec(spec); }
void validate(const BiquadSpec128& spec) { validate_spec(spec); }
void validate(const PrototypeSpec& spec) { validate_spec(spec); }
void validate(const PrototypeSpec128& spec) { validate_spec(spec); }

std::vector<Section> design(const BiquadSpec& spec, const Rate& rate) { return design_filter(spec, rate); }
std::vector<SectionT<float128_t>> design(const BiquadSpec128& spec, const Rate& rate) { return design_filter(spec, rate); }
std::vector<Section> design(const PrototypeSpec& spec, const Rate& rate) { return design_filter(spec, rate); }
std::vector<SectionT<float128_t>> design(const PrototypeSpec128& spec, const Rate& rate) { return design_filter(spec, rate); }

std::complex<long double> response_at(const std::span<const Section> sections, const long double frequency_hz, const Rate& rate)
{
    const auto z1 = std::polar(1.0L, -2 * math::pi_v<long double> * frequency_hz / hz<long double>(rate));
    Complex<long double> h{1};
    for (const auto& s : sections) h *= section_response(s, z1);
    return h;
}

} // namespace s7::filter_design
