// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// CT09–CT14: each saved diagram runs through the production loader, validator,
// compiler and runtime. Every output of every element is compared, sample by
// sample, with the independent records of education_state_space_reference.hpp.
// The scipy design values written into the diagrams and the design fixture are
// recomputed here without scipy (closed-form ZOH, Ackermann, Riccati iteration,
// Jury bounds, normal equations). Each lesson's variation and failure case is
// run as well.
#include "diagram_harness.hpp"
#include "education_assets.hpp"
#include "education_state_space_reference.hpp"
#include <s7/schema_library.hpp>
#include <iostream>

namespace {
using namespace s7tests::education;
using Document = boost::json::object;
using ss::Record;
void require(bool ok, const std::string& what) { if (!ok) throw std::runtime_error(what); }

const StateSpaceLab& lab_of(const std::string& id)
{
    for (const auto& lab : state_space_labs) if (lab.id == id) return lab;
    throw std::runtime_error("Unknown lab " + id);
}
Document load(const StateSpaceLab& lab)
{
    return s7tests::read_json_object(s7tests::education_diagram_path(S7_STATE_SPACE_LABS_DIR, lab.file + ".s7diagram"));
}
const boost::json::value& fixture()
{
    static const boost::json::value f = s7tests::read_json_object(S7_STATE_SPACE_DESIGN_FIXTURE);
    return f;
}
const boost::json::value& at(const boost::json::value& v, std::initializer_list<std::string_view> path)
{
    const boost::json::value* p = &v;
    for (const auto key : path) p = &p->as_object().at(key);
    return *p;
}
const boost::json::value& design(std::initializer_list<std::string_view> path) { return at(fixture(), path); }
double num(const boost::json::value& v) { return v.to_number<double>(); }
boost::json::object& params(Document& doc, const std::string& id)
{
    for (auto& e : doc.at("schema").at("elements").as_array())
        if (e.at("id").as_string() == id) return e.as_object()["params"].as_object();
    throw std::runtime_error("Missing element " + id);
}
const boost::json::value& param(Document& doc, const std::string& id, const std::string& name) { return params(doc, id).at(name); }
boost::json::array matrix(const ss::M2& m)
{
    boost::json::array rows;
    for (const auto& row : m) rows.push_back(boost::json::array{row[0], row[1]});
    return rows;
}
boost::json::array column(const ss::V2& v)
{
    boost::json::array rows;
    for (const double x : v) rows.push_back(boost::json::array{x});
    return rows;
}

void close(double actual, double reference, double tolerance, const std::string& what)
{
    require(std::abs(actual - reference) <= tolerance * std::max(1.0, std::abs(reference)),
            what + ": " + std::to_string(actual) + " vs " + std::to_string(reference));
}

// Every output of every element: StateSpace has one port per output name.
std::vector<s7::ProbePoint> probes_of(const Document& doc)
{
    std::vector<s7::ProbePoint> probes;
    for (const auto& e : doc.at("schema").at("elements").as_array()) {
        const std::string id(e.at("id").as_string());
        const auto ports = e.at("type") == "StateSpace" ? e.at("params").at("output_names").as_array().size() : std::size_t(1);
        for (std::size_t p = 0; p < ports; ++p) probes.push_back({id, p});
    }
    return probes;
}

Record run(const StateSpaceLab& lab, const Document& doc)
{
    const double h = doc.at("dt").to_number<double>();
    auto schema = s7::SchemaLibraryLoader::build_schema(doc.at("schema"));
    schema.set_rate(s7::Rate::from_seconds(h));
    const auto validation = s7::Validator::validate(schema);
    require(validation.ok(), lab.id + " production validation" + (validation.errors.empty() ? "" : ": " + validation.errors.front()));
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    runtime.set_model_time_rate(s7::Rate::from_seconds(h));
    s7::ObservationService observe(runtime);
    const auto probes = probes_of(doc);
    Record record;
    for (int n = 0; n < state_space_steps(lab); ++n) {
        runtime.step();
        const auto snapshot = observe.snapshot(probes);
        require(snapshot.step == std::size_t(n + 1), "step count");
        require(std::abs(*snapshot.model_time_seconds - (n + 1) * h) < 1e-9, "sample timestamp");
        for (std::size_t i = 0; i < probes.size(); ++i) {
            const double value = snapshot.samples[i].to_display_double();
            require(std::isfinite(value), lab.id + " finite output");
            auto& ports = record[probes[i].element_id];
            if (ports.size() <= probes[i].port) ports.resize(probes[i].port + 1);
            ports[probes[i].port].push_back(value);
        }
    }
    return record;
}

// Every recorded element, port and sample against the reference record.
void compare(const Record& actual, const Record& reference, double tolerance, const std::string& what)
{
    for (const auto& [element, ports] : actual) {
        const auto it = reference.find(element);
        require(it != reference.end(), what + ": no reference for " + element);
        for (std::size_t p = 0; p < ports.size(); ++p)
            for (std::size_t n = 0; n < ports[p].size(); ++n)
                close(ports[p][n], it->second.at(p).at(n), tolerance,
                      what + " " + element + ":" + std::to_string(p) + " n=" + std::to_string(n));
    }
}
const std::vector<double>& trace(const Record& r, const std::string& element, std::size_t port = 0) { return r.at(element).at(port); }

// The edit the Studio test makes, applied to the document, against the reference.
void studio_edit(const StateSpaceLab& lab)
{
    auto doc = load(lab);
    const auto edit = state_space_edit(lab.id);
    params(doc, edit.element)[edit.parameter] = edit.value;
    compare(run(lab, doc), state_space_record(lab.id, state_space_steps(lab), {{edit.element + "." + edit.parameter, edit.value}}), 1e-9,
            lab.id + " Studio edit");
}

void ct09()
{
    const auto& lab = lab_of("CT09");
    auto doc = load(lab);
    const auto motor = ss::motor_zoh(ss::motor_tau, ss::motor_gain, ss::h);
    const double a = motor.A[1][1], b = motor.B[1];
    close(num(design({"ct09", "a"})), a, 1e-12, "CT09 scipy a = e^(-h/τ)");
    close(num(design({"ct09", "b"})), b, 1e-12, "CT09 scipy b = K(1 - a)");
    for (const auto* id : {"motor_prbs", "motor_step", "motor_rest"}) {
        close(num(param(doc, id, "A").at(0).at(0)), a, 1e-12, std::string("CT09 ") + id + " a");
        close(num(param(doc, id, "B").at(0).at(0)), b, 1e-12, std::string("CT09 ") + id + " b");
    }
    const auto baseline = run(lab, doc);
    compare(baseline, ss::ct09(state_space_steps(lab)), 1e-12, "CT09");
    // The student's fit, from the recorded samples only.
    const auto prbs = ss::fit(trace(baseline, "motor_prbs"), trace(baseline, "prbs"));
    const auto step = ss::fit(trace(baseline, "motor_step"), trace(baseline, "step"));
    const auto rest = ss::fit(trace(baseline, "motor_rest"), trace(baseline, "hold"));
    close(prbs.a, a, 1e-9, "CT09 PRBS fit a"); close(prbs.b, b, 1e-9, "CT09 PRBS fit b");
    close(step.a, a, 1e-9, "CT09 step fit a"); close(step.b, b, 1e-9, "CT09 step fit b");
    const auto& lstsq = design({"ct09", "fits", "prbs", "estimate"}).as_array();
    close(num(lstsq.at(0)), prbs.a, 1e-9, "CT09 numpy lstsq a"); close(num(lstsq.at(1)), prbs.b, 1e-9, "CT09 numpy lstsq b");
    require(step.condition > 10 * prbs.condition, "CT09 the step record is worse conditioned than the PRBS record");
    require(!(rest.condition < 1e12), "CT09 the record at rest cannot separate a from b");
    require(design({"ct09", "fits", "rest", "rank"}).to_number<int>() == 1, "CT09 numpy finds rank 1 at rest");
    // The wrong Euler guess (0.8, 0.4) fits the uninformative record perfectly.
    const auto& y = trace(baseline, "motor_rest");
    for (std::size_t n = 0; n + 1 < y.size(); ++n) close(.8 * y[n] + .4, y[n + 1], 1e-12, "CT09 Euler guess fits the rest record");
    double guess_residual = 0;
    for (const double r : trace(baseline, "residual")) guess_residual = std::max(guess_residual, std::abs(r));
    require(guess_residual > 1e-2, "CT09 the Euler guess leaves a PRBS residual");
    // Enter the true values: the residual vanishes from n = 1.
    params(doc, "a_hat")["factor"] = a;
    params(doc, "b_hat")["factor"] = b;
    const auto fitted = run(lab, doc);
    compare(fitted, ss::ct09(state_space_steps(lab), {{"a_hat.factor", a}, {"b_hat.factor", b}}), 1e-12, "CT09 fitted");
    for (std::size_t n = 1; n < trace(fitted, "residual").size(); ++n) close(trace(fitted, "residual")[n], 0, 1e-12, "CT09 fitted residual");
    studio_edit(lab);
    std::cout << "CT09 fits: PRBS condition " << prbs.condition << ", step " << step.condition << ", rest " << rest.condition << '\n';
}

void ct10()
{
    const auto& lab = lab_of("CT10");
    auto doc = load(lab);
    const auto m = ss::thermal_modes();
    for (int i = 0; i < 2; ++i) {
        close(num(design({"ct10", "eigenvalues"}).at(i)), m.lambda[i], 1e-12, "CT10 eigenvalue");
        close(num(design({"ct10", "beta"}).at(i)), m.beta[i], 1e-12, "CT10 modal input");
        close(num(design({"ct10", "B"}).at(i)), m.B[i], 1e-12, "CT10 B");
        for (int j = 0; j < 2; ++j) close(num(design({"ct10", "A"}).at(i).at(j)), m.A[i][j], 1e-12, "CT10 A = V diag(λ) V⁻¹");
        const auto& weights = param(doc, i == 0 ? "next_T1" : "next_T2", "weights").as_array();
        close(num(weights.at(0)), m.A[i][0], 1e-12, "CT10 network weight"); close(num(weights.at(1)), m.A[i][1], 1e-12, "CT10 network weight");
        close(num(weights.at(2)), m.B[i], 1e-12, "CT10 network input weight");
        close(num(param(doc, "block", "A").at(i).at(i)), m.A[i][i], 1e-12, "CT10 StateSpace A");
    }
    const auto eig = ss::eigenvalues(m.A);
    close(eig[0].real(), m.lambda[0], 1e-12, "CT10 λ₁ of A"); close(eig[1].real(), m.lambda[1], 1e-12, "CT10 λ₂ of A");
    const auto baseline = run(lab, doc);
    const int count = state_space_steps(lab);
    compare(baseline, ss::ct10(count), 1e-12, "CT10");
    for (int n = 0; n < count; ++n) {
        close(trace(baseline, "common")[n], ss::mode(0, n, 1, .5), 1e-12, "CT10 closed-form common mode");
        close(trace(baseline, "difference")[n], ss::mode(1, n, 1, .5), 1e-12, "CT10 closed-form difference mode");
        close(trace(baseline, "residual")[n], 0, 1e-12, "CT10 superposition residual");
    }
    // Forward Euler I + hA_c: right eigenvectors, wrong modes.
    auto euler = load(lab);
    params(euler, "next_T1")["weights"] = boost::json::array{.89, .1, .1};
    params(euler, "next_T2")["weights"] = boost::json::array{.1, .89, 0.0};
    const auto drifted = run(lab, euler);
    compare(drifted, ss::ct10(count, {}, ss::ThermalCase{{{{.89, .1}, {.1, .89}}}, {.1, 0}}), 1e-12, "CT10 Euler network");
    double residual = 0;
    for (const double r : trace(drifted, "residual")) residual = std::max(residual, std::abs(r));
    require(residual > 1e-2, "CT10 the Euler matrix breaks the modal superposition");
    // One eigenvector only: no heater, T(0) = (1, 1): T1 = T2 = λ₁ⁿ.
    auto pure = load(lab);
    params(pure, "heater")["value"] = 0.0;
    params(pure, "T1")["initial_value"] = 1.0; params(pure, "T2")["initial_value"] = 1.0;
    params(pure, "block")["initial_state"] = boost::json::array{1.0, 1.0};
    params(pure, "common")["initial_value"] = 1.0; params(pure, "difference")["initial_value"] = 0.0;
    const auto slow = run(lab, pure);
    compare(slow, ss::ct10(count, {{"heater.value", 0}}, ss::ThermalCase{m.A, m.B, {1, 1}, {1, 0}}), 1e-12, "CT10 slow mode only");
    for (int n = 0; n < count; ++n) {
        close(trace(slow, "T1")[n], std::pow(m.lambda[0], n), 1e-12, "CT10 T1 = λ₁ⁿ");
        close(trace(slow, "T2")[n], trace(slow, "T1")[n], 1e-15, "CT10 T1 = T2 on the eigenvector");
    }
    studio_edit(lab);
    std::cout << "CT10 modes " << m.lambda[0] << ", " << m.lambda[1] << "; Euler residual " << residual << '\n';
}

void ct11()
{
    const auto& lab = lab_of("CT11");
    auto doc = load(lab);
    const auto motor = ss::motor_zoh(ss::motor_tau, ss::motor_gain, ss::h);
    const auto k = ss::placed_gain();
    for (int i = 0; i < 2; ++i) {
        close(num(design({"ct11", "K"}).at(i)), k[i], 1e-9, "CT11 place_poles = Ackermann");
        close(num(design({"ct11", "B"}).at(i)), motor.B[i], 1e-12, "CT11 ZOH B");
        for (int j = 0; j < 2; ++j) close(num(design({"ct11", "A"}).at(i).at(j)), motor.A[i][j], 1e-12, "CT11 ZOH A");
    }
    close(num(param(doc, "k1", "factor")), k[0], 1e-9, "CT11 diagram k1"); close(num(param(doc, "k2", "factor")), k[1], 1e-9, "CT11 diagram k2");
    const auto poles = ss::eigenvalues(ss::minus_outer(motor.A, motor.B, k));
    const auto want = std::exp(ss::C(-4, 4) * ss::h);
    for (const auto& z : poles) close(std::abs(z - (z.imag() > 0 ? want : std::conj(want))), 0, 1e-9, "CT11 closed-loop pole e^((-4±4j)h)");
    require(std::abs(ss::controllability_det(motor.A, motor.B)) > 1e-3, "CT11 the motor is controllable");
    const double p = ss::tank_pole(), b = ss::tank_input();
    require(std::abs(ss::controllability_det({{{p, 0}, {0, p}}}, {b, b})) < 1e-15, "CT11 the twin tanks are not");
    require(design({"ct11", "rank_tanks"}).to_number<int>() == 1 && design({"ct11", "rank_motor"}).to_number<int>() == 2, "CT11 numpy ranks");
    close(num(design({"ct11", "tank_p"})), p, 1e-12, "CT11 tank pole"); close(num(design({"ct11", "tank_k"})), ss::tank_gain(), 1e-12, "CT11 tank gain");
    const int count = state_space_steps(lab);
    const auto check_tanks = [&](const Record& r, const std::string& what) {
        for (int n = 0; n < count; ++n) close(trace(r, "tank_difference")[n], std::pow(p, n), 1e-12, what + ": ℓ1 − ℓ2 = pⁿ");
    };
    const auto baseline = run(lab, doc);
    compare(baseline, ss::ct11(count), 1e-12, "CT11");
    check_tanks(baseline, "CT11");
    close(trace(baseline, "motor").back(), 1, 1e-8, "CT11 the angle reaches the reference");
    params(doc, "tank_k1")["factor"] = 5.0;
    params(doc, "tank_k2")["factor"] = -3.0;
    const auto other = run(lab, doc);
    compare(other, ss::ct11(count, {{"tank_k1.factor", 5}, {"tank_k2.factor", -3}}), 1e-12, "CT11 other tank gains");
    check_tanks(other, "CT11 other tank gains");
    studio_edit(lab);
    std::cout << "CT11 K = (" << k[0] << ", " << k[1] << "); tank difference pole " << p << " for every gain\n";
}

void ct12()
{
    const auto& lab = lab_of("CT12");
    auto doc = load(lab);
    const int count = state_space_steps(lab);
    const auto baseline = run(lab, doc);
    compare(baseline, ss::ct12(count), 1e-12, "CT12");
    const std::array<std::string, 2> names{"gentle", "aggressive"};
    std::array<double, 2> angle{}, effort{}, optimum{};
    for (int i = 0; i < 2; ++i) {
        const auto& name = names[i];
        const auto d = ss::lqr(ss::lqr_r[i]);
        for (int r = 0; r < 2; ++r) {
            close(num(design({"ct12", "loops", name, "K"}).at(r)), d.K[r], 1e-9, "CT12 " + name + " scipy K = Riccati iteration");
            for (int c = 0; c < 2; ++c) close(num(design({"ct12", "loops", name, "P"}).at(r).at(c)), d.P[r][c], 1e-9, "CT12 " + name + " P");
        }
        close(num(param(doc, name + "_k1", "factor")), d.K[0], 1e-9, "CT12 diagram k1"); close(num(param(doc, name + "_k2", "factor")), d.K[1], 1e-9, "CT12 diagram k2");
        close(num(param(doc, name + "_cost", "weights").at(1)), ss::lqr_r[i], 1e-15, "CT12 cost weight R");
        optimum[i] = d.P[0][0];
        close(trace(baseline, name + "_cost").back(), optimum[i], 1e-9, "CT12 " + name + " measured cost = x0ᵀPx0");
        angle[i] = trace(baseline, name + "_angle_sum").back();
        effort[i] = trace(baseline, name + "_effort_sum").back();
        close(angle[i], num(design({"ct12", "loops", name, "sum_angle_sq"})), 1e-9, "CT12 Σθ² = Lyapunov sum");
        close(effort[i], num(design({"ct12", "loops", name, "sum_effort_sq"})), 1e-9, "CT12 Σu² = Lyapunov sum");
    }
    // Each gain is optimal only for its own weighting.
    require(angle[0] + ss::lqr_r[1] * effort[0] > optimum[1], "CT12 the gentle gain is worse under R = 0.01");
    require(angle[1] + ss::lqr_r[0] * effort[1] > optimum[0], "CT12 the aggressive gain is worse under R = 1");
    close(angle[1] + effort[1], num(design({"ct12", "loops", "aggressive", "cost", "gentle"})), 1e-9, "CT12 cross cost");
    // Perturbing either gain raises its own cost.
    for (int i = 0; i < 2; ++i) {
        for (const auto* gain : {"_k1", "_k2"}) {
            auto changed = load(lab);
            const auto key = names[i] + gain;
            const double value = num(param(changed, key, "factor")) * 1.1;
            params(changed, key)["factor"] = value;
            const auto r = run(lab, changed);
            compare(r, ss::ct12(count, {{key + ".factor", value}}), 1e-12, "CT12 perturbed " + key);
            require(trace(r, names[i] + "_cost").back() > optimum[i], "CT12 a perturbed " + key + " costs more");
        }
    }
    studio_edit(lab);
    std::cout << "CT12 J* = " << optimum[0] << " (R = 1), " << optimum[1] << " (R = 0.01)\n";
}

void ct13()
{
    const auto& lab = lab_of("CT13");
    auto doc = load(lab);
    const auto motor = ss::motor_zoh(ss::motor_tau, ss::motor_gain, ss::h);
    const std::array<std::pair<std::string, ss::V2>, 2> observers{{{"fast", ss::angle_observer(.2, .3)}, {"slow", ss::angle_observer(.8, .85)}}};
    for (const auto& [name, l] : observers) {
        const auto al = ss::minus_outer(motor.A, l, {1, 0});
        for (int i = 0; i < 2; ++i) {
            close(num(design({"ct13", "observers", name, "L"}).at(i)), l[i], 1e-9, "CT13 " + name + " scipy L = Ackermann on the dual");
            close(num(param(doc, name + "_observer", "B").at(i).at(1)), l[i], 1e-9, "CT13 " + name + " diagram L");
            for (int j = 0; j < 2; ++j) close(num(param(doc, name + "_observer", "A").at(i).at(j)), al[i][j], 1e-9, "CT13 " + name + " A − LC");
        }
        const auto g = ss::ripple_gain(l, std::numbers::pi / 2);
        for (int i = 0; i < 2; ++i) {
            close(num(design({"ct13", "observers", name, "ripple_gain"}).at(i).at(0)), g[i].real(), 1e-9, "CT13 ripple gain");
            close(num(design({"ct13", "observers", name, "ripple_gain"}).at(i).at(1)), g[i].imag(), 1e-9, "CT13 ripple gain");
        }
    }
    const auto ls = ss::speed_observer();
    close(num(design({"ct13", "observers", "speed_only", "L"}).at(0)), ls[0], 1e-12, "CT13 speed-only L");
    require(std::abs(ss::observability_det(motor.A, {1, 0})) > 1e-3, "CT13 the angle sensor observes both states");
    require(std::abs(ss::observability_det(motor.A, {0, 1})) < 1e-15, "CT13 the speed sensor cannot observe the angle");
    const int count = state_space_steps(lab);
    const auto baseline = run(lab, doc);
    compare(baseline, ss::ct13(count), 1e-10, "CT13");
    for (int n = 0; n < count; ++n) close(trace(baseline, "speed_only_angle_error")[n], .5, 1e-12, "CT13 unobservable angle error");
    // After the fast transient the errors are the steady ripple response Im(G·0.02 e^(jπn/2)).
    const auto g = ss::ripple_gain(observers[0].second, std::numbers::pi / 2);
    double fast_ripple = 0, slow_ripple = 0;
    for (int n = 60; n < count; ++n) {
        const auto d = ss::C(0, 0) + ss::ct13_ripple * std::polar(1.0, std::numbers::pi / 2 * n);
        close(trace(baseline, "fast_angle_error")[n], (g[0] * d).imag(), 1e-9, "CT13 fast steady angle ripple");
        close(trace(baseline, "fast_speed_error")[n], (g[1] * d).imag(), 1e-9, "CT13 fast steady speed ripple");
        fast_ripple = std::max(fast_ripple, std::abs(trace(baseline, "fast_speed_error")[n]));
        if (n >= 90) slow_ripple = std::max(slow_ripple, std::abs(trace(baseline, "slow_speed_error")[n]));
    }
    require(slow_ripple < fast_ripple / 100, "CT13 the slow observer passes far less ripple");
    // A clean sensor: e[n] = (A − LC)ⁿ e[0].
    params(doc, "ripple")["amplitude"] = 0.0;
    const auto clean = run(lab, doc);
    compare(clean, ss::ct13(count, {{"ripple.amplitude", 0}}), 1e-10, "CT13 clean sensor");
    for (const auto& [name, l] : observers) {
        const auto al = ss::minus_outer(motor.A, l, {1, 0});
        ss::M2 power = ss::identity();
        for (int n = 0; n < count; ++n) {
            const auto e = ss::mul(power, ss::V2{.5, 0});
            close(trace(clean, name + "_angle_error")[n], e[0], 1e-10, "CT13 " + name + " angle error = (A − LC)ⁿ e0");
            close(trace(clean, name + "_speed_error")[n], e[1], 1e-10, "CT13 " + name + " speed error = (A − LC)ⁿ e0");
            power = ss::mul(al, power);
        }
    }
    studio_edit(lab);
    std::cout << "CT13 steady speed ripple: fast " << fast_ripple << " rad/s, slow " << slow_ripple << " rad/s\n";
}

// Deviation from (r, 0) at the clock instants after the step: early versus late maximum.
std::pair<double, double> growth(const Record& r, int m)
{
    std::vector<double> deviation;
    for (std::size_t n = 50; n < trace(r, "test_motor").size(); n += static_cast<std::size_t>(m))
        deviation.push_back(std::hypot(trace(r, "test_motor", 0)[n] - 1, trace(r, "test_motor", 1)[n]));
    const auto third = deviation.size() / 3;
    return {*std::max_element(deviation.begin(), deviation.begin() + static_cast<std::ptrdiff_t>(third)),
            *std::max_element(deviation.end() - static_cast<std::ptrdiff_t>(third), deviation.end())};
}

void ct14()
{
    const auto& lab = lab_of("CT14");
    const auto k = ss::placed_gain();
    const int count = state_space_steps(lab);
    for (const auto* name : {"nominal", "light", "heavy"}) {
        const double tau = num(design({"ct14", "robust", name, "tau"}));
        const auto coarse = ss::motor_zoh(tau, ss::motor_gain, ss::h), fine = ss::motor_zoh(tau, ss::motor_gain, ss::fine);
        close(num(design({"ct14", "robust", name, "gain_max"})), ss::gain_margin(coarse.A, coarse.B, k), 1e-9, std::string("CT14 ") + name + " gain bound: brentq = Jury");
        close(num(design({"ct14", "robust", name, "interval_max"})), ss::interval_margin(tau, k), 1e-9, std::string("CT14 ") + name + " interval bound");
        for (int i = 0; i < 2; ++i) close(num(design({"ct14", "robust", name, "B"}).at(i)), fine.B[i], 1e-12, "CT14 100 Hz B");
        const int last = design({"ct14", "robust", name, "last_stable_m"}).to_number<int>();
        const auto stable = [&](int m) {
            const auto z = ss::motor_zoh(tau, ss::motor_gain, m * ss::fine);
            const auto acl = ss::minus_outer(z.A, z.B, k);
            return ss::jury_stable(ss::trace(acl), ss::det(acl));
        };
        require(stable(last) && !stable(last + 1), std::string("CT14 ") + name + " whole-sample interval bound");
    }
    auto doc = load(lab);
    for (const auto* id : {"nominal", "test"}) {
        const std::string s(id);
        close(num(param(doc, s + "_k1", "factor")), k[0], 1e-9, "CT14 k1"); close(num(param(doc, s + "_k2", "factor")), k[1], 1e-9, "CT14 k2");
    }
    const auto baseline = run(lab, doc);
    compare(baseline, ss::ct14(count), 1e-9, "CT14");
    // The 100 Hz plant with a held voltage is CT11's 10 Hz model at every clock instant.
    const auto ct11 = ss::ct11(60);
    for (int j = 0; j < 60; ++j)
        for (std::size_t p = 0; p < 2; ++p)
            close(trace(baseline, "nominal_motor", p)[static_cast<std::size_t>(10 * j)], trace(ct11, "motor", p)[static_cast<std::size_t>(j)], 1e-12,
                  "CT14 nominal = CT11 at t = 0.1 k");
    const auto nominal = ss::motor_zoh(ss::motor_tau, ss::motor_gain, ss::h);
    const double bound = ss::gain_margin(nominal.A, nominal.B, k);
    const auto expect = [&](const std::string& what, Document variant, const ss::Overrides& o, int m, bool grows,
                            std::optional<ss::Plant2> plant = std::nullopt) {
        const auto r = run(lab, variant);
        compare(r, ss::ct14(count, o, plant), 1e-9, "CT14 " + what);
        const auto [early, late] = growth(r, m);
        require(grows ? late > early : late < early, "CT14 " + what + (grows ? " grows" : " decays"));
        std::cout << "CT14 " << what << ": deviation " << early << " → " << late << '\n';
    };
    for (const double factor : {.9, 1.1}) {
        auto v = load(lab);
        params(v, "controller_scale")["factor"] = factor * bound;
        expect("g = " + std::to_string(factor) + " × bound", v, {{"controller_scale.factor", factor * bound}}, 10, factor > 1);
    }
    for (const int m : {36, 37}) {
        auto v = load(lab);
        params(v, "test_clock")["frequency_hz"] = 100.0 / m;
        expect("clock period m = " + std::to_string(m), v, {{"test_clock.frequency_hz", 100.0 / m}}, m, m == 37);
    }
    const auto light = ss::motor_zoh(ss::motor_tau / 2, ss::motor_gain, ss::fine);
    auto v = load(lab);
    params(v, "test_motor")["A"] = matrix(light.A);
    params(v, "test_motor")["B"] = column(light.B);
    params(v, "controller_scale")["factor"] = 2.0;
    expect("light load at g = 2", v, {{"controller_scale.factor", 2}}, 10, true, light);
    // The matrices belong to 100 Hz: a 10 Hz run is refused.
    auto slow = load(lab);
    slow["dt"] = .1;
    s7::configure_schema_discretization(slow.at("schema"), .1);
    bool refused = false;
    try {
        auto schema = s7::SchemaLibraryLoader::build_schema(slow.at("schema"));
        schema.set_rate(s7::Rate::from_seconds(.1));
        if (!s7::Validator::validate(schema).ok()) refused = true;
        else {
            s7::NodeRuntime runtime(s7::Compiler::compile(schema));
            runtime.step();
        }
    } catch (const std::exception&) {
        refused = true;
    }
    require(refused, "CT14 StateSpace refuses a rate it was not designed for");
    studio_edit(lab);
    std::cout << "CT14 gain bound " << bound << ", interval bound " << ss::interval_margin(ss::motor_tau, k) << " s\n";
}
} // namespace

int main()
try {
    s7::register_builtin_elements(s7::ElementRegistry::instance());
    std::cout << "Design fixture: numpy " << design({"versions", "numpy"}).as_string() << ", scipy "
              << design({"versions", "scipy"}).as_string() << '\n';
    ct09(); ct10(); ct11(); ct12(); ct13(); ct14();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
