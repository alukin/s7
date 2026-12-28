// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <s7/core.hpp>

#include <algorithm>
#include <cmath>
#include <cfenv>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {
void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

s7::Schema decay(double dt, double factor = -1.0) {
    s7::Schema schema("trapezoid_decay");
    schema.add_element("x", [=] { return std::make_unique<s7::TrapezoidIntegrator>(dt, 1.0); });
    schema.add_element("f", [=] { return std::make_unique<s7::Gain>(factor); });
    schema.connect("x", 0, "f", 0);
    schema.connect("f", 0, "x", 0);
    return schema;
}

void scalar_convergence() {
    double previous = 0;
    for (const double dt : {0.1, 0.05, 0.025}) {
        auto schema = decay(dt);
        require(s7::Validator::validate(schema).ok(), "Implicit scalar feedback must validate without Delay");
        s7::NodeRuntime runtime(s7::Compiler::compile(schema));
        const int n = static_cast<int>(std::llround(2 / dt));
        for (int i = 0; i <= n; ++i) runtime.step();
        const double value = runtime.real_output_of("x");
        const double discrete = std::pow((1-dt/2)/(1+dt/2), n);
        require(std::abs(value-discrete) < 2e-14, "Scalar implicit trapezoid amplification factor");
        const double error = std::abs(value-std::exp(-2.0));
        if (previous) require(previous/error > 3.8 && previous/error < 4.2, "Scalar second-order convergence");
        previous = error;
    }
}

void amplitude_scaling() {
    // The same linear equation has the same relative error at every scale.
    // An absolute convergence floor used to accept the first tiny correction.
    for (const double initial : {1e-100, -1e-100, 1.0, 1e100}) {
        s7::Schema schema("scaled_decay");
        schema.add_element("x", [=] { return std::make_unique<s7::TrapezoidIntegrator>(.125, initial); });
        schema.add_element("f", [] { return std::make_unique<s7::Gain>(-1.0); });
        schema.connect("x", 0, "f", 0); schema.connect("f", 0, "x", 0);
        s7::NodeRuntime runtime(s7::Compiler::compile(schema));
        for (int n = 0; n <= 10; ++n) {
            runtime.step();
            const double expected = std::pow(15.0/17.0, n);
            require(std::abs(runtime.real_output_of("x")/initial-expected) < 5e-14,
                    "Trapezoid relative accuracy must not depend on signal amplitude");
        }
    }
}

void sampled_large_finite_input() {
    s7::Schema schema("large_quadrature");
    schema.add_element("input", [] { return std::make_unique<s7::Constant>(1e308); });
    schema.add_element("area", [] {
        return std::make_unique<s7::TrapezoidIntegrator>(.001, 0., s7::TrapezoidMode::Sampled);
    });
    schema.connect("input", 0, "area", 0);
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    runtime.step();
    std::feclearexcept(FE_OVERFLOW);
    runtime.step();
    require(std::isfinite(runtime.real_output_of("area")) &&
            std::abs(runtime.real_output_of("area")/1e305-1) < 1e-14,
            "Finite trapezoid area must not overflow while adding endpoint samples");
    require(!std::fetestexcept(FE_OVERFLOW), "A finite trapezoid area must not raise intermediate overflow");
}

void finite_complex_components() {
    // The norm can overflow even though both components and their endpoint
    // updates are representable. Convergence belongs to native components.
    const std::complex<double> initial{1.5e308,1.5e308};
    s7::Schema schema("large_complex_decay");
    schema.add_element("x",[=]{return std::make_unique<s7::TrapezoidIntegratorT<s7::SignalType::C64>>(.125,initial);});
    schema.add_element("f",[]{return std::make_unique<s7::ComplexGain>(std::complex<double>{-1,0});});
    schema.connect("x",0,"f",0);schema.connect("f",0,"x",0);
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    runtime.step();runtime.step();
    const auto value=runtime.complex_output_of("x");
    require(std::abs(value.real()/initial.real()-15./17.)<1e-14 &&
            std::abs(value.imag()/initial.imag()-15./17.)<1e-14,
            "Representable complex components must not fail an overflowing norm test");
}

