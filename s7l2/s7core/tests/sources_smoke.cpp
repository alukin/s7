// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <s7/core.hpp>
#include <s7/signal_values.hpp>
#include <cmath>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
template <typename E> auto sample(E& element) {
    element.step();
    return element.output_ports()[0].template as<typename E::V>();
}
template <typename F> void rejects(F action) {
    bool rejected = false;
    try { action(); } catch (const std::exception&) { rejected = true; }
    require(rejected, "Expected invalid source configuration/input to be rejected");
}

template <s7::SignalType T> void waveforms() {
    using V = s7::signal_storage_t<T>;
    s7::TriangleGeneratorT<T> triangle(V(2), V(3), V(1), 8);
    const double expected[] = {1,2,3,4,5,4,3,2};
    for (int n=0;n<24;++n)
        require(sample(triangle)==V(expected[n%8]), "Triangle amplitude/offset/period");
    s7::TriangleGeneratorT<T> rising(V(1),V(0),V(1),4,0,1);
    s7::TriangleGeneratorT<T> falling(V(1),V(0),V(1),4,0,0);
    for (int n=0;n<12;++n) {
        require(sample(rising)==V(-1+0.5*(n%4)), "Rising saw resets at period");
        require(sample(falling)==V(1-0.5*(n%4)), "Falling saw resets at period");
    }
    s7::TriangleGeneratorT<T> reverse(V(1),V(0),V(-1),4,-0.25,1);
    for (double e : {0.5,0.0,-0.5,-1.0}) require(sample(reverse)==V(e), "Wrapped initial phase / reverse frequency");
    s7::TriangleGeneratorT<T> asymmetric(V(1),V(0),V(1),4,0,0.25);
    require(sample(asymmetric)==V(-1) && sample(asymmetric)==V(1), "Triangle rise fraction");
    s7::PulseGeneratorT<T> pulse(V(-2),V(3),V(1),8,0.25);
    for (int n=0;n<24;++n) require(sample(pulse)==V(n%8<2 ? 3 : -2), "Pulse duty and levels");
    s7::PulseGeneratorT<T> off(V(-2),V(3),V(1),8,0);
    s7::PulseGeneratorT<T> on(V(-2),V(3),V(1),8,1);
    for (int n=0;n<16;++n) require(sample(off)==V(-2) && sample(on)==V(3), "Pulse endpoint duty");
    s7::StepGeneratorT<T> step(V(-2),V(3),8.0,0.25);       // 2 samples at 8 Hz
    s7::ImpulseGeneratorT<T> impulse(V(0.5),8.0,0.25);
    for (int n=0;n<12;++n) {
        require(sample(step)==V(n<2 ? -2 : 3), "Step transition sample");
        require(sample(impulse)==V(n==2 ? 4 : 0), "Impulse is one sample, area/dt");
    }
    s7::StepGeneratorT<T> immediate;
    s7::ImpulseGeneratorT<T> delta;
    require(sample(immediate)==V(1), "Step at sample zero");
    require(sample(delta)==V(1000) && sample(delta)==V(0), "Delta at sample zero");

    // Timing stays accurate for F16 at sample rates that exceed its finite range.
    s7::TriangleGeneratorT<T> fast(V(1),V(0),V(1),100000);
    double peak=-2;
    for(int n=0;n<100000;++n) peak=std::max(peak,double(sample(fast)));
    require(peak>0.99, "Carrier phase advances at high sample rates for every output type");
}

template <s7::SignalType T> void vco() {
    using V = s7::signal_storage_t<T>;
    V frequency=V(1);
    s7::ControlledOscillatorT<T> osc(V(2),V(3),8);
    const s7::InputBinding bindings[]={&frequency};
    osc.bind_inputs(bindings);
    require(sample(osc)==V(3), "VCO initial phase"); // phase becomes 1/8
    frequency=V(2);
    require(std::abs(double(sample(osc))-(3+std::sqrt(2.0)))<0.005, "VCO frequency change preserves phase"); // 3/8
    frequency=V(0);
    const V held=sample(osc);
    require(sample(osc)==held, "Zero frequency holds phase");
    frequency=V(-1);
    (void)sample(osc); // 3/8 -> 1/4
    require(std::abs(double(sample(osc))-5)<0.005, "Negative frequency reverses phase");
    frequency=std::numeric_limits<V>::infinity();
    rejects([&] {osc.step();});
    s7::ControlledOscillatorT<T> phased(V(1),V(0),8,V(s7::math::pi_v<double>/2));
    frequency=V(0); phased.bind_inputs(bindings);
    require(std::abs(double(sample(phased))-1)<0.005, "Initial VCO phase in radians");
}

