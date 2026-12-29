// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <s7/core.hpp>
#include <s7/json_parse.hpp>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace json = boost::json;
using Wide = s7::float128_t;

struct Fixture {
    std::string id;
    Wide lower;
    Wide upper;
    Wide initial;
    bool charging;
};

enum class Method { Euler, Gauss, Trapezoid, RK4 };

Method read_method(std::string_view name)
{
    if (name == "Euler") return Method::Euler;
    if (name == "Gauss") return Method::Gauss;
    if (name == "Trapezoid") return Method::Trapezoid;
    if (name == "RK4") return Method::RK4;
    throw std::invalid_argument("Unknown method in experiment manifest");
}

struct Sample {
    Wide voltage;
    bool charging;
    bool drive;
    friend bool operator==(const Sample&, const Sample&) = default;
};

void require(bool ok, const std::string& context)
{
    if (!ok) throw std::runtime_error(context);
}

void emit(const json::object& value)
{
    std::cout << json::serialize(value) << '\n';
}

Wide fraction(const json::value& value)
{
    const auto& pair = value.as_array();
    return Wide(pair.at(0).as_int64()) / pair.at(1).as_int64();
}

Fixture read_fixture(const json::object& value)
{
    return {std::string(value.at("id").as_string()), fraction(value.at("lower")), fraction(value.at("upper")),
            fraction(value.at("initial")), value.at("charging").as_bool()};
}

template <typename T>
Fixture cast_fixture(Fixture f)
{
    f.lower = T(f.lower);
    f.upper = T(f.upper);
    f.initial = T(f.initial);
    return f;
}

// U is held across every stage, including the endpoint derivative.
template <typename T>
T rk4(T x, T u, T h)
{
    const T a = u - x;
    const T b = u - (x + h * a / 2);
    const T c = u - (x + h * b / 2);
    const T d = u - (x + h * c);
    return x + h * (a + 2 * b + 2 * c + d) / 6;
}

bool relay(const Fixture& f, Wide x, bool was_charging, bool inclusive = true)
{
    if (was_charging) return inclusive ? x < f.upper : x <= f.upper;
    return inclusive ? x <= f.lower : x < f.lower;
}

template <s7::SignalType Type>
s7::Schema graph(const Fixture& f, int rate, Method method, bool delayed, bool reverse)
{
    using V = s7::signal_storage_t<Type>;
    s7::Schema schema("rc_relaxation");
    schema.set_rate(s7::Rate::reduced(rate, 1));
    const auto add_capacitor = [&] {
        schema.add_element("capacitor", [=]() -> std::unique_ptr<s7::Element> {
            if (method == Method::Gauss) {
                return std::make_unique<s7::GaussLegendreIntegratorT<Type>>(std::nullopt, V(f.initial));
            }
            if (method == Method::Trapezoid) {
                return std::make_unique<s7::TrapezoidIntegratorT<Type>>(std::nullopt, V(f.initial));
            }
            return std::make_unique<s7::EulerIntegratorT<Type>>(std::nullopt, V(f.initial));
        });
    };
    const auto add_relay = [&] {
        schema.add_element("relay", [=] {
            return std::make_unique<s7::HysteresisRelayT<Type>>(V(f.lower), V(f.upper), 1, 0, !f.charging);
        });
    };
    const auto add_rhs = [&] {
        schema.add_element("rhs", [] { return std::make_unique<s7::AdderT<Type>>(std::vector<V>{1, -1}); });
    };
    const auto add_delay = [&] {
        if (delayed) schema.add_element("hold", [=] { return std::make_unique<s7::DelayT<Type>>(V(f.charging)); });
    };
    if (reverse) {
        add_delay();
        add_rhs();
        add_relay();
        add_capacitor();
    } else {
        add_capacitor();
        add_relay();
        add_rhs();
        add_delay();
    }
    schema.connect("capacitor", 0, "relay", 0);
    schema.connect("capacitor", 0, "rhs", 1);
    if (delayed) schema.connect("relay", 0, "hold", 0);
    schema.connect(delayed ? "hold" : "relay", 0, "rhs", 0);
    schema.connect("rhs", 0, "capacitor", 0);
    return schema;
}