template <s7::SignalType Type> void typed_step() {
    using V = s7::signal_storage_t<Type>;
    using R = s7::component_storage_t<Type>;
    const R h = R(0.125);
    const V initial = [] {
        if constexpr (s7::is_complex_signal_type(Type)) return V(R(1), R(0.5));
        else return V(1);
    }();
    s7::Schema schema("typed_trapezoid");
    schema.add_element("x", [=] { return std::make_unique<s7::TrapezoidIntegratorT<Type>>(h, initial); });
    schema.add_element("f", [] { return std::make_unique<s7::GainT<Type>>(V(-1)); });
    schema.connect("x", 0, "f", 0);
    schema.connect("f", 0, "x", 0);
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    runtime.step();
    require(runtime.output_of<Type>("x") == initial, "Initial state must remain published for first step");
    runtime.step();
    const V expected = initial * ((R(1)-h/R(2))/(R(1)+h/R(2)));
    constexpr auto component = s7::component_signal_type(Type);
    constexpr int digits = component == s7::SignalType::F16 ? 11 : component == s7::SignalType::F32 ? 24 :
                           component == s7::SignalType::F64 ? 53 : 113;
    require(s7::math::abs(runtime.output_of<Type>("x")-expected) < s7::math::ldexp(R(1), 6-digits),
            "Typed implicit trapezoid step");
}

template <s7::SignalType Type> void typed_small_signal() {
    using V=s7::signal_storage_t<Type>; using R=s7::component_storage_t<Type>;
    constexpr auto component=s7::component_signal_type(Type);
    constexpr int exponent=component==s7::SignalType::F16 ? -8 : component==s7::SignalType::F32 ? -40 :
                           component==s7::SignalType::F64 ? -200 : -2000;
    constexpr int digits=component==s7::SignalType::F16 ? 11 : component==s7::SignalType::F32 ? 24 :
                         component==s7::SignalType::F64 ? 53 : 113;
    const R scale=s7::math::ldexp(R(1),exponent);
    const V initial=[&]{if constexpr(s7::is_complex_signal_type(Type)) return V(scale,scale/R(2));else return V(scale);}();
    s7::Schema schema("typed_small_trapezoid");
    schema.add_element("x",[=]{return std::make_unique<s7::TrapezoidIntegratorT<Type>>(R(.125),initial);});
    schema.add_element("f",[]{return std::make_unique<s7::GainT<Type>>(V(-1));});
    schema.connect("x",0,"f",0);schema.connect("f",0,"x",0);
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    runtime.step();runtime.step();
    const V expected=initial*(R(15)/R(17));
    require(s7::math::abs((runtime.output_of<Type>("x")-expected)/scale)<s7::math::ldexp(R(1),6-digits),
            "Small-signal trapezoid convergence must retain native real/complex precision");
}

void oscillator(bool reverse) {
    s7::Schema schema("coupled_trapezoid");
    const auto x = [] { return std::make_unique<s7::TrapezoidIntegrator>(0.01, 1.0); };
    const auto v = [] { return std::make_unique<s7::TrapezoidIntegrator>(0.01, 0.0); };
    if (reverse) { schema.add_element("v", v); schema.add_element("x", x); }
    else { schema.add_element("x", x); schema.add_element("v", v); }
    schema.add_element("minus", [] { return std::make_unique<s7::Gain>(-1); });
    schema.connect("v", 0, "x", 0);
    schema.connect("x", 0, "minus", 0);
    schema.connect("minus", 0, "v", 0);
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    double max_energy = 0;
    for (int n = 0; n <= 20000; ++n) {
        runtime.step();
        const double q = runtime.real_output_of("x"), velocity = runtime.real_output_of("v");
        const double phase = n * 2 * std::atan(0.005);
        require(std::abs(q-std::cos(phase)) < 2e-10 && std::abs(velocity+std::sin(phase)) < 2e-10,
                "Coupled trapezoid discrete phase/order independence");
        max_energy = std::max(max_energy, std::abs(q*q+velocity*velocity-1));
    }
    require(max_energy < 1e-9, "Conservative oscillator energy must not drift");
}