void add(s7::Schema& schema, const char* id, const char* type, boost::json::object params={}) {
    const auto* descriptor=s7::ElementRegistry::instance().find(type);
    require(descriptor!=nullptr, "Source is registered");
    schema.add_element(s7::make_element_spec(id,*descriptor,std::move(params)));
}

void binary128_waveforms()
{
    {
        using s7::float128_t;
        s7::AnalogOscillatorT<s7::SignalType::F128> oscillator(1, 1, std::nullopt);
        oscillator.adopt_rate(s7::Rate::reduced(10, 3));
        oscillator.step();
        oscillator.step();
        const auto phase = (2 * s7::math::pi_v<float128_t>) / (float128_t{10} / 3);
        require(oscillator.output_ports()[0].as<float128_t>() == s7::math::sin(phase),
                "F128 analog oscillator uses the exact rational rate");
    }
    constexpr auto type = s7::SignalType::F128;
    using Wide = s7::float128_t;
    constexpr Wide delta = 0x1p-80;
    constexpr Wide bound = 0x1p-109;
    const auto below = s7::format_binary128(Wide{0.25} - delta);
    const auto above = s7::format_binary128(Wide{0.25} + delta);
    const auto radians = s7::format_binary128(s7::math::pi_v<Wide> / 2);

    s7::Schema schema("wide waveform thresholds");
    schema.set_rate(s7::Rate::from_hz(8));
    const auto put = [&](const char* id, const char* element, boost::json::object params) {
        params["type"] = "F128";
        add(schema, id, element, std::move(params));
    };
    put("pulse_below", "PulseGenerator", {{"frequency_hz", 0}, {"phase", below}, {"duty", 0.25}});
    put("pulse_tie", "PulseGenerator", {{"frequency_hz", 0}, {"phase", 0.25}, {"duty", 0.25}});
    put("pulse_duty", "PulseGenerator", {{"frequency_hz", 0}, {"phase", 0.25}, {"duty", above}});
    put("triangle_phase", "TriangleGenerator", {{"frequency_hz", 0}, {"phase", below}, {"rise_fraction", 0.25}});
    put("triangle_rise", "TriangleGenerator", {{"frequency_hz", 0}, {"phase", 0.25}, {"rise_fraction", above}});
    put("chirp_pulse_tie", "ChirpGenerator", {{"waveform", "pulse"}, {"phase", radians}, {"duty", 0.25}});
    put("chirp_pulse_high", "ChirpGenerator", {{"waveform", "pulse"}, {"phase", radians}, {"duty", above}});
    put("chirp_ramp", "ChirpGenerator", {{"waveform", "ramp"}, {"phase", radians}, {"rise_fraction", above}});
    put("log_chirp", "ChirpGenerator", {{"sweep", "logarithmic"}, {"sweep_time", 0.25}, {"start_hz", 1}, {"end_hz", 4}});
    auto runtime = s7::NodeRuntime(s7::Compiler::compile(schema));
    runtime.step();
    const auto output = [&](const char* id) { return runtime.output_of<type>(id); };
    require(output("pulse_below") == 1 && output("pulse_tie") == 0 && output("pulse_duty") == 1,
            "F128 pulse lost a quoted phase, duty, or exact threshold tie");
    // Both ramps are 1 - 8δ to binary128 accuracy. Expanding the perturbed
    // denominator adds a term of order δ².
    require(output("triangle_phase") == 1 - 8 * delta &&
            s7::math::abs(output("triangle_rise") - (1 - 8 * delta)) <= bound,
            "F128 triangle lost a quoted phase or rise fraction");
    require(output("chirp_pulse_tie") == -1 && output("chirp_pulse_high") == 1 &&
            s7::math::abs(output("chirp_ramp") - (1 - 8 * delta)) <= bound,
            "F128 chirp lost a quoted duty or rise fraction");
    // At fs=8, a two-interval logarithmic sweep uses 1, 2, and 4 Hz.
    // The sine samples at phases 1/8 and 3/8 both equal sqrt(1/2).
    for (int i = 0; i < 2; ++i) {
        runtime.step();
        require(s7::math::abs(output("log_chirp") - s7::math::sqrt(Wide{0.5})) <= bound,
                "F128 logarithmic chirp missed the discrete oscillator reference");
    }

    s7::Schema rational("wide rational rate");
    rational.set_rate(s7::Rate{10, 3});
    add(rational, "triangle", "TriangleGenerator", {{"type", "F128"}, {"rise_fraction", 1}});
    add(rational, "chirp", "ChirpGenerator", {{"type", "F128"}, {"waveform", "ramp"},
        {"start_hz", 1}, {"end_hz", 1}, {"sweep_time", 3}, {"rise_fraction", 1}});
    add(rational, "impulse", "ImpulseGenerator", {{"type", "F128"}});
    add(rational, "vco", "ControlledOscillator", {{"type", "F128"}, {"base_hz", 1}});
    add(rational, "zero", "Constant", {{"type", "F128"}});
    rational.connect("zero", 0, "vco", 0);
    auto at_rate = s7::NodeRuntime(s7::Compiler::compile(rational));
    at_rate.step();
    require(at_rate.output_of<type>("impulse") == Wide{10} / 3, "F128 impulse height rounded the rational rate");
    at_rate.step();
    for (const auto* name : {"triangle", "chirp"}) {
        require(s7::math::abs(at_rate.output_of<type>(name) + Wide{2} / 5) <= bound,
                "F128 ramp phase rounded the rational rate");
    }
    const Wide sine = s7::math::sqrt((5 + s7::math::sqrt(Wide{5})) / 8);
    require(s7::math::abs(at_rate.output_of<type>("vco") - sine) <= bound,
            "F128 controlled oscillator rounded the rational rate");

    s7::Schema switched("wide timed sources");
    switched.set_rate(s7::Rate::from_hz(8));
    const auto low = s7::format_binary128(1 - delta);
    const auto high = s7::format_binary128(1 + delta);
    add(switched, "step", "StepGenerator", {{"type", "F128"}, {"initial_value", low},
                                            {"final_value", high}, {"start_time", 0.25}});
    add(switched, "prbs", "PRBSGenerator", {{"type", "F128"}, {"order", 7}, {"low", low},
                                           {"high", high}, {"bit_time", 0.125}});
    for (const auto* policy : {"hold", "repeat"})
        add(switched, policy, "ChirpGenerator",
            {{"type", "F128"}, {"start_hz", 1}, {"end_hz", 3}, {"sweep_time", 0.25},
             {"end_behavior", policy}, {"waveform", "ramp"}, {"rise_fraction", 1}, {"offset", high}});
    s7::NodeRuntime timed(s7::Compiler::compile(switched));
    // At 8 Hz the ramp outputs at phases 0, 1/8, 3/8. The fourth sample
    // advances again at the final or restarted frequency, respectively.
    const Wide hold[]{delta, Wide{0.25} + delta, Wide{0.75} + delta, Wide{1.5} + delta};
    const Wide repeat[]{delta, Wide{0.25} + delta, Wide{0.75} + delta, Wide{1} + delta};
    unsigned high_count = 0;
    for (int n = 0; n < 127; ++n) {
        timed.step();
        require(timed.output_of<type>("step") == (n < 2 ? 1 - delta : 1 + delta),
                "F128 step preserves the scheduled transition and exact levels");
        const auto chip = timed.output_of<type>("prbs");
        require(chip == 1 - delta || chip == 1 + delta, "F128 PRBS lost its levels");
        high_count += chip == 1 + delta;
        if (n < 4) {
            require(timed.output_of<type>("hold") == hold[n], "F128 chirp hold boundary");
            require(timed.output_of<type>("repeat") == repeat[n], "F128 chirp repeat boundary");
        }
    }
    require(high_count == 64, "Order-7 PRBS has 64 high chips in a full period");

    for (const auto* name : {"PulseGenerator", "ChirpGenerator"}) {
        s7::Schema invalid("wide bound");
        invalid.set_rate(s7::Rate::from_hz(8));
        add(invalid, "source", name, {{"type", "F128"}, {"duty", s7::format_binary128(1 + delta)}});
        require(!s7::Validator::validate(invalid).ok(), "A duty above 1 rounded back inside its range");
    }
}