template <s7::SignalType Type>
std::vector<Sample> run(const Fixture& f, int rate, Method method, bool delayed, int last, bool reverse = false)
{
    using V = s7::signal_storage_t<Type>;
    std::vector<Sample> samples;
    samples.reserve(last + 1);
    if (method == Method::RK4) {
        V x = V(f.initial);
        bool command = f.charging;
        for (int n = 0; n <= last; ++n) {
            const bool previous = command;
            command = relay(f, x, command);
            const bool drive = delayed ? previous : command;
            samples.push_back({x, command, drive});
            x = rk4(x, V(drive), V(1) / rate);
        }
        return samples;
    }

    s7::NodeRuntime runtime(s7::Compiler::compile(graph<Type>(f, rate, method, delayed, reverse)));
    for (int n = 0; n <= last; ++n) {
        runtime.step();
        require(runtime.step_count() == static_cast<std::uint64_t>(n + 1), "Incorrect publication index");
        const V command = runtime.template output_of<Type>("relay");
        const V drive = delayed ? runtime.template output_of<Type>("hold") : command;
        require((command == 0 || command == 1) && (drive == 0 || drive == 1), "Unexpected rail");
        samples.push_back({runtime.template output_of<Type>("capacitor"), command == 1, drive == 1});
    }
    return samples;
}

Wide discrete_gain(Method method, Wide h)
{
    if (method == Method::Euler) return h;
    if (method == Method::Gauss) return h / (1 + h / 2 + h * h / 12);
    if (method == Method::Trapezoid) return h / (1 + h / 2);
    return h * (1 - h * (Wide(1) / 2 - h * (Wide(1) / 6 - h / 24)));
}

std::vector<Sample> reference(const Fixture& f, int last, Wide gain, bool delayed)
{
    Wide x = f.initial;
    bool command = f.charging;
    std::vector<Sample> samples;
    samples.reserve(last + 1);
    for (int n = 0; n <= last; ++n) {
        const bool previous = command;
        command = relay(f, x, command);
        const bool drive = delayed ? previous : command;
        samples.push_back({x, command, drive});
        x += gain * (Wide(drive) - x);
    }
    return samples;
}

std::vector<int> edges(const std::vector<Sample>& samples, bool initial, bool applied)
{
    std::vector<int> result;
    for (std::size_t n = 0; n < samples.size(); ++n) {
        const bool next = applied ? samples[n].drive : samples[n].charging;
        if (next != initial) result.push_back(static_cast<int>(n));
        initial = next;
    }
    return result;
}

Wide crossing_time(Wide initial, Wide threshold, bool charging)
{
    const Wide rail(charging);
    return s7::math::log((rail - initial) / (rail - threshold));
}