void nonlinear() {
    // x'=-x^2, x(0)=1: independent continuous solution 1/(1+t),
    // independent implicit root at each step from the quadratic equation.
    double previous = 0;
    for (const double dt : {0.1, 0.05, 0.025}) {
        s7::Schema schema("nonlinear_trapezoid");
        schema.add_element("x", [=] { return std::make_unique<s7::TrapezoidIntegrator>(dt, 1.0); });
        schema.add_element("square", [] { return std::make_unique<s7::Multiply>(); });
        schema.add_element("minus", [] { return std::make_unique<s7::Gain>(-1); });
        schema.connect("x", 0, "square", 0); schema.connect("x", 0, "square", 1);
        schema.connect("square", 0, "minus", 0); schema.connect("minus", 0, "x", 0);
        s7::NodeRuntime runtime(s7::Compiler::compile(schema));
        long double expected = 1;
        const int count = static_cast<int>(std::llround(2 / dt));
        for (int n = 0; n <= count; ++n) {
            runtime.step();
            if (n) {
                const long double h = dt;
                const long double rhs = expected - h*expected*expected/2;
                expected = 2*rhs/(1+std::sqrt(1+2*h*rhs)); // stable positive root
            }
            require(std::abs(runtime.real_output_of("x")-expected) < 2e-13, "Nonlinear implicit trapezoid root");
        }
        const double error = std::abs(runtime.real_output_of("x")-1.0/3);
        if (previous) require(previous/error > 3.8 && previous/error < 4.2, "Nonlinear second-order convergence");
        previous = error;
    }
}

class StatefulDerivative final : public s7::Element {
public:
    StatefulDerivative() : Element("StatefulDerivative", true) {
        register_input(0, "in", s7::SignalType::F64, nullptr);
        register_output(0, "out", s7::SignalType::F64, &value_);
    }
    void step() override { value_ += read_input<double>(0); }
private: double value_{};
};

void validation() {
    s7::Schema schema("algebraic_subcycle");
    schema.add_element("x", [] { return std::make_unique<s7::TrapezoidIntegrator>(0.1, 1.0); });
    // A direct cycle inside a larger SCC containing causal memory is still
    // invalid; never recurse into it or make numerical stages legalize it.
    schema.add_element("sum", [] { return std::make_unique<s7::Adder>(std::vector<double>{1,1}); });
    schema.connect("sum", 0, "sum", 0); schema.connect("x", 0, "sum", 1);
    schema.connect("sum", 0, "x", 0);
    require(!s7::Validator::validate(schema).ok(), "Direct algebraic cycle must remain invalid");

    s7::Schema unsafe("stateful_feedback");
    unsafe.add_element("x", [] { return std::make_unique<s7::TrapezoidIntegrator>(0.1, 1.0); });
    unsafe.add_element("history", [] { return std::make_unique<StatefulDerivative>(); });
    unsafe.connect("x", 0, "history", 0); unsafe.connect("history", 0, "x", 0);
    const auto result = s7::Validator::validate(unsafe);
    require(!result.ok() && std::any_of(result.errors.begin(), result.errors.end(), [](const auto& error) {
        return error.find("stateful") != std::string::npos && error.find("history") != std::string::npos;
    }), "Stateful feedback must be rejected with element context");

    const auto relay_feedback = [](auto make_integrator) {
        s7::Schema schema("relay_feedback");
        schema.add_element("x", make_integrator);
        schema.add_element("relay", [] { return std::make_unique<s7::HysteresisRelayT<s7::SignalType::F64>>(); });
        schema.connect("x", 0, "relay", 0);
        schema.connect("relay", 0, "x", 0);
        return s7::Validator::validate(schema);
    };
    const auto explains_relay = [](const auto& error) {
        return error.contains("'relay' (HysteresisRelay)") && error.contains("change its history") &&
               error.contains("EulerIntegrator with substeps=1") && error.contains("one-sample latency");
    };
    const auto trapezoid = relay_feedback([] { return std::make_unique<s7::TrapezoidIntegrator>(0.1); });
    require(std::ranges::any_of(trapezoid.errors, explains_relay), "Trapezoid relay rejection must explain trial history");
    const auto gauss = relay_feedback([] { return std::make_unique<s7::GaussLegendreIntegrator>(0.1); });
    require(std::ranges::any_of(gauss.errors, explains_relay), "Gauss relay rejection must explain trial history");
    require(relay_feedback([] { return std::make_unique<s7::EulerIntegrator>(0.1); }).ok(),
            "A relay driven by the published Euler state must validate");
}

class TickSource final : public s7::Element {
public:
    TickSource() : Element("TickSource", true) {
        register_output(0, "out", s7::SignalType::F64, &value_);
    }
    void step() override { value_ += 1; }
private: double value_{};
};

void held_source() {
    s7::Schema schema("held_source");
    schema.add_element("source", [] { return std::make_unique<TickSource>(); });
    schema.add_element("area", [] { return std::make_unique<s7::TrapezoidIntegrator>(0.1); });
    schema.connect("source", 0, "area", 0);
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    for (int step = 1; step <= 20; ++step) {
        runtime.step();
        require(runtime.real_output_of("source") == step, "Stateful source must advance only once per runtime step");
        require(std::abs(runtime.real_output_of("area") - 0.1*step*(step-1)/2) < 1e-12,
                "Independent input is held throughout an implicit interval");
    }
}

