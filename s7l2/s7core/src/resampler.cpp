// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/resampler.hpp"

#include <boost/multiprecision/cpp_int.hpp>

#include <cmath>
#include <limits>
#include <numeric>

namespace s7::resampling {
namespace {
using boost::multiprecision::uint256_t;

template <typename Real>
Real hz(const Rate& rate)
{
    return static_cast<Real>(rate.numerator) / static_cast<Real>(rate.denominator);
}

// Modified Bessel function of the first kind, order zero, by its power series.
template <typename Real>
Real bessel_i0(const Real x)
{
    Real sum = 1, term = 1;
    const Real half = x / 2;
    constexpr Real tolerance = std::is_same_v<Real, float128_t> ? std::numeric_limits<Real>::epsilon() / 8 : Real{1e-21L};
    for (int k = 1; k < 1000; ++k) {
        term *= (half / k) * (half / k);
        sum += term;
        if (term < sum * tolerance) break;
    }
    return sum;
}
template <typename Real>
std::vector<Real> design_kernel(const Rate& input, const Rate& output, const Real attenuation_db, const std::size_t max_taps)
{
    const Real fs_in = hz<Real>(input), fs_out = hz<Real>(output);
    // Evaluate the published design constants in the working precision.
    constexpr Real cutoff_fraction = Real{9} / 20, transition_fraction = Real{1} / 10;
    const Real cutoff = cutoff_fraction * fs_out, transition = transition_fraction * fs_out;
    const Real omega = 2 * math::pi_v<Real> * transition / fs_in;
    const Real a = attenuation_db;
    const Real beta = a > 50 ? (Real{1102} / 10000) * (a - Real{87} / 10)
                    : a >= 21 ? (Real{5842} / 10000) * math::pow(a - 21, Real{2} / 5) + (Real{7886} / 100000) * (a - 21)
                              : Real{};
    const Real order = (a - 8) / ((Real{457} / 200) * omega);
    const Real estimate = -math::floor(-order) + 1;
    // The actual kernel must be odd, so an even cap admits one fewer tap.
    const auto largest_odd = max_taps == 0 ? 0 : max_taps - (max_taps % 2 == 0);
    if (!(estimate >= 1 && estimate <= static_cast<Real>(largest_odd))) {
        throw std::invalid_argument("Resampler anti-aliasing filter from " + input.to_string() + " to " + output.to_string() +
                                    " would need more than " + std::to_string(max_taps) + " taps.");
    }
    auto count = static_cast<std::size_t>(estimate);
    if (count % 2 == 0) ++count; // odd: an integer group delay
    const auto middle = static_cast<Real>((count - 1) / 2);
    const Real band = 2 * cutoff / fs_in;
    const Real window_scale = bessel_i0(beta);
    std::vector<Real> taps(count);
    Real sum = 0;
    [[maybe_unused]] Real compensation = 0;
    for (std::size_t n = 0; n < count; ++n) {
        const Real offset = static_cast<Real>(n) - middle;
        const Real angle = math::pi_v<Real> * (band * offset);
        const Real sinc = angle == 0 ? 1 : math::sin(angle) / angle;
        const Real ratio = middle == 0 ? 0 : offset / middle;
        const Real window = bessel_i0(beta * math::sqrt(std::max(Real{}, 1 - ratio * ratio))) / window_scale;
        taps[n] = band * sinc * window;
        if constexpr (std::is_same_v<Real, float128_t>) {
            const Real corrected = taps[n] - compensation;
            const Real next = sum + corrected;
            compensation = (next - sum) - corrected;
            sum = next;
        } else {
            sum += taps[n];
        }
    }
    for (auto& tap : taps) tap /= sum; // unit gain at DC
    return taps;
}

// Round a nonnegative rational fraction directly to binary128. Each operand
// fits in 128 bits. The shifted numerator needs at most 128 + 113 bits.
float128_t ratio128(const uint128_t numerator, const uint128_t denominator)
{
    constexpr int digits = std::numeric_limits<float128_t>::digits;
    if (denominator <= (uint128_t{1} << digits)) {
        return static_cast<float128_t>(numerator) / static_cast<float128_t>(denominator);
    }
    if (numerator == 0) return 0;
    const uint256_t n = numerator, d = denominator;
    int shift = static_cast<int>(boost::multiprecision::msb(d)) - static_cast<int>(boost::multiprecision::msb(n));
    if ((n << shift) < d) ++shift;
    shift += digits - 1;
    const uint256_t scaled = n << shift;
    uint256_t significand, remainder;
    boost::multiprecision::divide_qr(scaled, d, significand, remainder);
    remainder <<= 1;
    if (remainder > d || (remainder == d && (significand & 1) != 0)) ++significand;
    return math::ldexp(static_cast<float128_t>(significand.convert_to<uint128_t>()), -shift);
}

template <typename MakePosition>
auto locate_sample(const std::uint64_t step, const Rate& input, const Rate& output, MakePosition make_position)
{
    if (input.denominator == 1 && output.denominator == 1 && input.numerator && output.numerator &&
        step <= std::numeric_limits<std::uint64_t>::max() / input.numerator) {
        const auto scaled = step * input.numerator;
        return make_position(scaled / output.numerator, scaled % output.numerator, output.numerator);
    }
    const uint256_t numerator = uint256_t(step) * input.numerator * output.denominator;
    const uint256_t denominator = uint256_t(input.denominator) * output.numerator;
    uint256_t index, remainder;
    boost::multiprecision::divide_qr(numerator, denominator, index, remainder);
    if (index > std::numeric_limits<std::uint64_t>::max()) throw std::overflow_error("Resampler input index overflow.");
    return make_position(index.convert_to<std::uint64_t>(), remainder, denominator);
}
} // namespace

std::vector<long double> design_anti_aliasing(const Rate& input, const Rate& output, const double attenuation_db,
                                             const std::size_t max_taps)
{
    return design_kernel(input, output, static_cast<long double>(attenuation_db), max_taps);
}

std::vector<float128_t> design_anti_aliasing128(const Rate& input, const Rate& output, const float128_t attenuation_db,
                                               const std::size_t max_taps)
{
    return design_kernel(input, output, attenuation_db, max_taps);
}

Position input_position(const std::uint64_t step, const Rate& input, const Rate& output)
{
    return locate_sample(step, input, output, [](const std::uint64_t index, const auto& remainder, const auto& denominator) {
        return Position{index, static_cast<long double>(remainder) / static_cast<long double>(denominator)};
    });
}

Position128 input_position128(const std::uint64_t step, const Rate& input, const Rate& output)
{
    return locate_sample(step, input, output, [](const std::uint64_t index, const auto& remainder, const auto& denominator) {
        const auto n = static_cast<uint128_t>(remainder), d = static_cast<uint128_t>(denominator);
        return Position128{index, ratio128(n, d), ratio128(d - n, d)};
    });
}

bool sample_before(const std::uint64_t a, const Rate& rate_a, const std::uint64_t b, const Rate& rate_b)
{
    // a * den_a / num_a < b * den_b / num_b  <=>  a * den_a * num_b < b * den_b * num_a
    if (rate_a.denominator == 1 && rate_b.denominator == 1)
        return uint128_t(a) * rate_b.numerator < uint128_t(b) * rate_a.numerator;
    return uint256_t(a) * rate_a.denominator * rate_b.numerator < uint256_t(b) * rate_b.denominator * rate_a.numerator;
}

std::uint64_t samples_through(const std::uint64_t step, const Rate& rate, const Rate& model)
{
    if (rate.denominator==1 && model.denominator==1 && rate.numerator && model.numerator &&
        step<=std::numeric_limits<std::uint64_t>::max()/rate.numerator) {
        const auto count=step*rate.numerator/model.numerator;
        if (count==std::numeric_limits<std::uint64_t>::max()) throw std::overflow_error("Rate domain sample count overflow.");
        return count+1;
    }
    const uint256_t count = uint256_t(step) * rate.numerator * model.denominator / (uint256_t(rate.denominator) * model.numerator);
    if (count >= std::numeric_limits<std::uint64_t>::max()) throw std::overflow_error("Rate domain sample count overflow.");
    return count.convert_to<std::uint64_t>() + 1;
}

SampleCounter::SampleCounter(const Rate& rate, const Rate& model) : rate_(rate), model_(model)
{
    // samples = floor(step * a / b) + 1 with a = rate.num * model.den and
    // b = rate.den * model.num, each a product of two 64-bit values.
    auto a = uint128_t(rate.numerator) * model.denominator;
    auto b = uint128_t(rate.denominator) * model.numerator;
    if (a == 0 || b == 0) return;
    const auto divisor = std::gcd(a, b);
    a /= divisor;
    b /= divisor;
    if (a > std::numeric_limits<std::uint64_t>::max() || b > std::numeric_limits<std::uint64_t>::max()) return;
    numerator_ = static_cast<std::uint64_t>(a);
    denominator_ = static_cast<std::uint64_t>(b);
    fast_ = true;
}

std::uint64_t SampleCounter::samples_through(const std::uint64_t step) const
{
    if (!fast_) return resampling::samples_through(step, rate_, model_);
    const auto count = uint128_t(step) * numerator_ / denominator_;
    if (count >= std::numeric_limits<std::uint64_t>::max()) throw std::overflow_error("Rate domain sample count overflow.");
    return static_cast<std::uint64_t>(count) + 1;
}

} // namespace s7::resampling
