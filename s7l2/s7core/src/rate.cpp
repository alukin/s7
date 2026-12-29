// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/rate.hpp"
#include "s7/element.hpp"

#include <boost/multiprecision/cpp_int.hpp>

#include <charconv>
#include <algorithm>
#include <cmath>
#include <format>
#include <numeric>
#include <limits>
#include <stdexcept>

namespace s7 {
namespace {
using boost::multiprecision::cpp_int;
using boost::multiprecision::cpp_rational;

cpp_rational positive_decimal(std::string_view text)
{
    if (text.starts_with('+')) text.remove_prefix(1);
    if (text.empty() || text.size() > 128) throw std::invalid_argument("Expected a finite decimal.");
    cpp_int numerator = 0, denominator = 1;
    int fraction_digits = 0;
    bool fraction = false;
    bool has_digits = false;
    const auto exponent_at = text.find_first_of("eE");
    for (const char digit : text.substr(0, exponent_at)) {
        if (digit == '.' && !fraction) {
            fraction = true;
            continue;
        }
        if (digit < '0' || digit > '9') throw std::invalid_argument("Expected a finite nonnegative decimal.");
        has_digits = true;
        numerator = numerator * 10 + digit - '0';
        if (fraction) ++fraction_digits;
    }
    if (!has_digits) throw std::invalid_argument("Expected a finite decimal.");
    int exponent = 0;
    if (exponent_at != std::string_view::npos) {
        auto suffix = text.substr(exponent_at + 1);
        if (suffix.starts_with('+')) suffix.remove_prefix(1);
        const auto [end, error] = std::from_chars(suffix.data(), suffix.data() + suffix.size(), exponent);
        if (error != std::errc{} || end != suffix.data() + suffix.size() || exponent < -1024 || exponent > 1024)
            throw std::invalid_argument("Decimal exponent is invalid or out of range.");
    }
    const auto power = exponent - fraction_digits;
    for (int i = 0; i < std::abs(power); ++i) {
        if (power > 0) numerator *= 10;
        else denominator *= 10;
    }
    return cpp_rational(numerator, denominator);
}

cpp_rational decimal_duration(double seconds)
{
    char buffer[64];
    const auto encoded = std::to_chars(buffer, buffer + sizeof buffer, seconds);
    if (encoded.ec != std::errc{}) throw std::invalid_argument("Cannot represent duration.");
    return positive_decimal({buffer, static_cast<std::size_t>(encoded.ptr - buffer)});
}
}

Rate Rate::parse_hz(std::string_view hz)
{
    const auto divide = hz.find('/');
    const auto value = divide == std::string_view::npos ? positive_decimal(hz) : [&] {
        const auto parse_integer = [](std::string_view text) {
            std::uint64_t result{};
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), result);
            if (error != std::errc{} || end != text.data() + text.size() || result == 0)
                throw std::invalid_argument("A rational rate needs two positive integers.");
            return result;
        };
        return cpp_rational(parse_integer(hz.substr(0, divide)), parse_integer(hz.substr(divide + 1)));
    }();
    const auto numerator = boost::multiprecision::numerator(value);
    const auto denominator = boost::multiprecision::denominator(value);
    constexpr auto limit = std::numeric_limits<std::uint64_t>::max();
    if (numerator <= 0 || numerator > limit || denominator > limit)
        throw std::invalid_argument("Rate must be positive with a representable numerator and denominator.");
    return {numerator.convert_to<std::uint64_t>(), denominator.convert_to<std::uint64_t>()};
}

