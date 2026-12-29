// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef S7CORE_INCLUDE_S7_SOURCES_HPP
#define S7CORE_INCLUDE_S7_SOURCES_HPP

#include "s7/element.hpp"
#include "s7/float_types.hpp"
#include "s7/grid_scan.hpp"

#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <cstdint>
#include <stdexcept>
#include <type_traits>

namespace s7 {
namespace detail {
template <typename V> void require_source_finite(V value) {
    if (value - value != V(0)) throw std::invalid_argument("Source parameters must be finite.");
}
inline void require_source_rate(double rate) {
    if (!std::isfinite(rate) || rate <= 0) throw std::invalid_argument("Source sample_rate_hz must be finite and positive.");
    (void)Rate::from_hz(rate);
}

// Keep carrier timing accurate even for F16 outputs. F128 retains its precision.
template <SignalType T>
using source_phase_t = std::conditional_t<T == SignalType::F128, signal_storage_t<T>, double>;

template <typename P> P source_phase(P phase) {
    require_source_finite(phase);
    phase = math::fmod(phase, P(1));
    return phase < P(0) ? phase + P(1) : phase;
}

template <typename P> P ramp_sample(P phase, P rise) {
    if (rise == P(0)) return P(1) - P(2) * phase;
    if (rise == P(1)) return P(2) * phase - P(1);
    return phase < rise ? P(2) * phase / rise - P(1) : P(1) - P(2) * (phase - rise) / (P(1) - rise);
}
}

// Rate handling shared by the sources: a source given a sample rate is a pin;
// one without follows its domain's rate and configures itself in adopt_rate.
class SourceRate {
public:
    explicit SourceRate(const std::optional<double> sample_rate_hz) : follows_(!sample_rate_hz)
    {
        if (sample_rate_hz) {
            detail::require_source_rate(*sample_rate_hz);
            rate_ = Rate::from_hz(*sample_rate_hz);
            hz_ = *sample_rate_hz;
        }
    }
    [[nodiscard]] std::optional<Rate> declared() const { return follows_ ? std::nullopt : rate_; }
    [[nodiscard]] bool follows() const { return follows_; }
    // The pinned rate, or the adopted one; valid once configured.
    [[nodiscard]] double hz() const { return hz_; }
    template <typename P>
    [[nodiscard]] P hz_as() const
    {
        if constexpr (std::is_same_v<P, float128_t>) {
            return P(rate_->numerator) / P(rate_->denominator);
        } else {
            return P(hz());
        }
    }
    [[nodiscard]] const Rate& rate() const { return *rate_; }
    // True when this source follows and so must reconfigure for `rate`.
    bool adopt(const Rate& rate)
    {
        if (!follows_) return false;
        rate_ = rate;
        hz_ = rate.to_hz();
        return true;
    }
    void require_configured(const std::string_view element) const
    {
        if (!rate_) throw std::logic_error(std::string(element) + " follows its domain's rate and has not adopted one.");
    }

private:
    bool follows_;
    std::optional<Rate> rate_;
    double hz_{};
};

/// Triangle and sawtooth source. Phase is in cycles; amplitude is half the
/// peak-to-peak range. rise_fraction=0/1 gives falling/rising sawtooth.
template <SignalType Type>
class TriangleGeneratorT final : public Element {
public:
    using V = signal_storage_t<Type>;
    using P = detail::source_phase_t<Type>;
    TriangleGeneratorT(V amplitude = V(1), V offset = V(0), V frequency_hz = V(1),
                       std::optional<double> sample_rate_hz = 1000.0, P phase = P(0), P rise_fraction = P(0.5))
        : Element("TriangleGenerator", true), amplitude_(amplitude), offset_(offset), frequency_(frequency_hz),
          rate_(sample_rate_hz), phase_(detail::source_phase(P(phase))), rise_(rise_fraction)
    {
        detail::require_source_finite(amplitude); detail::require_source_finite(offset);
        detail::require_source_finite(frequency_hz);
        if (!math::isfinite(rise_fraction) || rise_fraction < 0 || rise_fraction > 1)
            throw std::invalid_argument("TriangleGenerator rise_fraction must be in [0,1].");
        if (!rate_.follows()) configure();
        register_output(0, port_names::out, Type, &output_);
    }
    void step() override {
        rate_.require_configured("TriangleGenerator");
        output_ = offset_ + amplitude_ * V(detail::ramp_sample(phase_, rise_));
        phase_ = detail::source_phase(phase_ + increment_);
    }
    [[nodiscard]] std::optional<Rate> declared_rate() const override { return rate_.declared(); }
    void adopt_rate(const Rate& rate) override { if (rate_.adopt(rate)) configure(); }
private:
    void configure() { increment_ = detail::source_phase(P(frequency_) / rate_.hz_as<P>()); }
    V amplitude_, offset_, frequency_, output_{};
    SourceRate rate_;
    P phase_, rise_, increment_{};
};

/// Periodic rectangular source; phase in cycles, high while phase < duty.
template <SignalType Type>
class PulseGeneratorT final : public Element {
public:
    using V = signal_storage_t<Type>;
    using P = detail::source_phase_t<Type>;
    PulseGeneratorT(V low = V(0), V high = V(1), V frequency_hz = V(1),
                    std::optional<double> sample_rate_hz = 1000.0, P duty = P(0.5), P phase = P(0))
        : Element("PulseGenerator", true), low_(low), high_(high), frequency_(frequency_hz), rate_(sample_rate_hz),
          phase_(detail::source_phase(P(phase))), duty_(duty)
    {
        detail::require_source_finite(low); detail::require_source_finite(high);
        detail::require_source_finite(frequency_hz);
        if (!math::isfinite(duty) || duty < 0 || duty > 1)
            throw std::invalid_argument("PulseGenerator duty must be in [0,1].");
        if (!rate_.follows()) configure();
        register_output(0, port_names::out, Type, &output_);
    }
    void step() override {
        rate_.require_configured("PulseGenerator");
        output_ = phase_ < duty_ ? high_ : low_;
        phase_ = detail::source_phase(phase_ + increment_);
    }
    [[nodiscard]] std::optional<Rate> declared_rate() const override { return rate_.declared(); }
    void adopt_rate(const Rate& rate) override { if (rate_.adopt(rate)) configure(); }
private:
    void configure() { increment_ = detail::source_phase(P(frequency_) / rate_.hz_as<P>()); }
    V low_, high_, frequency_, output_{};
    SourceRate rate_;
    P phase_, duty_, increment_{};
};

/// One sample with height area / dt, start_time seconds after the start
/// (a whole number of samples).
template <SignalType Type>
class ImpulseGeneratorT final : public Element, public SampleGridTiming {
public:
    using V = signal_storage_t<Type>;
    using P = detail::source_phase_t<Type>;
    ImpulseGeneratorT(V area = V(1), std::optional<double> sample_rate_hz = 1000.0, double start_time = 0)
        : Element("ImpulseGenerator", true), area_(area), rate_(sample_rate_hz), start_time_(start_time)
    {
        detail::require_source_finite(area);
        if (!rate_.follows()) configure();
        register_output(0, port_names::out, Type, &output_);
    }
    void step() override {
        rate_.require_configured("ImpulseGenerator");
        output_ = V(0);
        if (remaining_) --remaining_;
        else if (!fired_) { output_ = height_; fired_ = true; }
    }
    [[nodiscard]] std::optional<Rate> declared_rate() const override { return rate_.declared(); }
    void adopt_rate(const Rate& rate) override { if (rate_.adopt(rate)) configure(); }
    void adopt_rate_adjusting_timing(const Rate& rate, std::optional<TimingAdjustment>& adjustment) override {
        if (rate_.adopt(rate)) configure(&adjustment);
    }
private:
    void configure(std::optional<TimingAdjustment>* adjustment = nullptr) {
        remaining_ = detail::duration_samples(rate_.rate(), start_time_, "start_time", adjustment);
        height_ = V(P(area_) * rate_.hz_as<P>());
        detail::require_source_finite(height_);
    }
    V area_;
    SourceRate rate_;
    double start_time_;
    std::uint64_t remaining_{};
    bool fired_{};
    V height_{}, output_{};
};

/// Sigma/step source: initial before start_time seconds (a whole number of
/// samples), final from then on.
template <SignalType Type>
class StepGeneratorT final : public Element, public SampleGridTiming {
public:
    using V = signal_storage_t<Type>;
    StepGeneratorT(V initial = V(0), V final = V(1), std::optional<double> sample_rate_hz = 1000.0,
                   double start_time = 0)
        : Element("StepGenerator", true), initial_(initial), final_(final), rate_(sample_rate_hz), start_time_(start_time)
    {
        detail::require_source_finite(initial); detail::require_source_finite(final);
        if (!rate_.follows()) configure();
        register_output(0, port_names::out, Type, &output_);
    }
    void step() override {
        rate_.require_configured("StepGenerator");
        output_ = remaining_ ? initial_ : final_;
        if (remaining_) --remaining_;
    }
    [[nodiscard]] std::optional<Rate> declared_rate() const override { return rate_.declared(); }
    void adopt_rate(const Rate& rate) override { if (rate_.adopt(rate)) configure(); }
    void adopt_rate_adjusting_timing(const Rate& rate, std::optional<TimingAdjustment>& adjustment) override {
        if (rate_.adopt(rate)) configure(&adjustment);
    }
private:
    void configure(std::optional<TimingAdjustment>* adjustment = nullptr) {
        remaining_ = detail::duration_samples(rate_.rate(), start_time_, "start_time", adjustment);
    }
    V initial_, final_, output_{};
    SourceRate rate_;
    double start_time_;
    std::uint64_t remaining_{};
};

/// Sine VCO with frequency = base_hz + sensitivity_hz_per_volt * input.
/// Phase is in radians. Sample n emits its current phase, then advances by f[n]/fs.
template <SignalType Type>
class ControlledOscillatorT final : public Element {
public:
    using V = signal_storage_t<Type>;
    using P = detail::source_phase_t<Type>;
    ControlledOscillatorT(V amplitude = V(1), V offset = V(0), std::optional<double> sample_rate_hz = 1000.0,
                          V phase = V(0), V base_hz = V(0), V sensitivity_hz_per_volt = V(1))
        : Element("ControlledOscillator", true), amplitude_(amplitude), offset_(offset), rate_(sample_rate_hz),
          base_hz_(base_hz), sensitivity_(sensitivity_hz_per_volt)
    {
        detail::require_source_finite(amplitude); detail::require_source_finite(offset);
        detail::require_source_finite(base_hz); detail::require_source_finite(sensitivity_hz_per_volt);
        phase_ = detail::source_phase(P(phase) / (P(2)*math::pi_v<P>));
        register_input(0, "frequency_hz", Type, nullptr);
        register_output(0, port_names::out, Type, &output_);
    }
    void step() override {
        rate_.require_configured("ControlledOscillator");
        const P frequency = base_hz_ + sensitivity_ * P(read_input<V>(0));
        if (frequency - frequency != P(0)) throw std::domain_error("ControlledOscillator requires a finite frequency.");
        output_ = offset_ + amplitude_ * V(math::sin(P(2)*math::pi_v<P>*phase_));
        phase_ = detail::source_phase(phase_ + detail::source_phase(frequency / rate_.hz_as<P>()));
    }
    [[nodiscard]] std::optional<Rate> declared_rate() const override { return rate_.declared(); }
    void adopt_rate(const Rate& rate) override { rate_.adopt(rate); }
private:
    V amplitude_, offset_, output_{};
    SourceRate rate_;
    P phase_{};
    P base_hz_, sensitivity_;
};

/// Sampled waveform sweep: frequency[n] runs from start_hz to end_hz over
/// sweep_time seconds (a positive whole number of samples). Phase follows the
/// same recurrence as the VCO.
enum class ChirpSweep { Linear, Logarithmic };
enum class SweepWaveform { Sine, Pulse, Ramp };
template <SignalType Type>
class ChirpGeneratorT final : public Element, public SampleGridTiming {
public:
    using V = signal_storage_t<Type>;
    using P = detail::source_phase_t<Type>;
    ChirpGeneratorT(V start_hz = V(1), V end_hz = V(100), double sweep_time = 1.0,
                    std::optional<double> sample_rate_hz = 1000.0, V amplitude = V(1), V offset = V(0),
                    V phase = V(0), ChirpSweep sweep = ChirpSweep::Linear, bool repeat = false,
                    SweepWaveform waveform = SweepWaveform::Sine, P duty = P(0.5), P rise_fraction = P(0.5))
        : Element("ChirpGenerator", true), start_(start_hz), end_(end_hz), sweep_time_(sweep_time),
          rate_(sample_rate_hz), amplitude_(amplitude), offset_(offset), sweep_(sweep), repeat_(repeat),
          waveform_(waveform), duty_(duty), rise_(rise_fraction)
    {
        detail::require_source_finite(start_hz); detail::require_source_finite(end_hz);
        detail::require_source_finite(amplitude); detail::require_source_finite(offset);
        if (!math::isfinite(duty) || duty < 0 || duty > 1)
            throw std::invalid_argument("ChirpGenerator duty must be in [0,1].");
        if (!math::isfinite(rise_fraction) || rise_fraction < 0 || rise_fraction > 1)
            throw std::invalid_argument("ChirpGenerator rise_fraction must be in [0,1].");
        phase_ = detail::source_phase(P(phase)/(P(2)*math::pi_v<P>));
        if (sweep_ == ChirpSweep::Logarithmic) {
            if (start_ <= P(0) || end_ <= P(0))
                throw std::invalid_argument("Logarithmic chirp frequencies must be positive.");
            log_ratio_ = math::log(end_) - math::log(start_);
        }
        if (!rate_.follows()) configure();
        register_output(0, port_names::out, Type, &output_);
    }
    void step() override {
        rate_.require_configured("ChirpGenerator");
        const P fraction = P(sample_)/P(count_);
        const P frequency = sample_ == count_ ? end_ : sweep_ == ChirpSweep::Linear ?
            (P(1)-fraction)*start_ + fraction*end_ : math::exp(math::log(start_) + fraction*log_ratio_);
        output_ = offset_ + amplitude_ * V(waveform_sample());
        phase_ = detail::source_phase(phase_ + detail::source_phase(frequency / rate_.hz_as<P>()));
        if (sample_ < count_) ++sample_;
        if (repeat_ && sample_ == count_) sample_ = 0;
    }
    [[nodiscard]] std::optional<Rate> declared_rate() const override { return rate_.declared(); }
    void adopt_rate(const Rate& rate) override { if (rate_.adopt(rate)) configure(); }
    void adopt_rate_adjusting_timing(const Rate& rate, std::optional<TimingAdjustment>& adjustment) override {
        if (rate_.adopt(rate)) configure(&adjustment);
    }
private:
    P waveform_sample() const {
        switch (waveform_) {
        case SweepWaveform::Sine: return math::sin(P(2) * math::pi_v<P> * phase_);
        case SweepWaveform::Pulse: return phase_ < duty_ ? P(1) : P(-1);
        case SweepWaveform::Ramp: return detail::ramp_sample(phase_, rise_);
        }
        throw std::logic_error("ChirpGenerator has an invalid waveform.");
    }
    void configure(std::optional<TimingAdjustment>* adjustment = nullptr) {
        count_ = detail::duration_samples(rate_.rate(), sweep_time_, "sweep_time", adjustment, 1);
        if (!count_) throw std::invalid_argument("ChirpGenerator sweep_time must be at least one sample.");
    }
    P start_, end_, phase_{}, log_ratio_{};
    double sweep_time_;
    std::uint64_t count_{}, sample_{};
    SourceRate rate_;
    V amplitude_, offset_, output_{};
    ChirpSweep sweep_;
    bool repeat_;
    SweepWaveform waveform_;
    P duty_, rise_;
};

/// Maximal-length PRBS7 / PRBS15, left-shifting Fibonacci LFSR. The
/// most-significant bit selects high/low before shifting; no random seed.
/// Each bit lasts bit_time seconds (a positive whole number of samples).
template <SignalType Type>
class PrbsGeneratorT final : public Element, public SampleGridTiming {
public:
    using V = signal_storage_t<Type>;
    PrbsGeneratorT(unsigned order = 7, std::uint32_t seed = 1, double bit_time = 0.001,
                   std::optional<double> sample_rate_hz = 1000.0, V low = V(-1), V high = V(1))
        : Element("PRBSGenerator", true), order_(order), state_(seed), bit_time_(bit_time),
          rate_(sample_rate_hz), low_(low), high_(high)
    {
        detail::require_source_finite(low); detail::require_source_finite(high);
        if (order_ != 7 && order_ != 15) throw std::invalid_argument("PRBSGenerator order must be 7 or 15.");
        mask_ = (std::uint32_t(1)<<order_)-1;
        if (!seed || seed > mask_) throw std::invalid_argument("PRBSGenerator seed must be nonzero and fit its order.");
        if (!rate_.follows()) configure();
        register_output(0, port_names::out, Type, &output_);
    }
    void step() override {
        rate_.require_configured("PRBSGenerator");
        output_ = state_ & (std::uint32_t(1)<<(order_-1)) ? high_ : low_;
        if (++sample_ == bit_samples_) {
            const auto feedback = ((state_>>(order_-1)) ^ (state_>>(order_-2))) & 1u;
            state_ = ((state_<<1) | feedback) & mask_;
            sample_ = 0;
        }
    }
    [[nodiscard]] std::optional<Rate> declared_rate() const override { return rate_.declared(); }
    void adopt_rate(const Rate& rate) override { if (rate_.adopt(rate)) configure(); }
    void adopt_rate_adjusting_timing(const Rate& rate, std::optional<TimingAdjustment>& adjustment) override {
        if (rate_.adopt(rate)) configure(&adjustment);
    }
private:
    void configure(std::optional<TimingAdjustment>* adjustment = nullptr) {
        bit_samples_ = detail::duration_samples(rate_.rate(), bit_time_, "bit_time", adjustment, 1);
        if (!bit_samples_) throw std::invalid_argument("PRBSGenerator bit_time must be at least one sample.");
    }
    unsigned order_;
    std::uint32_t state_, mask_{};
    double bit_time_;
    std::uint64_t bit_samples_{}, sample_{};
    SourceRate rate_;
    V low_, high_, output_{};
};

using ChirpGenerator = ChirpGeneratorT<SignalType::F64>;
using PRBSGenerator = PrbsGeneratorT<SignalType::F64>;

using TriangleGenerator = TriangleGeneratorT<SignalType::F64>;
using PulseGenerator = PulseGeneratorT<SignalType::F64>;
using ImpulseGenerator = ImpulseGeneratorT<SignalType::F64>;
using StepGenerator = StepGeneratorT<SignalType::F64>;
using ControlledOscillator = ControlledOscillatorT<SignalType::F64>;

} // namespace s7
#endif