class TrialDerivative final : public s7::Element {
public:
    explicit TrialDerivative(const bool* fail) : Element("TrialDerivative"), fail_(fail) {
        register_input(0, "in", s7::SignalType::F64, nullptr);
        register_output(0, "out", s7::SignalType::F64, &value_);
    }
    void step() override {
        const double x = read_input<double>(0);
        if (*fail_ && x > 1.11) throw std::runtime_error("trial failure");
        value_ = x;
    }
private: const bool* fail_; double value_{};
};

void rollback() {
    bool fail = false;
    s7::Schema schema("trial_rollback");
    schema.add_element("x", [] { return std::make_unique<s7::TrapezoidIntegrator>(0.1, 1.0); });
    schema.add_element("f", [&] { return std::make_unique<TrialDerivative>(&fail); });
    schema.connect("x", 0, "f", 0); schema.connect("f", 0, "x", 0);
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    runtime.step();
    fail = true;
    bool threw = false;
    try { runtime.step(); } catch (const std::runtime_error&) { threw = true; }
    require(threw && runtime.step_count() == 1 && runtime.real_output_of("x") == 1 && runtime.real_output_of("f") == 1,
            "Failed trial must restore published values and step count");
    fail = false;
    runtime.step();
    require(std::abs(runtime.real_output_of("x") - 1.05/0.95) < 1e-14, "Retry must preserve staged state");
    runtime.step();
    require(std::abs(runtime.real_output_of("x") - std::pow(1.05/0.95, 2)) < 1e-14, "Retry must not advance twice");

    // x'=-1000*x has a finite trapezoidal step at 5 ms. The Picard
    // multiplier is -2.5, so the relative defect tends to 1 + 1/2.5.
    s7::NodeRuntime divergent(s7::Compiler::compile(decay(0.005, -1000.0)));
    for (int attempt = 0; attempt < 2; ++attempt) {
        threw = false;
        try { divergent.step(); } catch (const std::runtime_error& error) {
            const std::string message = error.what();
            threw = message.contains("did not converge after 64 fixed-point iterations") &&
                    message.contains("Largest relative residual: 1.4 at 'x'");
        }
        require(threw && divergent.step_count() == 0 && divergent.real_output_of("x") == 1,
                "Stiff decay must report its residual without changing published state");
    }
    s7::NodeRuntime contractive(s7::Compiler::compile(decay(0.001, -1000.0)));
    contractive.step();
    contractive.step();
    require(std::abs(contractive.real_output_of("x") - 1.0/3.0) < 2e-14,
            "The same decay at a contractive step must publish the trapezoidal endpoint");
}

class RoundedDecay final : public s7::Element {
public:
    RoundedDecay() : Element("RoundedDecay") {
        register_input(0, "in", s7::SignalType::F64, nullptr);
        register_output(0, "out", s7::SignalType::F64, &value_);
    }

    void step() override {
        // In real arithmetic this is -2*x. The shift quantizes the input
        // before the multiplication and reproduces a rounding cycle without libm.
        const double shifted = read_input<double>(0) + 128.0;
        value_ = -2.0 * (shifted - 128.0);
    }

private:
    double value_{};
};

s7::Schema rounded_decay(double initial) {
    s7::Schema schema("trapezoid_rounded_decay");
    schema.add_element("x", [=] { return std::make_unique<s7::TrapezoidIntegrator>(0.125, initial); });
    schema.add_element("f", [] { return std::make_unique<RoundedDecay>(); });
    schema.connect("x", 0, "f", 0);
    schema.connect("f", 0, "x", 0);
    return schema;
}

