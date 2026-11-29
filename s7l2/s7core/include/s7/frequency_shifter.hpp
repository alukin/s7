// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef S7CORE_INCLUDE_S7_FREQUENCY_SHIFTER_HPP
#define S7CORE_INCLUDE_S7_FREQUENCY_SHIFTER_HPP

// Complex frequency shifters (docs/FREQUENCY_SHIFTER.md):
//   y[n] = x[n] * exp(j (2 pi shift n / rate + phase))
// FrequencyShifter takes the shift as a parameter, ControlledFrequencyShifter
// as an F64 signal. Both follow the run's rate (doc/S7_Sample_Rate_Model.md
// section 8.2).
//
// The oscillator's phase is a 64-bit integer accumulator (direct digital
// synthesis): the frequency error is below rate / 2^65 and the phase never
// drifts. Each sample costs one complex multiply by a rotator, which is reset
// from the exact accumulator every kResync samples so rounding cannot build up.

#include "s7/element.hpp"
#include "s7/rate.hpp"
#include "s7/signal_types.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace s7 {
namespace frequency_shifting {

inline constexpr unsigned kResync = 1024;

// Phase increment per sample for `shift_hz` at `rate`, in units of 2^-64
// cycles (two's complement for negative shifts). Throws std::invalid_argument
// unless |shift| < rate / 2.
[[nodiscard]] inline std::uint64_t increment(const double shift_hz, const Rate& rate, const char* what)
{
    const long double hz = static_cast<long double>(rate.numerator) / static_cast<long double>(rate.denominator);
    if (!std::isfinite(shift_hz) || !(std::abs(static_cast<long double>(shift_hz)) < hz / 2)) {
        throw std::invalid_argument(std::string(what) + " = " + std::to_string(shift_hz) +
                                    " Hz must be finite and below half the rate (" + rate.to_string() + ") in magnitude.");
    }
    // shift / rate cycles per sample, exactly from the rational rate, in (-1/2, 1/2).
    const long double cycles = static_cast<long double>(shift_hz) * static_cast<long double>(rate.denominator) /
                               static_cast<long double>(rate.numerator);
    const long double scaled = std::ldexp(cycles, 64);
    const long double limit = std::ldexp(1.0L, 63) - 1;
    const auto steps = static_cast<std::int64_t>(std::llround(std::clamp(scaled, -limit, limit)));
    return static_cast<std::uint64_t>(steps);
}

// The accumulator value for an initial phase in radians.
[[nodiscard]] inline std::uint64_t phase_steps(const double radians)
{
    if (!std::isfinite(radians)) throw std::invalid_argument("phase must be finite.");
    long double cycles = std::fmod(static_cast<long double>(radians) / (2 * std::numbers::pi_v<long double>), 1.0L);
    if (cycles >= 0.5L) cycles -= 1;
    if (cycles < -0.5L) cycles += 1;
    const long double limit = std::ldexp(1.0L, 63) - 1;
    return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::llround(std::clamp(std::ldexp(cycles, 64), -limit, limit))));
}

// exp(j 2 pi steps / 2^64) in precision P.
template <typename P>
[[nodiscard]] std::complex<P> phasor(const std::uint64_t steps)
{
    const long double cycles = std::ldexp(static_cast<long double>(static_cast<std::int64_t>(steps)), -64);
    const long double angle = 2 * std::numbers::pi_v<long double> * cycles;
    return {static_cast<P>(std::cos(angle)), static_cast<P>(std::sin(angle))};
}

// The oscillator shared by both elements.
template <typename P>
class Oscillator {
public:
    void set_phase(const std::uint64_t steps)
    {
        phase_ = steps;
        resync();
    }
    void set_increment(const std::uint64_t steps)
    {
        increment_ = steps;
        step_ = phasor<P>(steps);
        resync();
    }
    [[nodiscard]] std::uint64_t phase() const { return phase_; }
    [[nodiscard]] std::uint64_t increment() const { return increment_; }
    // The current sample's phasor; then advance one sample.
    std::complex<P> next()
    {
        const auto current = rotator_;
        phase_ += increment_;  // modulo 2^64: exact
        if (++since_resync_ == kResync) {
            resync();
        } else {
            rotator_ *= step_;
        }
        return current;
    }

private:
    void resync()
    {
        rotator_ = phasor<P>(phase_);
        since_resync_ = 0;
    }
    std::uint64_t phase_{}, increment_{};
    std::complex<P> rotator_{1, 0}, step_{1, 0};
    unsigned since_resync_{};
};

