// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/signal_values.hpp"

#include <boost/multiprecision/cpp_int.hpp>

#include <algorithm>
#include <bit>
#include <charconv>

namespace s7 {
namespace {

using boost::multiprecision::cpp_int;
using Binary128 = std::numeric_limits<float128_t>;
static_assert(Binary128::radix == 2 && Binary128::digits == 113 && Binary128::max_exponent == 16384);
constexpr int binary128_fraction_bits = Binary128::digits - 1;
constexpr int binary128_minimum_quantum = Binary128::min_exponent - Binary128::digits;

cpp_int power_of_ten(unsigned exponent)
{
    cpp_int result = 1;
    cpp_int base = 10;
    for (; exponent != 0; exponent >>= 1) {
        if (exponent & 1) result *= base;
        if (exponent > 1) base *= base;
    }
    return result;
}

bool decimal_digit(char ch)
{
    return ch >= '0' && ch <= '9';
}

cpp_int divide_nearest_even(const cpp_int& numerator, const cpp_int& denominator)
{
    cpp_int quotient = numerator / denominator;
    const cpp_int twice_remainder = (numerator % denominator) << 1;
    if (twice_remainder > denominator || (twice_remainder == denominator && (quotient & 1) != 0)) {
        ++quotient;
    }
    return quotient;
}

} // namespace

float128_t detail::float128_from_decimal(std::string_view text, std::string_view what, std::string_view type)
{
    // The longest exact fixed-point decimal for a binary128 value fits here,
    // including subnormals. Bound integer conversion on untrusted input.
    constexpr int max_length = 20000;
    if (text.empty() || text.size() > max_length) {
        bad_value(what, "expected a binary128 decimal of 1 to 20000 characters");
    }

    const bool negative = text.front() == '-';
    if (negative || text.front() == '+') text.remove_prefix(1);
    std::string digits;
    digits.reserve(text.size());
    int fraction_digits = 0;
    bool seen_point = false;
    while (!text.empty()) {
        const char ch = text.front();
        if (decimal_digit(ch)) {
            digits.push_back(ch);
            if (seen_point) ++fraction_digits;
        } else if (ch == '.' && !seen_point) {
            seen_point = true;
        } else {
            break;
        }
        text.remove_prefix(1);
    }
    if (digits.empty()) bad_value(what, "expected a finite decimal for " + std::string(type));

    int exponent = 0;
    if (!text.empty() && (text.front() == 'e' || text.front() == 'E')) {
        text.remove_prefix(1);
        const bool negative_exponent = text.starts_with('-');
        if (negative_exponent || text.starts_with('+')) text.remove_prefix(1);
        if (text.empty()) bad_value(what, "expected a decimal exponent for " + std::string(type));
        unsigned magnitude = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), magnitude);
        if (end != text.data() + text.size() || error == std::errc::invalid_argument) {
            bad_value(what, "expected a decimal exponent for " + std::string(type));
        }
        // Any larger exponent is outside binary128 even after accounting for
        // every digit in the input. Clamp before combining signed exponents.
        constexpr unsigned exponent_limit = 2 * max_length;
        exponent = error == std::errc::result_out_of_range ? exponent_limit : std::min(magnitude, exponent_limit);
        if (negative_exponent) exponent = -exponent;
    } else if (!text.empty()) {
        bad_value(what, "expected a finite decimal for " + std::string(type));
    }

    const auto first = digits.find_first_not_of('0');
    if (first == std::string::npos) return negative ? -float128_t{} : float128_t{};
    const auto last = digits.find_last_not_of('0');
    const int scale = exponent - fraction_digits + static_cast<int>(digits.size() - 1 - last);
    const int order = scale + static_cast<int>(last - first);
    if (order > Binary128::max_exponent10) bad_value(what, "decimal is out of range for " + std::string(type));
    // Half the smallest positive binary128 subnormal is about 3.24e-4966.
    if (order < -4966) bad_value(what, "decimal underflows to 0 in " + std::string(type));

    cpp_int numerator = 0;
    for (auto index = first; index <= last; ++index) {
        numerator *= 10;
        numerator += digits[index] - '0';
    }
    cpp_int denominator = 1;
    if (scale >= 0) numerator *= power_of_ten(scale);
    else denominator = power_of_ten(-scale);

    // Find floor(log2(numerator/denominator)), then round to its binary128
    // quantum (or to the shared subnormal quantum) once, with ties to even.
    int binary_exponent = static_cast<int>(boost::multiprecision::msb(numerator))
                        - static_cast<int>(boost::multiprecision::msb(denominator));
    if (binary_exponent >= 0 ? numerator < (denominator << binary_exponent)
                             : (numerator << -binary_exponent) < denominator) {
        --binary_exponent;
    }
    const int quantum = std::max(binary_exponent - binary128_fraction_bits, binary128_minimum_quantum);
    if (quantum >= 0) denominator <<= quantum;
    else numerator <<= -quantum;
    const auto significand = divide_nearest_even(numerator, denominator);
    if (significand == 0) bad_value(what, "decimal underflows to 0 in " + std::string(type));
    if (quantum + static_cast<int>(boost::multiprecision::msb(significand)) >= Binary128::max_exponent) {
        bad_value(what, "decimal is out of range for " + std::string(type));
    }
    const auto result = math::ldexp(static_cast<float128_t>(significand.convert_to<uint128_t>()), quantum);
    return negative ? -result : result;
}

std::string format_binary128(float128_t value)
{
    const auto bits = std::bit_cast<uint128_t>(value);
    const bool negative = (bits >> 127) != 0;
    if (math::isnan(value)) return "nan";
    if (math::isinf(value)) return negative ? "-inf" : "inf";
    if (value == float128_t{}) return negative ? "-0" : "0";

    constexpr auto hidden_bit = uint128_t{1} << binary128_fraction_bits;
    constexpr int bias = Binary128::max_exponent - 1;
    const int stored_exponent = static_cast<int>((bits >> binary128_fraction_bits) & 0x7fff);
    const int quantum = stored_exponent ? stored_exponent - bias - binary128_fraction_bits : binary128_minimum_quantum;
    cpp_int numerator = (bits & (hidden_bit - 1)) | (stored_exponent ? hidden_bit : 0);
    cpp_int denominator = 1;

    // Estimate the decimal order with log10(2), then normalize the exact
    // rational so estimates close to a decimal boundary cannot affect output.
    int order = (quantum + static_cast<int>(boost::multiprecision::msb(numerator))) * 30103 / 100000;
    if (quantum >= 0) numerator <<= quantum;
    else denominator <<= -quantum;
    if (order >= 0) denominator *= power_of_ten(order);
    else numerator *= power_of_ten(-order);
    for (; numerator < denominator; --order) numerator *= 10;
    for (; numerator >= denominator * 10; ++order) denominator *= 10;

    constexpr int precision = Binary128::max_digits10;
    // Keep enough digits to round-trip every finite binary128 value.
    static const cpp_int decimal_scale = power_of_ten(precision - 1);
    auto digits = divide_nearest_even(numerator * decimal_scale, denominator).str();
    if (digits.size() > precision) ++order;
    digits.erase(digits.find_last_not_of('0') + 1);
    if (digits.size() > 1) digits.insert(1, 1, '.');
    if (negative) digits.insert(digits.begin(), '-');
    if (order != 0) digits += 'e' + std::to_string(order);
    return digits;
}

} // namespace s7