template <s7::SignalType T> void integrate_delta() {
    using V = s7::signal_storage_t<T>;
    s7::Schema schema("integrated_delta");
    schema.add_element("delta",[] {return std::make_unique<s7::ImpulseGeneratorT<T>>(V(1),8.0,0.25);});
    schema.add_element("integral",[] {return std::make_unique<s7::EulerIntegratorT<T>>(V(0.125));});
    schema.connect("delta",0,"integral",0);
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    for(int n=0;n<12;++n) {
        runtime.step();
        require(runtime.output_of<T>("integral")==V(n>2 ? 1 : 0), "Delta integrates to unit step with causal integrator latency");
    }
}

template <s7::SignalType T> void sweeps_and_prbs() {
    using V = s7::signal_storage_t<T>;
    for (bool logarithmic : {false,true}) for (bool repeat : {false,true}) {
        s7::ChirpGeneratorT<T> source(V(1),V(4),0.125,64.0,V(2),V(3),V(0), // 8 samples at 64 Hz
            logarithmic ? s7::ChirpSweep::Logarithmic : s7::ChirpSweep::Linear,repeat);
        const double ratio=std::pow(4.0,1.0/8);
        const auto sum = [&](int n) {
            return logarithmic ? (std::pow(ratio,n)-1)/(ratio-1) : n+3.0*n*(n-1)/16;
        };
        for (int n=0;n<100;++n) {
            const double phase_sum = repeat ? (n/8)*sum(8)+sum(n%8) :
                n<=8 ? sum(n) : sum(8)+(n-8)*4;
            const double expected=3+2*std::sin(2*s7::math::pi_v<double>*phase_sum/64);
            require(std::abs(double(sample(source))-expected)<0.005, "Chirp phase follows frequency sum through sweep boundaries");
        }
    }
    for(unsigned order : {7u,15u}) {
        const std::size_t period=(1u<<order)-1;
        s7::PrbsGeneratorT<T> source(order,1,0.001,1000.0,V(-2),V(3));
        std::vector<unsigned> bits;
        std::size_t ones=0;
        for(std::size_t n=0;n<period;++n) {
            const V value=sample(source);
            require(value==V(-2)||value==V(3), "PRBS configured levels");
            bits.push_back(value==V(3)); ones+=bits.back();
        }
        require(ones==(1u<<(order-1)), "Maximal PRBS bit balance");
        std::vector<bool> seen(1u<<order);
        for(std::size_t n=0;n<period;++n) {
            unsigned word=0;
            for(unsigned k=0;k<order;++k) word=(word<<1)|bits[(n+k)%period];
            require(word!=0&&!seen[word], "Each nonzero PRBS window occurs exactly once per period");
            seen[word]=true;
            require(sample(source)==V(bits[n] ? 3 : -2), "PRBS repeats after its full period");
        }
    }
    s7::PrbsGeneratorT<T> slow(7,65,0.003), fast(7,65,0.001); // 3 and 1 samples at 1 kHz
    for(int n=0;n<50;++n) {
        const V expected=sample(fast);
        for(int k=0;k<3;++k) require(sample(slow)==expected, "PRBS bit hold and alternate seed");
    }
}