json::object score(const Fixture& scenario, const Fixture& f, const std::vector<Sample>& actual,
                   int rate, Method method, bool delayed, Wide tolerance, Wide target)
{
    const int last = static_cast<int>(actual.size()) - 1;
    const Wide h = Wide(1) / rate;
    const Wide exact_gain = -s7::math::expm1(-h);
    const auto discrete = reference(f, last, discrete_gain(method, h), delayed);
    const auto sampled_exact = reference(f, last, exact_gain, delayed);
    Wide discrete_error{}, propagation_error{}, replay = f.initial;
    for (int n = 0; n <= last; ++n) {
        const auto& row = actual[n];
        const auto& expected = discrete[n];
        require(s7::math::isfinite(row.voltage), "Nonfinite capacitor voltage");
        if (row.charging != expected.charging || row.drive != expected.drive) {
            throw std::runtime_error("Sampled rail discrepancy at index " + std::to_string(n) +
                                     ", capacitor voltage " + s7::format_binary128(row.voltage) +
                                     ", recurrence voltage " + s7::format_binary128(expected.voltage) +
                                     ", previous rail " + std::to_string(n ? actual[n - 1].charging : f.charging) +
                                     ", thresholds " + s7::format_binary128(f.lower) + " " + s7::format_binary128(f.upper));
        }
        discrete_error = std::max(discrete_error, s7::math::abs(row.voltage - expected.voltage));
        propagation_error = std::max(propagation_error, s7::math::abs(row.voltage - replay));
        replay += exact_gain * (Wide(row.drive) - replay);
    }
    require(discrete_error < tolerance, "Discrete recurrence error budget exceeded");

    const auto commands = edges(actual, f.charging, false);
    const auto applied = edges(actual, f.charging, true);
    const auto exact_applied = edges(sampled_exact, f.charging, true);
    require(!applied.empty() && !exact_applied.empty(), "Missing rail transition");
    require(commands.size() == applied.size() || (delayed && commands.size() == applied.size() + 1 && commands.back() == last),
            "Command and applied edge counts disagree");
    Wide overshoot{}, accumulated_phase{};
    const Wide first_ideal = crossing_time(scenario.initial, scenario.charging ? scenario.upper : scenario.lower, scenario.charging);
    const Wide up = crossing_time(scenario.lower, scenario.upper, true);
    const Wide down = crossing_time(scenario.upper, scenario.lower, false);
    Wide ideal = first_ideal;
    for (std::size_t i = 0; i < applied.size(); ++i) {
        const int n = applied[i];
        require(n == commands[i] + int(delayed), "Unexpected command-to-rail latency");
        require(i == 0 || n - applied[i - 1] >= rate / 4, "Rail chatter");
        const auto& command = actual[commands[i]];
        const Wide threshold = command.charging ? f.lower : f.upper;
        overshoot = std::max(overshoot, s7::math::abs(command.voltage - threshold));
        accumulated_phase = std::max(accumulated_phase, s7::math::abs(n * h - ideal));
        ideal += command.charging ? up : down;
    }
    const auto cycles = (applied.size() - 1) / 2;
    require(cycles > 0, "Too few cycles to measure the period");
    const Wide mean_period = (applied[2 * cycles] - applied.front()) * h / cycles;
    json::array rail_indices;
    for (const auto n : applied) rail_indices.emplace_back(n);
    return {{"cycles", cycles}, {"first_command_index", commands.front()}, {"first_rail_index", applied.front()},
            {"rail_indices", std::move(rail_indices)},
            {"first_ideal_s", double(first_ideal)}, {"first_edge_meets_target", s7::math::abs(applied.front() * h - first_ideal) < target},
            {"first_exact_sampling_s", double((exact_applied.front() - int(delayed)) * h - first_ideal)},
            {"first_integration_shift_s", double((applied.front() - exact_applied.front()) * h)},
            {"rail_delay_s", double(int(delayed) * h)}, {"ideal_period_s", double(up + down)},
            {"period_bias_s", double(mean_period - (up + down))}, {"max_paired_phase_error_s", double(accumulated_phase)},
            {"max_guard_overshoot_v", double(overshoot)}, {"max_discrete_error_v", double(discrete_error)},
            {"max_held_rail_propagation_error_v", double(propagation_error)}};
}

// A one-way source for replaying the measured rail sequence on every step.
template <s7::SignalType Type>
class RailSequence final : public s7::Element {
public:
    explicit RailSequence(const std::vector<Sample>& samples)
        : Element("RailSequence", true), samples_(samples)
    {
        register_output(0, "out", Type, &out_);
    }

    void step() override { out_ = samples_.at(index_++).drive; }

private:
    const std::vector<Sample>& samples_;
    std::size_t index_ = 0;
    s7::signal_storage_t<Type> out_{};
};

