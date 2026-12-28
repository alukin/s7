// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <s7/signal_statistics.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace s7 {
namespace {
std::optional<double> read_number(const boost::json::object& settings, const char* key)
{
    const auto* value = settings.if_contains(key);
    if (!value || value->is_null()) return std::nullopt;
    const auto number = value->to_number<double>();
    if (!std::isfinite(number)) throw std::invalid_argument("Measurement values must be finite.");
    return number;
}
} // namespace

bool MeasurementWindow::contains(double model_time) const
{
    return model_time >= start && (!stop || model_time <= *stop);
}

MeasurementWindow MeasurementWindow::from_json(const boost::json::object& settings)
{
    MeasurementWindow window{read_number(settings, "start_seconds").value_or(0), read_number(settings, "stop_seconds")};
    if (window.start < 0 || (window.stop && *window.stop < window.start))
        throw std::invalid_argument("Use a nonnegative measurement start and a stop at or after the start.");
    return window;
}

boost::json::object MeasurementWindow::to_json() const
{
    boost::json::object value{{"start_seconds", start}};
    if (stop) value["stop_seconds"] = *stop;
    return value;
}

boost::json::object StatisticsReading::to_json() const
{
    boost::json::object result{{"samples", samples}, {"status", status}};
    if (peak) result["peak"] = *peak;
    if (rms) result["rms"] = *rms;
    if (latest) result["latest"] = *latest;
    return result;
}

StatisticsReading StatisticsReading::from_json(const boost::json::object& value)
{
    return {value.at("samples").to_number<std::size_t>(), read_number(value, "peak"),
            read_number(value, "rms"), read_number(value, "latest"), std::string(value.at("status").as_string())};
}

void SignalStatistics::sample(double value)
{
    if (!std::isfinite(value)) {
        invalid_ = true;
        return;
    }
    ++count_;
    latest_ = value;
    const auto magnitude = std::abs(value);
    if (magnitude == 0) return;
    if (magnitude > peak_) {
        const auto ratio = peak_ / magnitude;
        sum_ = sum_ * ratio * ratio + 1;
        peak_ = magnitude;
    } else {
        const auto ratio = magnitude / peak_;
        sum_ += ratio * ratio;
    }
}

StatisticsReading SignalStatistics::reading() const
{
    if (invalid_) return {count_, {}, {}, {}, "Non-finite sample in the measurement window"};
    if (count_ == 0) return {0, {}, {}, {}, "No samples in the measurement window"};
    return {count_, peak_, peak_ * std::sqrt(std::min(1.0, sum_ / static_cast<double>(count_))), latest_, {}};
}

} // namespace s7