template <SignalType Type>
using oscillator_precision_t = std::conditional_t<Type == SignalType::C128, long double, double>;

} // namespace frequency_shifting

/// FrequencyShifter: a fixed shift in Hz (parameter shift_hz) and an initial
/// phase in radians. Complex floating types.
template <SignalType Type>
class FrequencyShifterT final : public Element {
public:
    using value_type = signal_storage_t<Type>;
    using precision = frequency_shifting::oscillator_precision_t<Type>;

    FrequencyShifterT(double shift_hz, double phase) : Element("FrequencyShifter", true), shift_hz_(shift_hz), phase_(phase)
    {
        if (!std::isfinite(shift_hz)) throw std::invalid_argument("shift_hz must be finite.");
        static_cast<void>(frequency_shifting::phase_steps(phase));  // validates
        register_input(0, port_names::in, Type, nullptr);
        register_output(0, port_names::out, Type, &output_);
    }

    void adopt_rate(const Rate& rate) override
    {
        oscillator_.set_increment(frequency_shifting::increment(shift_hz_, rate, "shift_hz"));
        oscillator_.set_phase(frequency_shifting::phase_steps(phase_));
        identity_ = oscillator_.increment() == 0 && oscillator_.phase() == 0;
        configured_ = true;
    }

    void step() override
    {
        if (!configured_) throw std::logic_error("FrequencyShifter follows its domain's rate and has not adopted one.");
        const auto x = read_input<value_type>(0);
        if (identity_) {
            output_ = x;
            return;
        }
        const auto r = oscillator_.next();
        using C = std::complex<precision>;
        const C product = C(static_cast<precision>(x.real()), static_cast<precision>(x.imag())) * r;
        output_ = value_type(static_cast<typename value_type::value_type>(product.real()),
                             static_cast<typename value_type::value_type>(product.imag()));
    }

private:
    double shift_hz_, phase_;
    frequency_shifting::Oscillator<precision> oscillator_;
    bool configured_{}, identity_{};
    value_type output_{};
};

/// ControlledFrequencyShifter: the shift in Hz is an F64 input read every
/// step; the phase stays continuous when it changes. A shift not below half
/// the rate faults the step.
template <SignalType Type>
class ControlledFrequencyShifterT final : public Element {
public:
    using value_type = signal_storage_t<Type>;
    using precision = frequency_shifting::oscillator_precision_t<Type>;

    explicit ControlledFrequencyShifterT(double phase) : Element("ControlledFrequencyShifter", true), phase_(phase)
    {
        static_cast<void>(frequency_shifting::phase_steps(phase));  // validates
        register_input(0, port_names::in, Type, nullptr);
        register_input(1, "shift_hz", SignalType::F64, nullptr);
        register_output(0, port_names::out, Type, &output_);
    }

    void adopt_rate(const Rate& rate) override
    {
        rate_ = rate;
        oscillator_.set_increment(0);
        oscillator_.set_phase(frequency_shifting::phase_steps(phase_));
        shift_ = std::numeric_limits<double>::quiet_NaN();
        configured_ = true;
    }

    void step() override
    {
        if (!configured_) throw std::logic_error("ControlledFrequencyShifter follows its domain's rate and has not adopted one.");
        const double shift = read_input<double>(1);
        if (shift != shift_) {
            try {
                oscillator_.set_increment(frequency_shifting::increment(shift, rate_, "ControlledFrequencyShifter shift_hz"));
            } catch (const std::invalid_argument& error) {
                throw std::domain_error(error.what());
            }
            shift_ = shift;
        }
        const auto x = read_input<value_type>(0);
        const auto r = oscillator_.next();
        using C = std::complex<precision>;
        const C product = C(static_cast<precision>(x.real()), static_cast<precision>(x.imag())) * r;
        output_ = value_type(static_cast<typename value_type::value_type>(product.real()),
                             static_cast<typename value_type::value_type>(product.imag()));
    }

private:
    double phase_;
    Rate rate_{Rate::from_hz(1)};
    double shift_{std::numeric_limits<double>::quiet_NaN()};
    frequency_shifting::Oscillator<precision> oscillator_;
    bool configured_{};
    value_type output_{};
};

} // namespace s7

#endif // S7CORE_INCLUDE_S7_FREQUENCY_SHIFTER_HPP
