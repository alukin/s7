// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <boost/json.hpp>
#include <cstddef>
#include <optional>
#include <string>

namespace s7 {

struct MeasurementWindow {
    double start = 0;
    std::optional<double> stop;

    [[nodiscard]] bool contains(double model_time) const;
    [[nodiscard]] static MeasurementWindow from_json(const boost::json::object& settings);
    [[nodiscard]] boost::json::object to_json() const;
    bool operator==(const MeasurementWindow&) const = default;
};

struct StatisticsReading {
    std::size_t samples = 0;
    std::optional<double> peak, rms, latest;
    std::string status;
    [[nodiscard]] boost::json::object to_json() const;
    [[nodiscard]] static StatisticsReading from_json(const boost::json::object& value);
};

// Receives consecutive model samples in the selected window. Scaled squares
// avoid overflowing or underflowing on signals with a large dynamic range.
class SignalStatistics {
public:
    void sample(double value);
    [[nodiscard]] StatisticsReading reading() const;

private:
    std::size_t count_ = 0;
    double peak_ = 0, sum_ = 0, latest_ = 0;
    bool invalid_ = false;
};

} // namespace s7
