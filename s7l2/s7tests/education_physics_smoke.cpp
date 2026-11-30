// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// FN07–FN10: each saved diagram runs through the production loader, validator,
// compiler and runtime; every observed sample is compared with the independent
// closed forms of education_physics_reference.hpp, then each lesson's
// variation, physical envelope and failure case is checked.
#include "diagram_harness.hpp"
#include "education_assets.hpp"
#include "education_physics_reference.hpp"
#include <s7/schema_library.hpp>
#include <iostream>

namespace {
using namespace s7tests::education;
using Document = boost::json::object;
using Trace = std::vector<std::vector<double>>;
void require(bool ok, const std::string& what) { if (!ok) throw std::runtime_error(what); }

Document load(const PhysicsLab& lab)
{
    return s7tests::read_json_object(s7tests::education_diagram_path(S7_PHYSICS_LABS_DIR, lab.file + ".s7diagram"));
}
boost::json::object& element(Document& doc, const std::string& id)
{
    for (auto& e : doc.at("schema").at("elements").as_array()) if (e.at("id").as_string() == id) return e.as_object();
    throw std::runtime_error("Missing element " + id);
}
void rate(Document& doc, double h)
{
    doc["dt"] = h;
    s7::configure_schema_discretization(doc.at("schema"), h);
}

// Channels are "id" (port 0) except the symplectic integrator's two outputs.
std::vector<s7::ProbePoint> probes_of(const PhysicsLab& lab)
{
    std::vector<s7::ProbePoint> probes;
    for (const auto& name : lab.outputs) probes.push_back({name, 0});
    if (lab.id == "FN08") probes.insert(probes.begin() + 3, s7::ProbePoint{"symplectic", 1});
    return probes;
}

Trace run(const PhysicsLab& lab, const Document& doc)
{
    const double h = doc.at("dt").to_number<double>();
    auto schema = s7::SchemaLibraryLoader::build_schema(doc.at("schema"));
    schema.set_rate(s7::Rate::from_seconds(h));
    require(s7::Validator::validate(schema).ok(), lab.id + " production validation");
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    runtime.set_model_time_rate(s7::Rate::from_seconds(h));
    s7::ObservationService observe(runtime);
    const auto probes = probes_of(lab);
    const auto count = static_cast<int>(std::floor(lab.seconds / h + 1e-10));
    Trace trace;
    for (int n = 0; n < count; ++n) {
        runtime.step();
        const auto snapshot = observe.snapshot(probes);
        require(snapshot.step == std::size_t(n + 1), "step count");
        require(std::abs(*snapshot.model_time_seconds - (n + 1) * h) < 1e-12, "sample timestamp");
        std::vector<double> row;
        for (std::size_t i = 0; i < probes.size(); ++i) {
            const double value = snapshot.samples[i].to_display_double();
            require(std::isfinite(value), lab.id + " finite output");
            row.push_back(value);
        }
        trace.push_back(std::move(row));
    }
    return trace;
}

void close(double actual, double reference, double tolerance, const std::string& what)
{
    require(std::abs(actual - reference) <= tolerance * std::max(1.0, std::abs(reference)),
            what + ": " + std::to_string(actual) + " vs " + std::to_string(reference));
}

void fn07(const PhysicsLab& lab)
{
    auto doc = load(lab);
    const auto check = [&](const Trace& trace, double h, double circuit_b, double spring_b) {
        for (std::size_t n = 0; n < trace.size(); ++n) {
            const auto circuit = analogy_discrete(int(n), h, circuit_b), spring = analogy_discrete(int(n), h, spring_b);
            close(trace[n][0], circuit[0], 1e-10, "FN07 charge n=" + std::to_string(n));
            close(trace[n][1], circuit[1], 1e-10, "FN07 current n=" + std::to_string(n));
            close(trace[n][2], spring[0], 1e-10, "FN07 displacement n=" + std::to_string(n));
            close(trace[n][3], spring[1], 1e-10, "FN07 velocity n=" + std::to_string(n));
        }
    };
    const auto baseline = run(lab, doc);
    check(baseline, .01, .5, .5);
    for (const auto& row : baseline) require(row[0] == row[2] && row[1] == row[3], "FN07 the circuit and the spring give identical numbers");
    // Physical envelope and first-order refinement against the continuous step response.
    const auto error = [](const Trace& trace, double h) {
        double worst = 0;
        for (std::size_t n = 0; n < trace.size(); ++n) worst = std::max(worst, std::abs(trace[n][0] - analogy_continuous(n * h, .5)[0]));
        return worst;
    };
    auto fine_doc = load(lab);
    rate(fine_doc, .005);
    const auto fine = run(lab, fine_doc);
    check(fine, .005, .5, .5);
    const double coarse_error = error(baseline, .01), fine_error = error(fine, .005);
    require(coarse_error < .02 && coarse_error / fine_error > 1.8 && coarse_error / fine_error < 2.2, "FN07 first-order refinement");
    // R = 2 Ω in the circuit only: the analogy needs b = 2 N·s/m too.
    element(doc, "circuit_rate_of_change")["params"].as_object()["weights"] = boost::json::array{1, -2, -4};
    const auto changed = run(lab, doc);
    check(changed, .01, 2, .5);
    require(std::abs(changed[100][0] - changed[100][2]) > 1e-3, "FN07 a changed resistance breaks the match");
    std::cout << "FN07 discrete agreement 1e-10; physical errors " << coarse_error << ", " << fine_error << '\n';
}

void fn08(const PhysicsLab& lab)
{
    auto doc = load(lab);
    const auto check = [&](const Trace& trace, double h) {
        double symplectic_band = 0;
        for (std::size_t n = 0; n < trace.size(); ++n) {
            const auto e = oscillator("euler", int(n), h), s = oscillator("symplectic", int(n), h), t = oscillator("trapezoid", int(n), h);
            const auto tag = " n=" + std::to_string(n);
            close(trace[n][0], e[0], 1e-10, "FN08 Euler x" + tag);
            close(trace[n][1], e[1], 1e-10, "FN08 Euler v" + tag);
            close(trace[n][2], s[0], 1e-10, "FN08 symplectic x" + tag);
            close(trace[n][3], s[1], 1e-10, "FN08 symplectic v" + tag);
            close(trace[n][4], t[0], 1e-9, "FN08 trapezoid x" + tag);
            close(trace[n][5], t[1], 1e-9, "FN08 trapezoid v" + tag);
            close(trace[n][6], .5 * std::pow(1 + h * h, double(n)), 1e-10, "FN08 Euler energy grows by (1+h²) per step" + tag);
            close(trace[n][7], .5 * (s[0] * s[0] + s[1] * s[1]), 1e-10, "FN08 symplectic energy" + tag);
            close(trace[n][8], .5, 1e-9, "FN08 trapezoid energy is conserved" + tag);
            const double x = trace[n][2], v = trace[n][3];
            close(x * x + v * v - h * x * v, 1, 1e-10, "FN08 symplectic invariant x²+v²−hxv" + tag);
            symplectic_band = std::max(symplectic_band, std::abs(trace[n][7] - .5));
        }
        return symplectic_band;
    };
    const double band = check(run(lab, doc), .1);
    require(band > 0 && band < .1 * .5, "FN08 the symplectic energy oscillates within h·E of the exact value");
    rate(doc, .2);
    const auto coarse = run(lab, doc);
    const double coarse_band = check(coarse, .2);
    close(coarse.back()[6], .5 * std::pow(1.04, 99), 1e-10, "FN08 at h = 0.2 s the Euler energy reaches 0.5·1.04^99 J");
    require(coarse_band > band, "FN08 a larger step widens the symplectic band");
    std::cout << "FN08 Euler energy " << .5 * std::pow(1.01, 199) << " J at the end; symplectic band " << band << " J, at h = 0.2 s "
              << coarse_band << " J\n";
}

void fn09(const PhysicsLab& lab)
{
    auto doc = load(lab);
    const auto trace = run(lab, doc);
    for (std::size_t n = 0; n < trace.size(); ++n) {
        close(trace[n][0], feedback_delay(int(n)), 1e-15, "FN09 delay in the feedback path n=" + std::to_string(n));
        close(trace[n][1], input_delay(int(n)), 1e-15, "FN09 delay before the loop n=" + std::to_string(n));
    }
    // Removing the loop's only memory leaves y = u + 0.5 y: no step order exists.
    auto algebraic = load(lab);
    auto& connections = algebraic.at("schema").at("connections").as_array();
    for (auto& c : connections) {
        auto& o = c.as_object();
        if (o.at("from_element") == "memory_a") o["from_element"] = "sum_a";
    }
    auto& elements = algebraic.at("schema").at("elements").as_array();
    for (std::size_t i = 0; i < elements.size(); ++i) {
        if (elements[i].at("id") == "memory_a") { elements.erase(elements.begin() + static_cast<std::ptrdiff_t>(i)); break; }
    }
    for (std::size_t i = 0; i < connections.size(); ++i) {
        if (connections[i].at("to_element") == "memory_a") { connections.erase(connections.begin() + static_cast<std::ptrdiff_t>(i)); break; }
    }
    auto schema = s7::SchemaLibraryLoader::build_schema(algebraic.at("schema"));
    schema.set_rate(s7::Rate::from_seconds(1));
    const auto result = s7::Validator::validate(schema);
    require(!result.ok(), "FN09 a loop without causal memory is refused");
    std::cout << "FN09 exact sequences; the memoryless loop is refused: " << result.errors.front() << '\n';
}

void fn10(const PhysicsLab& lab)
{
    constexpr double tau = .1, hz = 2;
    const auto set_zoh = [](Document& doc, double h) {
        rate(doc, h);
        const double p = std::exp(-h / tau);
        element(doc, "zoh_pole")["params"].as_object()["factor"] = p;
        element(doc, "zoh_in")["params"].as_object()["factor"] = 1 - p;
    };
    const auto errors = [&](double h) {
        auto doc = load(lab);
        set_zoh(doc, h);
        const auto trace = run(lab, doc);
        const double theta = 2 * std::numbers::pi * hz * h, p = std::exp(-h / tau), q = 1 - h / tau;
        double zoh_physical = 0, euler_physical = 0;
        for (std::size_t n = 0; n < trace.size(); ++n) {
            const auto tag = " n=" + std::to_string(n);
            close(trace[n][0], std::sin(theta * double(n)), 1e-12, "FN10 source sin(2π f n h)" + tag);
            close(trace[n][1], driven_first_order(int(n), p, 1 - p, theta), 1e-10, "FN10 ZOH model" + tag);
            close(trace[n][2], driven_first_order(int(n), q, h / tau, theta), 1e-10, "FN10 forward Euler" + tag);
            zoh_physical = std::max(zoh_physical, std::abs(trace[n][1] - rc_continuous(n * h)));
            euler_physical = std::max(euler_physical, std::abs(trace[n][2] - rc_continuous(n * h)));
        }
        return std::pair{zoh_physical, euler_physical};
    };
    const auto [zoh_coarse, euler_coarse] = errors(.01);
    const auto [zoh_fine, euler_fine] = errors(.005);
    require(zoh_coarse / zoh_fine > 1.7 && euler_coarse / euler_fine > 1.7, "FN10 both models converge to the circuit");
    const auto [zoh_slow, euler_slow] = errors(.05);
    require(euler_slow > euler_coarse && zoh_slow > zoh_coarse, "FN10 a slower rate is a worse approximation");
    // The guide's finding: the ZOH model has the exact pole but assumes a held
    // input; for a sine its half-sample lag costs more than Euler's pole error.
    require(euler_coarse < zoh_coarse && euler_fine < zoh_fine && euler_slow < zoh_slow,
            "FN10 forward Euler is closer to the circuit than the ZOH model at each rate");
    std::cout << "FN10 physical errors at h = 0.01/0.005/0.05 s: ZOH " << zoh_coarse << "/" << zoh_fine << "/" << zoh_slow
              << ", Euler " << euler_coarse << "/" << euler_fine << "/" << euler_slow << '\n';
}
} // namespace

int main()
try {
    s7::register_builtin_elements(s7::ElementRegistry::instance());
    for (const auto& lab : physics_labs) {
        if (lab.id == "FN07") fn07(lab);
        else if (lab.id == "FN08") fn08(lab);
        else if (lab.id == "FN09") fn09(lab);
        else fn10(lab);
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