void registry() {
    auto& registry=s7::ElementRegistry::instance();
    s7::register_builtin_elements(registry);
    for (const char* type : {"TriangleGenerator","PulseGenerator","ImpulseGenerator","StepGenerator","ControlledOscillator","ChirpGenerator","PRBSGenerator"}) {
        for (const char* signal : {"F16","F32","F64","F128"}) {
            s7::Schema schema("registered_source");
            schema.set_rate(s7::Rate::from_hz(1000)); // document sources follow the schema's rate
            add(schema,"source",type,{{"type",signal}});
            if(std::string(type)=="ControlledOscillator") {
                add(schema,"frequency","Constant",{{"value",1}});
                schema.connect("frequency",0,"source",0);
            }
            require(s7::Validator::validate(schema).ok(), "Registry metadata, inference and defaults validate");
            s7::NodeRuntime runtime(s7::Compiler::compile(schema));
            runtime.step();
        }
    }
    // At 8 Hz the sweep advances phase by 1/8, then 2/8, then 3/8 per sample.
    s7::Schema generators("generator_settings");
    generators.set_rate(s7::Rate::from_hz(8));
    add(generators, "pulse", "ChirpGenerator", {{"waveform", "pulse"}, {"duty", 0.25},
        {"start_hz", 1}, {"end_hz", 3}, {"sweep_time", 0.25}, {"amplitude", 2}, {"offset", 3}});
    add(generators, "ramp", "ChirpGenerator", {{"waveform", "ramp"}, {"rise_fraction", 1},
        {"start_hz", 1}, {"end_hz", 3}, {"sweep_time", 0.25}});
    add(generators, "control", "Constant", {{"value", 0.5}});
    add(generators, "vco", "ControlledOscillator", {{"base_hz", 1}, {"sensitivity_hz_per_volt", 2}});
    add(generators, "sine", "AnalogOscillator", {{"frequency_hz", 2}, {"offset", 3}});
    generators.connect("control", 0, "vco", 0);
    s7::NodeRuntime generated(s7::Compiler::compile(generators));
    const double pulse[] = {5, 5, 1, 1, 5};
    const double ramp[] = {-1, -0.75, -0.25, 0.5, -0.75};
    const double sine[] = {0, 1, 0, -1, 0};
    for (std::size_t i = 0; i < std::size(pulse); ++i) {
        generated.step();
        require(generated.output_of<s7::SignalType::F64>("pulse") == pulse[i], "Sweep pulse duty and levels");
        require(generated.output_of<s7::SignalType::F64>("ramp") == ramp[i], "Sweep ramp phase and slope");
        require(std::abs(generated.output_of<s7::SignalType::F64>("vco") - sine[i]) < 1e-12, "VCO voltage-to-frequency law");
        require(std::abs(generated.output_of<s7::SignalType::F64>("sine") - 3 - sine[i]) < 1e-12, "Sine DC offset");
    }
    for (const auto& entry : {
        std::pair{"TriangleGenerator",boost::json::object{{"rise_fraction",1.1}}},
        {"PulseGenerator",{{"duty",-0.1}}},
        {"ChirpGenerator",{{"waveform","noise"}}},
        {"ChirpGenerator",{{"duty",-0.1}}},
        {"ChirpGenerator",{{"rise_fraction",1.1}}},
        {"StepGenerator",{{"start_sample",4}}},
        {"ChirpGenerator",{{"sweep_samples",1000}}},
        {"PRBSGenerator",{{"bit_samples",1}}},
        {"PWM",{{"period_samples",100}}},
        {"AnalogOscillator",{{"sample_rate_hz",1000}}},
        {"ImpulseGenerator",{{"start_time",-1}}},
        {"StepGenerator",{{"start_time",0.0005}}}, // half a sample at 1 kHz
        {"PRBSGenerator",{{"bit_time",0.0015}}},
        {"ControlledOscillator",{{"type","I32"}}}}) {
        s7::Schema schema("invalid");
        schema.set_rate(s7::Rate::from_hz(1000));
        add(schema,"source",entry.first,entry.second);
        require(!s7::Validator::validate(schema).ok(), "Invalid registry parameter is rejected");
    }
    for (const auto rate : {8, 16}) {
        s7::Schema timed("timed_step");
        timed.set_rate(s7::Rate::from_hz(rate));
        add(timed,"source","StepGenerator",{{"start_time",0.5}});
        s7::NodeRuntime runtime(s7::Compiler::compile(timed));
        for (int n=0;n<12;++n) {
            runtime.step();
            require(runtime.real_output_of("source")==(n<rate/2 ? 0 : 1), "Step at 0.5 s at both rates");
        }
    }
    // Rate-authoritative pins (built in C++) still conflict.
    s7::Schema mismatch("mismatched_rates");
    mismatch.add_element("source",[] { return std::make_unique<s7::ImpulseGenerator>(1.0,8.0,0.0); });
    mismatch.add_element("integral",[] { return std::make_unique<s7::EulerIntegrator>(0.25); });
    mismatch.connect("source",0,"integral",0);
    require(!s7::Validator::validate(mismatch).ok(), "Conflicting model rates rejected");
}
}