template <s7::SignalType Type>
void compare_replay(const Fixture& f, int rate, const std::vector<Sample>& samples,
                    std::string_view width, Wide tolerance)
{
    using V = s7::signal_storage_t<Type>;
    s7::Schema schema("prescribed_rc_rails");
    schema.set_rate(s7::Rate::reduced(rate, 1));
    schema.add_element("source", [&samples] { return std::make_unique<RailSequence<Type>>(samples); });
    schema.add_element("capacitor", [&f] {
        return std::make_unique<s7::GaussLegendreIntegratorT<Type>>(std::nullopt, V(f.initial));
    });
    schema.add_element("rhs", [] { return std::make_unique<s7::AdderT<Type>>(std::vector<V>{1, -1}); });
    schema.connect("source", 0, "rhs", 0);
    schema.connect("capacitor", 0, "rhs", 1);
    schema.connect("rhs", 0, "capacitor", 0);
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    const Wide h = Wide(1) / rate;
    const Wide exact_gain = -s7::math::expm1(-h);
    const Wide gauss_gain = discrete_gain(Method::Gauss, h);
    Wide analytic = f.initial;
    Wide discrete = f.initial;
    V control = V(f.initial);
    Wide gauss_error{}, control_error{}, gauss_discrete_error{};
    for (std::size_t n = 0; n < samples.size(); ++n) {
        runtime.step();
        const Wide voltage = runtime.template output_of<Type>("capacitor");
        const bool rail = samples[n].drive;
        require(runtime.step_count() == n + 1 && runtime.template output_of<Type>("source") == V(rail),
                "Replay changed a recorded rail index");
        require(s7::math::isfinite(voltage) && s7::math::isfinite(control), "Nonfinite replay voltage");
        gauss_error = std::max(gauss_error, s7::math::abs(voltage - analytic));
        control_error = std::max(control_error, s7::math::abs(Wide(control) - analytic));
        gauss_discrete_error = std::max(gauss_discrete_error, s7::math::abs(voltage - discrete));
        analytic += exact_gain * (Wide(rail) - analytic);
        discrete += gauss_gain * (Wide(rail) - discrete);
        control = rk4(control, V(rail), V(h));
    }
    require(gauss_discrete_error < tolerance, "Gauss rail-replay recurrence error budget exceeded");
    emit({{"check", "propagation-replay"}, {"case", f.id}, {"width", width}, {"rate_hz", rate},
          {"publications", samples.size()}, {"gauss_error_v", double(gauss_error)}, {"rk4_error_v", double(control_error)},
          {"gauss_discrete_error_v", double(gauss_discrete_error)}});
}

template <s7::SignalType Type>
void boundary_cases(const json::object& boundary, std::string_view width)
{
    using V = s7::signal_storage_t<Type>;
    const int rate = static_cast<int>(boundary.at("rate_hz").as_int64());
    const auto small = s7::math::ldexp(Wide(1), static_cast<int>(boundary.at("offset_bit").as_int64()));
    for (const bool charging : {true, false}) {
        Fixture f{"tie", fraction(boundary.at("lower")), fraction(boundary.at("upper")), 0, charging};
        const Wide threshold = charging ? f.upper : f.lower;
        for (const int side : {-1, 0, 1}) {
            f.initial = V(threshold + side * small);
            const bool switches = side == 0 || Type == s7::SignalType::F64 || (charging ? side > 0 : side < 0);
            const auto direct = run<Type>(f, rate, Method::Euler, false, 1);
            const auto delayed = run<Type>(f, rate, Method::Euler, true, 1);
            const bool expected = switches ? !charging : charging;
            require(direct[0] == Sample{f.initial, expected, expected}, "Direct tie or threshold offset misclassified");
            require(delayed[0] == Sample{f.initial, expected, charging} && delayed[1].drive == expected,
                    "Command must take effect one publication later with the delay");
            require(direct[1].voltage == f.initial + (Wide(expected) - f.initial) / rate,
                    "First interval did not use the current relay rail");
            if (side == 0) {
                require(relay(f, f.initial, charging, false) != direct[0].charging, "Strict comparison fault escaped");
                require(delayed[0].drive != direct[0].drive, "Inserted delay fault escaped");
            }
        }
    }
    emit({{"check", "ties-offsets-and-fault-controls"}, {"width", width}, {"status", "passed"}});
}