std::uint64_t Rate::complete_steps(double seconds) const
{
    if (!std::isfinite(seconds) || seconds < 0)
        throw std::invalid_argument("Run duration must be finite and nonnegative.");
    if (seconds == 0) return 0;
    const auto duration = decimal_duration(seconds);
    const cpp_int steps = boost::multiprecision::numerator(duration) * numerator /
                          (boost::multiprecision::denominator(duration) * denominator);
    if (steps > std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("Run duration exceeds the supported step count.");
    return steps.convert_to<std::uint64_t>();
}

std::int64_t Rate::step_time_ns(const std::uint64_t step) const
{
    constexpr auto max=std::numeric_limits<std::uint64_t>::max();
    constexpr std::uint64_t ns_per_second=1'000'000'000;
    if (numerator && denominator<=max/ns_per_second) {
        const auto scale=denominator*ns_per_second;
        if (scale && step<=(max-numerator/2)/scale) {
            const auto rounded=(step*scale+numerator/2)/numerator;
            if (rounded>static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
                throw std::overflow_error("Model time exceeds the signed 64-bit nanosecond range.");
            return static_cast<std::int64_t>(rounded);
        }
    }
    using boost::multiprecision::uint256_t;
    const uint256_t scaled = uint256_t(step) * denominator * ns_per_second;
    const uint256_t rounded = (scaled + numerator / 2) / numerator;
    if (rounded > std::numeric_limits<std::int64_t>::max()) {
        throw std::overflow_error("Model time exceeds the signed 64-bit nanosecond range.");
    }
    return rounded.convert_to<std::int64_t>();
}

std::uint64_t Rate::first_step_at_ns(const std::int64_t time_ns) const
{
    if (time_ns <= 0) return 0;
    using boost::multiprecision::uint256_t;
    // Invert the rounded timestamp directly: step * scale + numerator/2
    // must reach time_ns * numerator. Several steps can share one ns.
    if (!numerator || !denominator) throw std::invalid_argument("A rate must be positive.");
    const uint256_t scale = uint256_t(denominator) * 1'000'000'000u;
    const uint256_t threshold = uint256_t(time_ns) * numerator - numerator / 2;
    const uint256_t step = (threshold + scale - 1) / scale;
    if (step > std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("Model step exceeds the unsigned 64-bit range.");
    const auto index = step.convert_to<std::uint64_t>();
    static_cast<void>(step_time_ns(index)); // The next timestamp must also be representable.
    return index;
}

std::optional<std::uint64_t> Rate::whole_samples(const double seconds) const
{
    if (!std::isfinite(seconds) || seconds < 0) return std::nullopt;
    const long double samples = static_cast<long double>(seconds) * numerator / denominator;
    const long double whole = std::round(samples);
    if (whole >= 0x1p64L || std::abs(samples - whole) > 1e-6L) return std::nullopt;
    return static_cast<std::uint64_t>(whole);
}

std::uint64_t detail::duration_samples(const Rate& rate, const double seconds, const std::string_view name,
    std::optional<TimingAdjustment>* adjustment, std::uint64_t minimum, std::uint64_t maximum)
{
    if (const auto samples = rate.whole_samples(seconds)) return *samples;
    if (!std::isfinite(seconds) || seconds < 0)
        throw std::invalid_argument(std::format("'{}' must be a finite, nonnegative time in seconds.", name));
    const auto samples = static_cast<long double>(seconds) * rate.numerator / rate.denominator;
    if (samples >= 0x1p64L)
        throw std::invalid_argument(std::format("'{}' of {} s exceeds the supported sample count at {}.",
                                                name, seconds, rate.to_string()));
    if (adjustment) {
        // Use the configured decimal so exact half samples round later even
        // when the binary64 representation of the duration rounds down.
        const auto duration = decimal_duration(seconds);
        const cpp_int numerator = boost::multiprecision::numerator(duration) * rate.numerator;
        const cpp_int denominator = boost::multiprecision::denominator(duration) * rate.denominator;
        const cpp_int rounded = (2 * numerator + denominator) / (2 * denominator);
        const auto aligned = rounded >= maximum ? maximum : std::max(rounded.convert_to<std::uint64_t>(), minimum);
        adjustment->emplace(TimingAdjustment{{}, std::string(name), rate, seconds, aligned});
        return aligned;
    }
    throw std::invalid_argument(std::format(
        "'{}' of {} s falls between samples at {} ({} samples). "
        "Choose a sampling rate or adjust '{}' so the time lands on a sample boundary.",
        name, seconds, rate.to_string(), static_cast<double>(samples), name));
}

Rate Rate::reduced(const std::uint64_t numerator, const std::uint64_t denominator)
{
    if (numerator == 0 || denominator == 0) {
        throw std::invalid_argument("A rate must be a positive number of samples per second.");
    }
    const auto divisor = std::gcd(numerator, denominator);
    return Rate{numerator / divisor, denominator / divisor};
}

Rate Rate::from_seconds(const double dt_seconds)
{
    if (!(dt_seconds > 0.0) || !std::isfinite(dt_seconds)) {
        throw std::invalid_argument("A model-time step must be a positive, finite number of seconds.");
    }
    if (dt_seconds < 1e-9 || dt_seconds > 9e9) {
        throw std::invalid_argument("A model-time step must be between 1 ns and 9e9 s.");
    }
    // Recover a simple rational period from the configured binary64 value.
    // Stop within binary64 rounding precision, rather than quantizing each
    // period to nanoseconds (which shifts e.g. 44.1 kHz to another rate).
    // Normalize the binary64 reciprocal round trip first: dt and a configured
    // Hz value of 1/dt must recover the same rational despite a one-ulp round
    // trip difference. This does not round to a fixed time unit.
    const long double period = 1.0 / (1.0 / dt_seconds);
    long double remainder = period;
    std::uint64_t p0 = 0, p1 = 1, q0 = 1, q1 = 0;
    constexpr auto max = std::numeric_limits<std::uint64_t>::max();
    for (;;) {
        const auto whole = std::floor(remainder);
        if (whole >= static_cast<long double>(max)) break;
        const auto a = static_cast<std::uint64_t>(whole);
        if ((p1 && a > (max - p0) / p1) || (q1 && a > (max - q0) / q1)) break;
        const auto p = a * p1 + p0, q = a * q1 + q0;
        if (p && q && std::abs(static_cast<long double>(p) / q - period)
                <= period * 2 * std::numeric_limits<double>::epsilon())
            return reduced(q, p);
        p0 = p1; p1 = p; q0 = q1; q1 = q;
        const auto fraction = remainder - whole;
        if (fraction == 0) break;
        remainder = 1 / fraction;
    }
    throw std::invalid_argument("Model-time step cannot be represented as a rational rate.");
}

Rate Rate::from_hz(const double hz)
{
    if (!(hz > 0.0) || !std::isfinite(hz)) {
        throw std::invalid_argument("A sample rate must be a positive, finite number of Hz.");
    }
    return from_seconds(1.0 / hz);
}

std::string Rate::to_string() const
{
    if (denominator == 1) {
        return std::to_string(numerator) + " Hz";
    }
    return std::format("{:g} Hz ({}/{})", to_hz(), numerator, denominator);
}

} // namespace s7
