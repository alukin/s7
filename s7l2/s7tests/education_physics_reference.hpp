// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Independent closed forms for FN07–FN10, never S7 element calls: matrix
// powers by Sylvester's formula from the eigenvalues, geometric sums, and the
// continuous solutions of the physical models.
#include <array>
#include <cmath>
#include <complex>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace s7tests::education {
struct PhysicsLab {
    std::string id, file, slug;
    double h, seconds;
    std::vector<std::string> outputs;
};
inline const std::vector<PhysicsLab> physics_labs{
    {"FN07", "fn07_physical_analogy", "FN07-physical-analogy", .01, 10, {"circuit_state", "circuit_rate", "spring_state", "spring_rate"}},
    {"FN08", "fn08_energy_drift", "FN08-energy-drift", .1, 20,
     {"euler_x", "euler_v", "symplectic", "trapezoid_x", "trapezoid_v", "euler_energy", "symplectic_energy", "trapezoid_energy"}},
    {"FN09", "fn09_causal_memory", "FN09-causal-memory", 1, 12, {"sum_a", "sum_b"}},
    {"FN10", "fn10_continuous_discrete", "FN10-continuous-discrete", .01, 3, {"source", "zoh_memory", "euler_state"}},
};

using Matrix2 = std::array<std::array<double, 2>, 2>;
using Vector2 = std::array<double, 2>;

// M^n v by Sylvester's formula: M^n = (λ1^n (M − λ2 I) − λ2^n (M − λ1 I)) / (λ1 − λ2).
inline Vector2 power_apply(const Matrix2& m, int n, const Vector2& v)
{
    using C = std::complex<double>;
    const double trace = m[0][0] + m[1][1], det = m[0][0] * m[1][1] - m[0][1] * m[1][0];
    const C root = std::sqrt(C(trace * trace - 4 * det));
    const C l1 = (trace + root) / 2.0, l2 = (trace - root) / 2.0;
    if (std::abs(l1 - l2) < 1e-12) throw std::runtime_error("repeated eigenvalue: Sylvester's formula does not apply");
    const C p1 = std::pow(l1, n), p2 = std::pow(l2, n);
    Vector2 out{};
    for (int r = 0; r < 2; ++r) {
        C sum = 0;
        for (int c = 0; c < 2; ++c) {
            const C a = m[r][c] - (r == c ? l2 : C(0)), b = m[r][c] - (r == c ? l1 : C(0));
            sum += (p1 * a - p2 * b) / (l1 - l2) * v[c];
        }
        out[r] = sum.real();
    }
    return out;
}

// FN07: x' = v, v' = drive − b v − k x with forward Euler from rest:
// z[n] = z* + M^n (z0 − z*), M = [[1, h], [−k h, 1 − b h]], z* = (drive/k, 0).
inline Vector2 analogy_discrete(int n, double h, double b, double k = 4, double drive = 1)
{
    const Matrix2 m{{{1, h}, {-k * h, 1 - b * h}}};
    const auto d = power_apply(m, n, {-drive / k, 0});
    return {drive / k + d[0], d[1]};
}
inline Vector2 analogy_continuous(double t, double b, double k = 4, double drive = 1)
{
    const double w0 = std::sqrt(k), sigma = b / 2, wd = std::sqrt(w0 * w0 - sigma * sigma), e = std::exp(-sigma * t);
    return {drive / k * (1 - e * (std::cos(wd * t) + sigma / wd * std::sin(wd * t))), drive / k * (w0 * w0 / wd) * e * std::sin(wd * t)};
}

// FN08: x' = v, v' = −x from (1, 0). Published state z[n] for each rule (docs/INTEGRATORS.md).
inline Vector2 oscillator(const std::string& rule, int n, double h)
{
    const double c = h / 2;
    Matrix2 m;
    if (rule == "euler") m = {{{1, h}, {-h, 1}}};
    else if (rule == "symplectic") m = {{{1 - h * h, h}, {-h, 1}}}; // v first, then x
    else if (rule == "trapezoid") m = {{{(1 - c * c) / (1 + c * c), h / (1 + c * c)}, {-h / (1 + c * c), (1 - c * c) / (1 + c * c)}}};
    else throw std::runtime_error("Unknown rule " + rule);
    return power_apply(m, n, {1, 0});
}