template <s7::SignalType Type>
void verify(const json::object& manifest, std::string_view width)
{
    using V = s7::signal_storage_t<Type>;
    const auto& checks = manifest.at("checks").as_object();
    const auto tolerance = Wide(checks.at(Type == s7::SignalType::F128 ? "discrete_error_f128_v" : "discrete_error_f64_v").as_double());
    const auto target = Wide(checks.at("first_applied_edge_target_s").as_double());
    const int horizon = static_cast<int>(manifest.at("horizon_s").as_int64());
    boundary_cases<Type>(manifest.at("boundary").as_object(), width);
    for (const auto& entry : manifest.at("cases").as_array()) {
        const auto scenario = read_fixture(entry.as_object());
        const auto f = cast_fixture<V>(scenario);
        const auto rejection = s7::Validator::validate(graph<Type>(f, 32, Method::Gauss, false, false));
        require(!rejection.ok() && std::ranges::any_of(rejection.errors, [](const auto& error) {
            return error.contains("HysteresisRelay") && error.contains("change its history");
        }), "Direct Gauss feedback should reject the history-dependent trial");
        for (const auto& config : manifest.at("methods").as_array()) {
            const auto name = config.as_object().at("name").as_string();
            const auto method = read_method(name);
            const auto delay = config.as_object().at("delay_samples").as_int64();
            require(delay == 0 || delay == 1, "Unsupported relay delay in manifest");
            const bool delayed = delay == 1;
            for (const auto& rate_value : manifest.at("rates_hz").as_array()) {
                const int rate = static_cast<int>(rate_value.as_int64());
                const std::string label = f.id + " " + std::string(width) + " " + std::string(name) + " " +
                                          std::to_string(rate) + " Hz, delay " + std::to_string(delayed);
                try {
                    if (method == Method::Gauss && delayed) {
                        const auto rejected = s7::Validator::validate(graph<Type>(f, rate, method, delayed, false));
                        require(!rejected.ok() && std::ranges::any_of(rejected.errors, [](const auto& error) {
                            return error.contains("crosses method or region through 'hold'");
                        }), "Expected Gauss and the delay to belong to incompatible regions");
                        emit({{"case", f.id}, {"width", width}, {"method", name}, {"rate_hz", rate},
                              {"delay_samples", delay}, {"status", "unsupported"}, {"error", rejected.errors.front()}});
                        continue;
                    }
                    const auto samples = run<Type>(f, rate, method, delayed, horizon * rate);
                    if (method != Method::RK4) {
                        require(samples == run<Type>(f, rate, method, delayed, horizon * rate, true),
                                "Fresh reversed declaration changed publications");
                    }
                    auto result = score(scenario, f, samples, rate, method, delayed, tolerance, target);
                    require(result.at("cycles").as_uint64() >=
                                static_cast<std::uint64_t>(checks.at("minimum_complete_pairs").as_int64()),
                            "Insufficient complete cycles");
                    if (f.id == "symmetric" && (rate == 8 || rate == 512)) {
                        require(result.at("first_edge_meets_target").as_bool() == (rate == 512),
                                "First-edge timing control did not distinguish the coarse and fine grids");
                    }
                    result["case"] = f.id;
                    result["width"] = width;
                    result["method"] = name;
                    result["rate_hz"] = rate;
                    result["delay_samples"] = int(delayed);
                    emit(result);
                    if (method == Method::Trapezoid && delayed) {
                        compare_replay<Type>(f, rate, samples, width, tolerance);
                    }
                } catch (const std::exception& failure) {
                    throw std::runtime_error(label + ": " + failure.what());
                }
            }
        }
    }
    emit({{"check", "direct-gauss-relay-feedback"}, {"width", width}, {"status", "rejected-as-expected"}});
}
} // namespace

int main(int argc, char** argv) try
{
    if (argc != 2) throw std::invalid_argument("Usage: s7-hybrid-relaxation RELAXATION.json");
    std::ifstream input(argv[1]);
    if (!input) throw std::runtime_error("Could not open the experiment manifest");
    const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    const auto plan = s7::parse_json(text);
    const auto& manifest = plan.as_object();
    require(manifest.at("version").as_int64() == 3 && manifest.at("time_constant_s").as_int64() == 1 &&
            manifest.at("rails_v").as_array() == json::array{0, 1}, "Unsupported manifest equations");
    verify<s7::SignalType::F64>(manifest, "F64");
    verify<s7::SignalType::F128>(manifest, "F128");
    return 0;
} catch (const std::exception& failure) {
    std::cerr << failure.what() << '\n';
    return 1;
}
