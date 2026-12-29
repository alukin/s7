// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <s7/core.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using Wide = s7::float128_t;

enum class Plant { RC, RLC };
enum class Method { Euler, EulerSubsteps, Trapezoid, Gauss, RK4 };
constexpr std::array rates{32, 64, 128, 256, 512, 1024};
constexpr std::array methods{Method::Euler, Method::EulerSubsteps, Method::Trapezoid, Method::Gauss, Method::RK4};
constexpr double rise_seconds = 0.25;
constexpr double fall_seconds = 1.25;
constexpr int horizon_seconds = 2;

template <typename T>
struct State {
    T value{};
    T velocity{};
};

void require(bool condition, const std::string& message)
{
    if (!condition) throw std::runtime_error(message);
}

std::string_view name(Method method)
{
    switch (method) {
        case Method::Euler: return "Euler";
        case Method::EulerSubsteps: return "Euler-4";
        case Method::Trapezoid: return "Trapezoid";
        case Method::Gauss: return "Gauss";
        case Method::RK4: return "RK4";
    }
    throw std::logic_error("Unknown integration method");
}

template <s7::SignalType Type>
s7::Schema graph(Plant plant, Method method, int rate, double rise, std::optional<double> fall,
                 s7::signal_storage_t<Type> amplitude = 1)
{
    using V = s7::signal_storage_t<Type>;
    s7::Schema schema("step_response_precision");
    schema.set_rate(s7::Rate::reduced(rate, 1));
    schema.add_element("rise", [=] {
        return std::make_unique<s7::StepGeneratorT<Type>>(V(0), amplitude, std::nullopt, rise);
    });
    std::string drive = "rise";
    if (fall) {
        schema.add_element("fall", [=] {
            return std::make_unique<s7::StepGeneratorT<Type>>(V(0), amplitude, std::nullopt, *fall);
        });
        schema.add_element("pulse", [] { return std::make_unique<s7::AdderT<Type>>(std::vector<V>{1, -1}); });
        schema.connect("rise", 0, "pulse", 0);
        schema.connect("fall", 0, "pulse", 1);
        drive = "pulse";
    }
    const auto state = [=]() -> std::unique_ptr<s7::Element> {
        if (method == Method::Gauss) return std::make_unique<s7::GaussLegendreIntegratorT<Type>>(std::nullopt, V(0));
        if (method == Method::Trapezoid) return std::make_unique<s7::TrapezoidIntegratorT<Type>>(std::nullopt, V(0));
        return std::make_unique<s7::EulerIntegratorT<Type>>(std::nullopt, V(0), method == Method::EulerSubsteps ? 4 : 1);
    };
    schema.add_element("value", state);
    schema.add_element("rhs", [plant] {
        return std::make_unique<s7::AdderT<Type>>(plant == Plant::RC ? std::vector<V>{1, -1} : std::vector<V>{4, -4, -1});
    });
    schema.connect(drive, 0, "rhs", 0);
    schema.connect("value", 0, "rhs", 1);
    if (plant == Plant::RC) {
        schema.connect("rhs", 0, "value", 0);
    } else {
        schema.add_element("velocity", state);
        schema.connect("velocity", 0, "rhs", 2);
        schema.connect("rhs", 0, "velocity", 0);
        schema.connect("velocity", 0, "value", 0);
    }
    return schema;
}

// Causal and continuous step responses for unit input and zero initial state.
// RLC uses L = R = 1 and C = 1/4. The published state is capacitor voltage.
State<Wide> step_reference(Plant plant, Wide t)
{
    if (t <= 0) return {};
    if (plant == Plant::RC) return {-s7::math::expm1(-t), 0};
    const Wide damping = Wide(1) / 2;
    const auto frequency = s7::math::sqrt(Wide(15)) / 2;
    const auto decay = s7::math::exp(-damping * t);
    const auto sine = s7::math::sin(frequency * t);
    return {1 - decay * (s7::math::cos(frequency * t) + damping * sine / frequency),
            4 * decay * sine / frequency};
}

State<Wide> pulse_reference(Plant plant, Wide t)
{
    const auto rise = step_reference(plant, t - rise_seconds);
    const auto fall = step_reference(plant, t - fall_seconds);
    return {rise.value - fall.value, rise.velocity - fall.velocity};
}

