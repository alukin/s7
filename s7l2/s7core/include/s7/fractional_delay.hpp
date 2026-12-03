// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "s7/element.hpp"
#include <vector>

namespace s7 {

// The control is in samples of the local rate domain. At delay zero the
// current input contributes directly, so an external feedback path needs memory.
class FractionalDelay final : public Element {
public:
    explicit FractionalDelay(std::size_t max_samples, double initial_value = 0)
        : Element("FractionalDelay", true)
    {
        if (max_samples == 0 || max_samples > 16777216)
            throw std::invalid_argument("FractionalDelay max_samples must be between 1 and 16777216");
        history_.assign(max_samples + 1, initial_value);
        register_input(0, "in", SignalType::F64, nullptr);
        register_input(1, "delay", SignalType::F64, nullptr);
        register_output(0, "out", SignalType::F64, &output_);
    }

    void step() override {
        advanced_ = false;
        const double delay = read_input<double>(1);
        const auto size = history_.size();
        if (!(delay >= 0 && delay <= static_cast<double>(size - 1)))
            throw std::domain_error("FractionalDelay delay must be within [0, max_samples]");
        const auto whole = static_cast<std::size_t>(delay);
        const double fraction = delay - static_cast<double>(whole);
        history_[next_] = read_input<double>(0);
        const auto recent = next_ >= whole ? next_ - whole : next_ + size - whole;
        output_ = history_[recent];
        if (fraction != 0) {
            const auto older = recent == 0 ? size - 1 : recent - 1;
            output_ = (1 - fraction) * output_ + fraction * history_[older];
        }
        if (++next_ == size) next_ = 0;
        advanced_ = true;
    }

    void on_step_repeats() noexcept override {
        // The slot to be overwritten is one sample older than the oldest tap.
        if (advanced_) next_ = next_ == 0 ? history_.size() - 1 : next_ - 1;
        advanced_ = false;
    }

private:
    std::vector<double> history_;
    std::size_t next_{};
    bool advanced_{};
    double output_{};
};
}