void rounding_cycle() {
    constexpr double initial = 0x1.0000000000021p+0;
    s7::NodeRuntime cyclic(s7::Compiler::compile(rounded_decay(initial)));
    cyclic.step();
    require(cyclic.step_count() == 1 && cyclic.real_output_of("x") == initial,
            "Recovering a rounded two-cycle must first publish the base state");
    cyclic.step();
    require(cyclic.step_count() == 2 && cyclic.real_output_of("x") == 0x1.8e38e38e38e72p-1,
            "Recovering a rounded two-cycle must stage the residual-checked midpoint");

    const double neighbor = std::nextafter(initial, 0.0);
    s7::NodeRuntime nearby(s7::Compiler::compile(rounded_decay(neighbor)));
    nearby.step();
    require(nearby.step_count() == 1 && nearby.real_output_of("x") == neighbor,
            "The rounding-cycle neighbor must publish its initial state first");
    nearby.step();
    // Two rounded derivative inputs contribute at most about 3.2e-15 to
    // the real endpoint error. Allow a few additional binary64 roundings.
    require(nearby.step_count() == 2 && std::abs(nearby.real_output_of("x") - neighbor * (7.0 / 9.0)) < 4e-15,
            "The rounding-cycle neighbor must publish the discrete decay endpoint within rounding error");

    // This Picard map is T(x)=-x. It alternates exactly between -1 and 1.
    // Its midpoint solves the discrete equation, but the iterates are far apart.
    s7::NodeRuntime undamped(s7::Compiler::compile(decay(0.125, -16.0)));
    bool rejected = false;
    try { undamped.step(); }
    catch (const std::runtime_error& error) {
        rejected = std::string(error.what()).contains("did not converge after 64 fixed-point iterations");
    }
    require(rejected && undamped.step_count() == 0 && undamped.real_output_of("x") == 1.0 &&
                undamped.real_output_of("f") == 0.0,
            "A wide two-cycle must be rejected with its publications restored");
}

class FailingMidpoint final : public s7::Element {
public:
    FailingMidpoint() : Element("FailingMidpoint") {
        register_input(0, "in", s7::SignalType::F64, nullptr);
        register_output(0, "out", s7::SignalType::F64, &value_);
    }

    void step() override {
        // With h=1, the Euler predictor is 1+32 ulps. The Picard map
        // alternates between 1+32 ulps and 1+44 ulps. Its midpoint is
        // within the distance bound but violates the discrete equation.
        constexpr auto epsilon = std::numeric_limits<double>::epsilon();
        const auto x = read_input<double>(0);
        if (x == 1.0 || x == 1.0 + 44*epsilon) value_ = 32*epsilon;
        else if (x == 1.0 + 32*epsilon) value_ = 56*epsilon;
        else value_ = 0.0;
    }

private:
    double value_{};
};

void midpoint_residual_rejection() {
    s7::Schema schema("trapezoid_invalid_midpoint");
    schema.add_element("x", [] { return std::make_unique<s7::TrapezoidIntegrator>(1.0, 1.0); });
    schema.add_element("f", [] { return std::make_unique<FailingMidpoint>(); });
    schema.connect("x", 0, "f", 0);
    schema.connect("f", 0, "x", 0);
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    std::string diagnostic;
    for (int attempt = 0; attempt < 2; ++attempt) {
        bool rejected = false;
        try { runtime.step(); }
        catch (const std::runtime_error& error) {
            const std::string message = error.what();
            rejected = message.contains("did not converge after 64 fixed-point iterations") &&
                       message.contains("Largest relative residual:") && message.contains("at 'x'") &&
                       (attempt == 0 || message == diagnostic);
            diagnostic = message;
        }
        require(rejected && runtime.step_count() == 0 && runtime.real_output_of("x") == 1.0 &&
                    runtime.real_output_of("f") == 0.0,
                "A midpoint that fails the original residual must leave both outputs restored on retry");
    }
}
} // namespace

int main() try {
    scalar_convergence();
    amplitude_scaling(); sampled_large_finite_input(); finite_complex_components();
    typed_step<s7::SignalType::F16>(); typed_step<s7::SignalType::F32>();
    typed_step<s7::SignalType::F64>(); typed_step<s7::SignalType::F128>();
    typed_step<s7::SignalType::C16>(); typed_step<s7::SignalType::C32>();
    typed_step<s7::SignalType::C64>(); typed_step<s7::SignalType::C128>();
    typed_small_signal<s7::SignalType::F16>(); typed_small_signal<s7::SignalType::F32>();
    typed_small_signal<s7::SignalType::F64>(); typed_small_signal<s7::SignalType::F128>();
    typed_small_signal<s7::SignalType::C16>(); typed_small_signal<s7::SignalType::C32>();
    typed_small_signal<s7::SignalType::C64>(); typed_small_signal<s7::SignalType::C128>();
    oscillator(false); oscillator(true); nonlinear(); validation(); held_source(); rollback(); rounding_cycle();
    midpoint_residual_rejection();
    std::cout << "Implicit trapezoid: typed states, second-order scalar/nonlinear convergence, coupled energy, validation and rollback passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n'; return 1;
}