template <typename T>
State<T> rk4(Plant plant, State<T> state, T drive, T h)
{
    const auto derivative = [=](State<T> x) -> State<T> {
        if (plant == Plant::RC) return {drive - x.value, 0};
        return {x.velocity, 4 * (drive - x.value) - x.velocity};
    };
    const auto stage = [state](State<T> derivative, T duration) -> State<T> {
        return {state.value + duration * derivative.value, state.velocity + duration * derivative.velocity};
    };
    const auto a = derivative(state);
    const auto b = derivative(stage(a, h / 2));
    const auto c = derivative(stage(b, h / 2));
    const auto d = derivative(stage(c, h));
    return stage({a.value + 2 * b.value + 2 * c.value + d.value,
                  a.velocity + 2 * b.velocity + 2 * c.velocity + d.velocity}, h / 6);
}

struct Matrix {
    Wide a, b, c, d;

    Matrix operator+(Matrix other) const { return {a + other.a, b + other.b, c + other.c, d + other.d}; }
    Matrix operator*(Wide k) const { return {a*k, b*k, c*k, d*k}; }
    Matrix operator*(Matrix other) const
    {
        return {a*other.a + b*other.c, a*other.b + b*other.d,
                c*other.a + d*other.c, c*other.b + d*other.d};
    }
    Matrix inverse() const { return Matrix{d, -b, -c, a} * (1 / (a*d - b*c)); }
};

// Closed discrete transition around the equilibrium (drive, 0). This
// reference uses polynomial and rational matrix functions instead of stages.
Matrix transition(Plant plant, Method method, Wide h)
{
    const Matrix identity{1, 0, 0, 1};
    const Matrix z = plant == Plant::RC ? Matrix{-h, 0, 0, 0} : Matrix{0, h, -4*h, -h};
    const auto z2 = z*z;
    switch (method) {
        case Method::Euler: return identity + z;
        case Method::EulerSubsteps: {
            const auto substep = identity + z * (Wide(1)/4);
            const auto pair = substep*substep;
            return pair*pair;
        }
        case Method::Trapezoid: return (identity + z * (Wide(-1)/2)).inverse() * (identity + z * (Wide(1)/2));
        case Method::Gauss: {
            const auto even = identity + z2 * (Wide(1)/12);
            return (even + z * (Wide(-1)/2)).inverse() * (even + z * (Wide(1)/2));
        }
        case Method::RK4:
            return identity + z + z2 * (Wide(1)/2) + (z2*z) * (Wide(1)/6) + (z2*z2) * (Wide(1)/24);
    }
    throw std::logic_error("Unknown integration method");
}

Wide error(State<Wide> state, State<Wide> expected)
{
    return std::max(s7::math::abs(state.value - expected.value), s7::math::abs(state.velocity - expected.velocity));
}

struct Errors { Wide physical{}; Wide discrete{}; };

template <s7::SignalType Type>
Errors score(Plant plant, Method method, int rate)
{
    using V = s7::signal_storage_t<Type>;
    const Wide h = Wide(1) / rate;
    const auto update = transition(plant, method, h);
    State<Wide> discrete;
    State<V> control;
    std::optional<s7::NodeRuntime> runtime;
    if (method != Method::RK4)
        runtime.emplace(s7::Compiler::compile(graph<Type>(plant, method, rate, rise_seconds, fall_seconds)));
    Errors errors;
    for (int n = 0; n <= horizon_seconds*rate; ++n) {
        const bool on = n >= rate/4 && n < 5*rate/4;
        State<Wide> actual;
        if (runtime) {
            runtime->step();
            require(runtime->step_count() == static_cast<std::uint64_t>(n + 1), "Unexpected publication index");
            require(runtime->template output_of<Type>("pulse") == V(on), "Pulse edge on the wrong publication");
            actual.value = runtime->template output_of<Type>("value");
            if (plant == Plant::RLC) actual.velocity = runtime->template output_of<Type>("velocity");
        } else {
            actual = {control.value, control.velocity};
            control = rk4(plant, control, V(on), V(h));
        }
        require(s7::math::isfinite(actual.value) && s7::math::isfinite(actual.velocity), "Nonfinite state during the pulse");
        if (n <= rate/4) require(actual.value == 0 && actual.velocity == 0, "State moved before the rising edge took effect");
        errors.physical = std::max(errors.physical, error(actual, pulse_reference(plant, n*h)));
        errors.discrete = std::max(errors.discrete, error(actual, discrete));
        const Wide offset = discrete.value - Wide(on);
        discrete = {Wide(on) + update.a*offset + update.b*discrete.velocity,
                    update.c*offset + update.d*discrete.velocity};
    }
    return errors;
}

