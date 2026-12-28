// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <s7/sweep_plan.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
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

} // namespace s7
