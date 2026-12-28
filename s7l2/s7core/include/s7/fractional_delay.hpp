// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "s7/element.hpp"
#include <vector>

namespace s7 {

// The control is in samples of the local rate domain. At delay zero the
// current input contributes directly, so an external feedback path needs memory.
template <SignalType Type>
class FractionalDelayT final : public Element {
    static_assert(Type == SignalType::F64 || Type == SignalType::F128 || Type == SignalType::C128);
    using Value = signal_storage_t<Type>;
    static constexpr auto delay_type = component_signal_type(Type);
    using Real = signal_storage_t<delay_type>;
public:
    explicit FractionalDelayT(std::size_t max_samples, Value initial_value = {})
        : Element("FractionalDelay", true)
    {
        if (max_samples == 0 || max_samples > 16777216)
            throw std::invalid_argument("FractionalDelay max_samples must be between 1 and 16777216");
        history_.assign(max_samples + 1, initial_value);
        register_input(0, "in", Type, nullptr);
        register_input(1, "delay", delay_type, nullptr);
        register_output(0, "out", Type, &output_);
    }

    void step() override {
        advanced_ = false;
        const Real delay = read_input<Real>(1);
        const auto size = history_.size();
        if (!(delay >= 0 && delay <= static_cast<Real>(size - 1)))
            throw std::domain_error("FractionalDelay delay must be within [0, max_samples]");
        const auto whole = static_cast<std::size_t>(delay);
        const Real fraction = delay - static_cast<Real>(whole);
        history_[next_] = read_input<Value>(0);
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
    std::vector<Value> history_;
    std::size_t next_{};
    bool advanced_{};
    Value output_{};
};
using FractionalDelay = FractionalDelayT<SignalType::F64>;
}