// FN09: y[n] = u + 0.5 y[n−1] from y[−1] = 0, u = 1: 2 − 0.5^n; w[n] = y[n−1], w[0] = 0.
inline double feedback_delay(int n, double a = .5) { return (1 - std::pow(a, n + 1)) / (1 - a); }
inline double input_delay(int n, double a = .5) { return n == 0 ? 0 : feedback_delay(n - 1, a); }

// FN10: first-order recurrence s[n+1] = p s[n] + g u[n], s[0] = 0, driven by
// u[k] = sin(θ k): s[n] = g Im((e^{jθn} − p^n) / (e^{jθ} − p)) (geometric sum).
inline double driven_first_order(int n, double p, double g, double theta)
{
    const std::complex<double> e = std::polar(1.0, theta);
    return g * ((std::polar(1.0, theta * n) - std::pow(p, n)) / (e - p)).imag();
}
// The RC circuit v' = (u − v)/τ, v(0) = 0, u = sin ωt.
inline double rc_continuous(double t, double tau = .1, double hz = 2)
{
    const double w = 2 * std::numbers::pi * hz, wt = w * tau, scale = 1 / (1 + wt * wt);
    return scale * (std::sin(w * t) - wt * std::cos(w * t)) + scale * wt * std::exp(-t / tau);
}
// The Studio test's one edit per lab (F4 on one scalar parameter).
struct PhysicsEdit {
    std::string element, parameter;
    double value;
};
inline PhysicsEdit physics_edit(const std::string& lab)
{
    if (lab == "FN07") return {"circuit_drive", "value", 2};          // V = 2 V in the circuit only
    if (lab == "FN08") return {"symplectic", "initial_position", 2};   // x(0) = 2 m for the symplectic rule
    if (lab == "FN09") return {"gain_a", "factor", .8};                // a = 0.8 in the first loop
    if (lab == "FN10") return {"source", "amplitude", 2};              // a 2 V input
    throw std::runtime_error("Unknown lab " + lab);
}

// The reference of output `port` of `element` at sample n, before or after the edit.
inline double physics_reference(const std::string& lab, const std::string& element, std::size_t port, int n, double h,
                                bool edited = false)
{
    if (lab == "FN07") {
        const bool circuit = element.starts_with("circuit");
        const auto z = analogy_discrete(n, h, .5, 4, circuit && edited ? 2 : 1);
        return element.ends_with("_state") ? z[0] : z[1];
    }
    if (lab == "FN08") {
        const auto rule = element.substr(0, element.find('_'));
        const double scale = rule == "symplectic" && edited ? 2 : 1;
        const auto z = oscillator(rule, n, h);
        if (element.ends_with("_energy")) return scale * scale * .5 * (z[0] * z[0] + z[1] * z[1]);
        if (element == "symplectic") return scale * z[port];
        return element.ends_with("_x") ? z[0] : z[1];
    }
    if (lab == "FN09") return element == "sum_a" ? feedback_delay(n, edited ? .8 : .5) : input_delay(n);
    if (lab == "FN10") {
        constexpr double tau = .1;
        const double theta = 2 * std::numbers::pi * 2 * h, amplitude = edited ? 2 : 1;
        if (element == "source") return amplitude * std::sin(theta * n);
        if (element == "zoh_memory") return amplitude * driven_first_order(n, std::exp(-h / tau), 1 - std::exp(-h / tau), theta);
        return amplitude * driven_first_order(n, 1 - h / tau, h / tau, theta);
    }
    throw std::runtime_error("Unknown lab " + lab);
}
} // namespace s7tests::education
