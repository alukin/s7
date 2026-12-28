// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <boost/json.hpp>
#include <s7/rate.hpp>
#include <string>
#include <vector>

namespace s7 {

struct SweepAxis {
    std::string element;
    std::string parameter;
    // A JSON array of explicit settings or an object with start, stop and step.
    boost::json::value selection;

    [[nodiscard]] std::string address() const { return element + ':' + parameter; }
    [[nodiscard]] boost::json::object to_json() const;
    [[nodiscard]] static SweepAxis from_json(const boost::json::value& value);
    [[nodiscard]] boost::json::array values() const;
};

// Explicit rates, or an inclusive bounded range with either a step in Hz
// or a dimensionless factor. Fractions can be written as "30000/1001".
[[nodiscard]] std::vector<Rate> sweep_rates(const boost::json::value& selection);

} // namespace s7
