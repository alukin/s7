// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "s7/element.hpp"
#include <array>
#include <cstdint>
#include <stdexcept>

namespace s7 {
// Finite row-major coordinate scan. The coordinates use the selected width.
// The four fixed F64 fields represent bounded integers exactly. X advances
// fastest. One cell is emitted
// per logical evaluation, independently of wall time or the model sample rate.
// After the last cell, coordinates/identity hold and active becomes zero.
template <SignalType Type>
class GridScanT final : public Element {
    static_assert(Type == SignalType::F64 || Type == SignalType::F128);
    using Real = signal_storage_t<Type>;
  public:
    GridScanT(Real x_min = -2, Real x_max = 2, Real y_min = -2, Real y_max = 2,
              std::int64_t columns = 129, std::int64_t rows = 129)
        : Element("GridScan", true), x_min_(x_min), x_max_(x_max), y_min_(y_min), y_max_(y_max) {
        if (columns < 2 || columns > 513 || rows < 2 || rows > 513)
            throw std::invalid_argument("GridScan rows and columns must be in [2, 513].");
        if (!(x_min < x_max) || !(y_min < y_max) || !math::isfinite(x_max - x_min) || !math::isfinite(y_max - y_min))
            throw std::invalid_argument(
                "GridScan requires finite increasing coordinate bounds and finite spans.");
        columns_ = static_cast<std::uint64_t>(columns);
        rows_ = static_cast<std::uint64_t>(rows);
        coordinates_ = {x_min, y_min};
        fields_ = {0, double(columns), double(rows), 0};
        register_output(0, "x", Type, &coordinates_[0]);
        register_output(1, "y", Type, &coordinates_[1]);
        constexpr std::array names{"index", "columns", "rows", "active"};
        for (std::size_t i = 0; i < names.size(); ++i)
            register_output(i + 2, names[i], SignalType::F64, &fields_[i]);
    }
    void step() override {
        if (next_ == columns_ * rows_) {
            fields_[3] = 0;
            return;
        }
        const auto column = next_ % columns_, row = next_ / columns_;
        // Explicit endpoints avoid rounding residue at the declared boundary.
        coordinates_[0] = column == columns_ - 1
                         ? x_max_
                         : x_min_ + (x_max_ - x_min_) * (Real(column) / Real(columns_ - 1));
        coordinates_[1] =
            row == rows_ - 1 ? y_max_ : y_min_ + (y_max_ - y_min_) * (Real(row) / Real(rows_ - 1));
        fields_[0] = double(next_++);
        fields_[3] = 1;
    }

  private:
    Real x_min_, x_max_, y_min_, y_max_;
    std::uint64_t columns_{}, rows_{}, next_{};
    std::array<Real, 2> coordinates_{};
    std::array<double, 4> fields_{};
};
using GridScan = GridScanT<SignalType::F64>;
} // namespace s7
