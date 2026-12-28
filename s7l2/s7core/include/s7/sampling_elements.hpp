// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef S7CORE_INCLUDE_S7_SAMPLING_ELEMENTS_HPP
#define S7CORE_INCLUDE_S7_SAMPLING_ELEMENTS_HPP

// Amplitude quantization and sample-and-hold: the two halves of an ideal
// converter, as explicit graph elements (docs/SAMPLING_ELEMENTS.md).

#include "s7/element.hpp"
#include "s7/float_types.hpp"

#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace s7 {

enum class QuantizerCharacteristic { MidTread, MidRise };

/// Uniform quantizer (S. Spors, "Digital Signal Processing – Lecture notes",
/// Quantization: linear uniform characteristic; MATLAB uencode / ITU-T G.701):
///   mid-tread: k = floor(x/Δ + 1/2), y = kΔ        (a level at zero; halves round up);
///   mid-rise:  k = floor(x/Δ),       y = (k + 1/2)Δ (no level at zero).
/// A step Δ (unbounded levels; it takes precedence), or an ideal `bits`-bit converter over
/// [-full_scale, full_scale] like uencode(x, bits, full_scale, 'signed'):
/// Δ = 2·full_scale / 2^bits and k is clamped to [-2^(bits-1), 2^(bits-1)-1]
/// (saturation). Stateless, direct feedthrough; a non-finite input is an
/// execution error.
template <SignalType Type> class QuantizerT final : public Element {
public:
    using V = signal_storage_t<Type>;
    using Parameter = std::conditional_t<Type == SignalType::F128, V, double>;

    QuantizerT(const std::optional<Parameter> step, const std::optional<int> bits, const Parameter full_scale,
               const QuantizerCharacteristic characteristic)
        : Element("Quantizer"), characteristic_(characteristic)
    {
        if (!step && !bits) throw std::invalid_argument("Quantizer needs 'step' or 'bits'.");
        if (step) {
            if (!(math::isfinite(*step) && *step > 0)) throw std::invalid_argument("Quantizer step must be finite and positive.");
            step_ = V(*step);
        } else {
            if (*bits < 1 || *bits > 32) throw std::invalid_argument("Quantizer bits must be 1 to 32.");
            if (!(math::isfinite(full_scale) && full_scale > 0)) throw std::invalid_argument("Quantizer full_scale must be finite and positive.");
            if constexpr (Type == SignalType::F128) step_ = math::ldexp(full_scale, 1 - *bits);
            else step_ = V(2 * full_scale / math::ldexp(1.0, *bits));
            lowest_ = -math::ldexp(V(1), *bits - 1);
            highest_ = math::ldexp(V(1), *bits - 1) - V(1);
            bounded_ = true;
        }
        if (!(step_ > V(0)) || !math::isfinite(step_)) throw std::invalid_argument("Quantizer step is not representable in its type.");
        register_input(0, port_names::in, Type, nullptr);
        register_output(0, port_names::out, Type, &output_);
    }

    void step() override
    {
        const V value = read_input<V>(0);
        if (!math::isfinite(value)) throw std::domain_error("Quantizer input must be finite.");
        const V scaled = value / step_;
        const bool mid_tread = characteristic_ == QuantizerCharacteristic::MidTread;
        V index = [&] {
            if constexpr (Type == SignalType::F128) {
                // Adding half a unit to an already integral, large index can
                // round it up before floor() sees it.
                const V integer = math::floor(scaled);
                return mid_tread && math::isfinite(scaled) && scaled - integer >= V(0.5) ? integer + V(1) : integer;
            } else {
                return math::floor(mid_tread ? scaled + V(0.5) : scaled);
            }
        }();
        if (bounded_) index = index < lowest_ ? lowest_ : (index > highest_ ? highest_ : index);
        output_ = mid_tread ? index * step_ : (index + V(0.5)) * step_;
    }

    [[nodiscard]] V quantization_step() const { return step_; }

private:
    QuantizerCharacteristic characteristic_;
    V step_{};
    V lowest_{}, highest_{};
    bool bounded_{};
    V output_{};
};

enum class SampleHoldMode { RisingEdge, Track };

/// Sample-and-hold. The trigger is high when it is above `threshold`.
///   rising_edge: the output takes the input at a step where the trigger goes
///                from low to high (low before the first step), and holds it;
///   track:       the output follows the input while the trigger is high and
///                holds the last tracked value while it is low.
/// The output starts at `initial_value`. Direct feedthrough: a sample taken at
/// step n is visible at step n. The held value and the previous trigger level
/// are private state.
template <SignalType Type> class SampleHoldT final : public Element {
public:
    using V = signal_storage_t<Type>;

    SampleHoldT(const SampleHoldMode mode, const V threshold, const V initial_value)
        : Element("SampleHold", true), mode_(mode), threshold_(threshold), output_(initial_value)
    {
        if (!math::isfinite(threshold) || !math::isfinite(initial_value)) {
            throw std::invalid_argument("SampleHold threshold and initial_value must be finite.");
        }
        register_input(0, port_names::in, Type, nullptr);
        register_input(1, "trigger", Type, nullptr);
        register_output(0, port_names::out, Type, &output_);
    }

    void step() override
    {
        const V trigger = read_input<V>(1);
        if (!math::isfinite(trigger)) throw std::domain_error("SampleHold trigger must be finite.");
        const bool high = trigger > threshold_;
        const bool take = mode_ == SampleHoldMode::Track ? high : (high && !was_high_);
        if (take) output_ = read_input<V>(0);
        was_high_ = high;
    }

private:
    SampleHoldMode mode_;
    V threshold_;
    bool was_high_{};
    V output_;
};

} // namespace s7

#endif // S7CORE_INCLUDE_S7_SAMPLING_ELEMENTS_HPP
