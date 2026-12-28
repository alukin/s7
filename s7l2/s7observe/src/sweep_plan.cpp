// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <s7/sweep_plan.hpp>

#include <algorithm>
#include <boost/multiprecision/cpp_int.hpp>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <set>
#include <stdexcept>

namespace s7 {
namespace {
constexpr std::size_t max_axis_values = 65'536;

bool is_integer(const boost::json::value& value)
{
    return value.is_int64() || value.is_uint64();
}
} // namespace

boost::json::object SweepAxis::to_json() const
{
    return {{"element", element}, {"parameter", parameter}, {"selection", selection}};
}

SweepAxis SweepAxis::from_json(const boost::json::value& value)
{
    const auto& object = value.as_object();
    SweepAxis axis{std::string(object.at("element").as_string()), std::string(object.at("parameter").as_string()),
                   object.at("selection")};
    if (axis.element.empty() || axis.parameter.empty() || axis.parameter.find(':') != std::string::npos)
        throw std::invalid_argument("A sweep needs a valid element path and parameter.");
    if (!axis.selection.is_array() && !axis.selection.is_object())
        throw std::invalid_argument("Use a value list or a start, stop and step range.");
    return axis;
}

boost::json::array SweepAxis::values() const
{
    if (selection.is_array()) {
        const auto& list = selection.as_array();
        if (list.empty() || list.size() > max_axis_values)
            throw std::invalid_argument("Enter 1 to 65,536 values per parameter.");
        return list;
    }

    const auto& range = selection.as_object();
    const auto& start = range.at("start");
    const auto& stop = range.at("stop");
    const auto& step = range.at("step");
    boost::json::array result;
    if (is_integer(start) && is_integer(stop) && is_integer(step)) {
        // The wide intermediate keeps the full difference of any two JSON integers.
        __extension__ using Wide = __int128;
        const auto wide = [](const boost::json::value& value) -> Wide {
            if (value.is_uint64()) return value.as_uint64();
            return value.as_int64();
        };
        const auto first = wide(start), last = wide(stop), increment = wide(step);
        if (last < first || increment <= 0)
            throw std::invalid_argument("Use a positive step and a stop at or above the start.");
        const auto intervals = (last - first) / increment;
        if (intervals >= max_axis_values)
            throw std::invalid_argument("A range may contain up to 65,536 values.");
        for (Wide index = 0; index <= intervals; ++index) {
            const auto value = first + index * increment;
            if (value <= std::numeric_limits<std::int64_t>::max())
                result.emplace_back(static_cast<std::int64_t>(value));
            else
                result.emplace_back(static_cast<std::uint64_t>(value));
        }
        return result;
    }

    const long double first = start.to_number<double>();
    const long double last = stop.to_number<double>();
    const long double increment = step.to_number<double>();
    if (!std::isfinite(first) || !std::isfinite(last) || !std::isfinite(increment) || last < first || increment <= 0)
        throw std::invalid_argument("Use finite numbers, a positive step and a stop at or above the start.");
    const auto intervals = (last - first) / increment;
    const auto nearest = std::round(intervals);
    const auto tolerance = 8 * std::numeric_limits<double>::epsilon() * std::max(1.0L, intervals);
    const bool on_endpoint = nearest >= 1 && std::abs(intervals - nearest) <= tolerance;
    const auto count = (on_endpoint ? nearest : std::floor(intervals)) + 1;
    if (!std::isfinite(count) || count > max_axis_values)
        throw std::invalid_argument("A range may contain up to 65,536 values.");
    for (std::size_t index = 0; index < static_cast<std::size_t>(count); ++index) {
        const auto value = static_cast<double>(on_endpoint && index + 1 == count ? last : first + index * increment);
        if (!result.empty() && value <= result.back().as_double())
            throw std::invalid_argument("The step is too small to produce distinct values.");
        result.emplace_back(value);
    }
    return result;
}

std::vector<Rate> sweep_rates(const boost::json::value& selection)
{
    using boost::multiprecision::cpp_rational;
    const auto rate_from_json = [](const boost::json::value& value) {
        if (value.is_string()) return Rate::parse_hz(std::string_view(value.as_string()));
        if (value.is_uint64()) return Rate::reduced(value.as_uint64(), 1);
        if (value.is_int64() && value.as_int64() > 0)
            return Rate::reduced(static_cast<std::uint64_t>(value.as_int64()), 1);
        if (value.is_double()) {
            char buffer[64];
            const auto [end, error] = std::to_chars(buffer, buffer + sizeof buffer, value.as_double());
            if (error == std::errc{}) return Rate::parse_hz({buffer, static_cast<std::size_t>(end - buffer)});
        }
        throw std::invalid_argument("Use a positive sampling rate in Hz or a numerator/denominator fraction.");
    };
    std::vector<Rate> result;
    if (const auto* list = selection.if_array()) {
        if (list->empty() || list->size() > max_axis_values)
            throw std::invalid_argument("Enter 1 to 65,536 sampling rates.");
        std::set<std::pair<std::uint64_t, std::uint64_t>> seen;
        for (const auto& value : *list) {
            const auto rate = rate_from_json(value);
            if (!seen.emplace(rate.numerator, rate.denominator).second)
                throw std::invalid_argument("Duplicate sampling rate " + rate.to_string() + ".");
            result.push_back(rate);
        }
        return result;
    }

    const auto& range = selection.as_object();
    const auto* step = range.if_contains("step");
    const auto* factor = range.if_contains("factor");
    if (range.size() != 3 || (step == nullptr) == (factor == nullptr))
        throw std::invalid_argument("Enter sampling-rate start, stop and either step or factor.");
    const auto rational = [](Rate rate) { return cpp_rational(rate.numerator, rate.denominator); };
    auto current = rational(rate_from_json(range.at("start")));
    const auto stop = rational(rate_from_json(range.at("stop")));
    const auto increment = rational(rate_from_json(step ? *step : *factor));
    if (current > stop || (factor && increment <= 1))
        throw std::invalid_argument("Use a stop at or above the start and a geometric factor greater than one.");
    constexpr auto limit = std::numeric_limits<std::uint64_t>::max();
    for (; current <= stop;) {
        if (result.size() == max_axis_values)
            throw std::invalid_argument("A sampling-rate range may contain up to 65,536 values.");
        const auto numerator = boost::multiprecision::numerator(current);
        const auto denominator = boost::multiprecision::denominator(current);
        if (numerator > limit || denominator > limit)
            throw std::invalid_argument("A generated sampling rate exceeds the exact rational range.");
        result.push_back({numerator.convert_to<std::uint64_t>(), denominator.convert_to<std::uint64_t>()});
        if (step) current += increment;
        else current *= increment;
    }
    return result;
}

} // namespace s7