void adjusted_source_timings() {
    s7::Schema schema("timed sources");
    schema.set_rate(s7::Rate::from_hz(10));
    schema.add_element("step", [] { return std::make_unique<s7::StepGenerator>(0, 1, std::nullopt, .15); });
    schema.add_element("chirp", [] { return std::make_unique<s7::ChirpGenerator>(1, 2, .025, std::nullopt); });
    schema.add_element("prbs", [] { return std::make_unique<s7::PRBSGenerator>(7, 1, .025, std::nullopt); });
    rejects([&] { static_cast<void>(s7::Compiler::compile(schema)); });
    std::vector<s7::TimingAdjustment> adjustments;
    s7::NodeRuntime runtime(s7::Compiler::compile_with_timing_adjustments(schema, adjustments));
    require(adjustments.size() == 3, "Every adjusted source is reported");
    require(adjustments[0].element == "step" && adjustments[0].parameter == "start_time" && adjustments[0].samples == 2,
            "A tie moves to the later sample");
    require(adjustments[1].parameter == "sweep_time" && adjustments[1].samples == 1 &&
            adjustments[2].parameter == "bit_time" && adjustments[2].samples == 1,
            "Chirp and PRBS durations stay positive");
    for (int i = 0; i < 5; ++i) {
        runtime.step();
        require(runtime.output_of<s7::SignalType::F64>("step") == (i >= 2 ? 1 : 0),
                "The step uses the adjusted sample index");
    }
    rejects([&] { static_cast<void>(s7::Compiler::compile(schema)); });
}