template <s7::SignalType Type>
void aligned_pulses()
{
    constexpr bool wide = Type == s7::SignalType::F128;
    for (const auto plant : {Plant::RC, Plant::RLC}) {
        for (const auto method : methods) {
            const auto model = plant == Plant::RC ? "RC" : "RLC";
            const std::string label = std::string(model) + ',' + (wide ? "F128," : "F64,") + std::string(name(method));
            Wide previous{};
            for (std::size_t index = 0; index < rates.size(); ++index) {
                const auto result = score<Type>(plant, method, rates[index]);
                std::cout << label << ',' << rates[index] << ',' << double(result.physical) << ','
                          << double(result.discrete) << '\n';
                const std::string test = label + " at " + std::to_string(rates[index]) + " Hz";
                require(result.discrete < (wide ? Wide(2e-29) : Wide(2e-12)), "Discrete error budget exceeded for " + test);
                const int expected_order = method == Method::Gauss || method == Method::RK4 ? 4 : method == Method::Trapezoid ? 2 : 1;
                // F64 fourth-order checks use 32→64 and 64→128 Hz before rounding dominates.
                if (index > 0 && (expected_order < 4 || wide || index <= 2)) {
                    const auto order = std::log2(double(previous / result.physical));
                    require(std::abs(order - expected_order) < 0.2, "Unexpected refinement order for " + test);
                }
                previous = result.physical;
            }
        }
    }
}

template <s7::SignalType Type>
void off_grid_step()
{
    constexpr bool wide = Type == s7::SignalType::F128;
    for (int rate : {32, 128, 512}) {
        const Wide h = Wide(1) / rate;
        const double requested = rise_seconds + double(h / 2);
        auto schema = graph<Type>(Plant::RC, Method::Gauss, rate, requested, std::nullopt);
        bool strict_rejection = false;
        try { static_cast<void>(s7::Compiler::compile(schema)); }
        catch (const std::invalid_argument& problem) {
            strict_rejection = std::string_view(problem.what()).contains("falls between samples");
        }
        require(strict_rejection, "Strict compilation accepted an off-grid step");
        std::vector<s7::TimingAdjustment> adjustments;
        s7::NodeRuntime runtime(s7::Compiler::compile_with_timing_adjustments(schema, adjustments));
        const auto index = static_cast<std::uint64_t>(rate/4 + 1);
        require(adjustments.size() == 1 && adjustments[0].element == "rise" && adjustments[0].parameter == "start_time" &&
                adjustments[0].samples == index && adjustments[0].requested_seconds == requested,
                "Opt-in alignment must report the later sample at an exact tie");
        Wide propagation{}, timing{};
        const Wide applied = index * h;
        for (std::uint64_t n = 0; n <= static_cast<std::uint64_t>(2*rate); ++n) {
            runtime.step();
            require(runtime.template output_of<Type>("rise") == (n >= index ? 1 : 0), "Aligned source edge published at the wrong step");
            const auto state = Wide(runtime.template output_of<Type>("value"));
            const auto sampled = step_reference(Plant::RC, n*h - applied).value;
            const auto physical = step_reference(Plant::RC, n*h - requested).value;
            require(s7::math::isfinite(state), "Nonfinite state during a snapped step");
            propagation = std::max(propagation, s7::math::abs(state - sampled));
            timing = std::max(timing, s7::math::abs(sampled - physical));
        }
        require(timing > h*Wide(.49) && timing < h*Wide(.51) && propagation < timing*Wide(1e-7),
                "Expected a half-step timing error, separate from integration error");
        std::cout << "snapped RC," << (wide ? "F128" : "F64") << ",Gauss," << rate
                  << ',' << double(propagation) << ',' << double(timing) << '\n';
    }
}

void binary128_step_bit()
{
    const auto bit = s7::math::ldexp(Wide(1), -80);
    auto schema = graph<s7::SignalType::F128>(Plant::RC, Method::Euler, 4, rise_seconds, std::nullopt, 1 + bit);
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    runtime.step();
    runtime.step();
    require(runtime.output_of<s7::SignalType::F128>("rise") == 1 + bit &&
            runtime.output_of<s7::SignalType::F128>("value") == 0, "Wide source must change before the state");
    runtime.step();
    require(runtime.output_of<s7::SignalType::F128>("value") == (1 + bit)/4, "Euler lost the sub-binary64 step bit");
}
} // namespace

int main() try
{
    std::cout << std::scientific << std::setprecision(8)
              << "model,width,method,rate_hz,max_physical_error,max_discrete_error\n";
    aligned_pulses<s7::SignalType::F64>();
    aligned_pulses<s7::SignalType::F128>();
    std::cout << "model,width,method,rate_hz,max_propagation_error,max_timing_error\n";
    off_grid_step<s7::SignalType::F64>();
    off_grid_step<s7::SignalType::F128>();
    binary128_step_bit();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
