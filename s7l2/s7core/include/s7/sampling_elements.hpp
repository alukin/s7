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

    QuantizerT(const std::optional<double> step, const std::optional<int> bits, const double full_scale,
               const QuantizerCharacteristic characteristic)
        : Element("Quantizer"), characteristic_(characteristic)
    {
        if (!step && !bits) throw std::invalid_argument("Quantizer needs 'step' or 'bits'.");
        if (step) {
            if (!(std::isfinite(*step) && *step > 0)) throw std::invalid_argument("Quantizer step must be finite and positive.");
            step_ = V(*step);
        } else {
            if (*bits < 1 || *bits > 32) throw std::invalid_argument("Quantizer bits must be 1 to 32.");
            if (!(std::isfinite(full_scale) && full_scale > 0)) throw std::invalid_argument("Quantizer full_scale must be finite and positive.");
            step_ = V(2 * full_scale / std::ldexp(1.0, *bits));
            lowest_ = -std::ldexp(V(1), *bits - 1);
            highest_ = std::ldexp(V(1), *bits - 1) - V(1);
            bounded_ = true;
        }
        if (!(step_ > V(0)) || !std::isfinite(step_)) throw std::invalid_argument("Quantizer step is not representable in its type.");
        register_input(0, port_names::in, Type, nullptr);
        register_output(0, port_names::out, Type, &output_);
    }

    void step() override
    {
        const V value = read_input<V>(0);
        if (!std::isfinite(value)) throw std::domain_error("Quantizer input must be finite.");
        const V scaled = value / step_;
        V index = characteristic_ == QuantizerCharacteristic::MidTread ? std::floor(scaled + V(0.5)) : std::floor(scaled);
        if (bounded_) index = index < lowest_ ? lowest_ : (index > highest_ ? highest_ : index);
        output_ = characteristic_ == QuantizerCharacteristic::MidTread ? index * step_ : (index + V(0.5)) * step_;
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
        if (!std::isfinite(threshold) || !std::isfinite(initial_value)) {
            throw std::invalid_argument("SampleHold threshold and initial_value must be finite.");
        }
        register_input(0, port_names::in, Type, nullptr);
        register_input(1, "trigger", Type, nullptr);
        register_output(0, port_names::out, Type, &output_);
    }

    void step() override
    {
        const V trigger = read_input<V>(1);
        if (!std::isfinite(trigger)) throw std::domain_error("SampleHold trigger must be finite.");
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