int main() {
    try {
        waveforms<s7::SignalType::F16>(); waveforms<s7::SignalType::F32>();
        waveforms<s7::SignalType::F64>(); waveforms<s7::SignalType::F128>();
        vco<s7::SignalType::F16>(); vco<s7::SignalType::F32>();
        vco<s7::SignalType::F64>(); vco<s7::SignalType::F128>();
        integrate_delta<s7::SignalType::F16>(); integrate_delta<s7::SignalType::F32>();
        integrate_delta<s7::SignalType::F64>(); integrate_delta<s7::SignalType::F128>();
        rejects([] { s7::TriangleGenerator invalid(1,0,1,0); });
        rejects([] { s7::PulseGenerator invalid(0,1,1,1000,2); });
        rejects([] { s7::StepGenerator invalid(0,1,std::numeric_limits<double>::infinity()); });
        rejects([] { s7::ImpulseGeneratorT<s7::SignalType::F16> invalid(s7::float16_t(1),100000); });
        sweeps_and_prbs<s7::SignalType::F16>(); sweeps_and_prbs<s7::SignalType::F32>();
        sweeps_and_prbs<s7::SignalType::F64>(); sweeps_and_prbs<s7::SignalType::F128>();
        rejects([] {s7::ChirpGenerator bad(0,1,8,1000,1,0,0,s7::ChirpSweep::Logarithmic);});
        rejects([] {s7::ChirpGenerator bad(1,2,0.0);});
        rejects([] {s7::PRBSGenerator bad(8);});
        rejects([] {s7::PRBSGenerator bad(7,0);});
        rejects([] {s7::PRBSGenerator bad(7,128);});
        rejects([] {s7::PRBSGenerator bad(7,1,0.0);});
        rejects([] {s7::StepGenerator bad(0,1,1000.0,0.0005);}); // not a whole number of samples
        registry();
        binary128_waveforms();
        adjusted_source_timings();
        std::cout << "Sources: waveforms, VCO/chirp phase, maximal PRBS periods, delta integration, registry and validation passed\n";
    } catch(const std::exception& e) {std::cerr << e.what() << '\n';return 1;}
}
