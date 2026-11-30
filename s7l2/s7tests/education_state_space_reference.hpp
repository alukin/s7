// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Independent references for CT09–CT14, never S7 element calls. Everything is
// recomputed here from the physical specification, without scipy:
//   * exact zero-order-hold models in closed form (motor, thermal modes, tanks);
//   * pole placement and observer gains by Ackermann's formula (Åström & Murray,
//     Feedback Systems 2e, eq. 7.21 and Theorem 8.2 via the duality 8.9);
//   * discrete LQR by fixed-point Riccati iteration;
//   * Jury's conditions for the stability of z² − t z + d;
//   * PRBS7 from the documented LFSR (docs/SIGNAL_SOURCES.md);
//   * each saved graph's signals by direct recurrences of those models.
// The design values scipy wrote into the diagrams are compared with these in
// education_state_space_smoke.cpp, and the recorded samples with the records below.
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <initializer_list>
#include <map>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace s7tests::education {
struct StateSpaceLab {
    std::string id, file, slug;
    double h, seconds;
    std::vector<std::string> scopes;
};
inline const std::vector<StateSpaceLab> state_space_labs{
    {"CT09", "ct09_identification", "CT09-identification", .1, 20, {"data_scope", "model_scope"}},
    {"CT10", "ct10_state_space_modes", "CT10-state-space-modes", .1, 40, {"temperature_scope", "mode_scope"}},
    {"CT11", "ct11_pole_placement", "CT11-pole-placement", .1, 6, {"motor_scope", "tank_scope"}},
    {"CT12", "ct12_lqr", "CT12-lqr", .1, 10, {"angle_scope", "command_scope", "cost_scope"}},
    {"CT13", "ct13_state_observer", "CT13-state-observer", .1, 10, {"signal_scope", "angle_error_scope", "speed_error_scope"}},
    {"CT14", "ct14_robustness", "CT14-robustness", .01, 10, {"angle_scope", "command_scope"}},
};
inline int state_space_steps(const StateSpaceLab& lab) { return static_cast<int>(std::floor(lab.seconds / lab.h + 1e-10)); }

namespace ss {
using M2 = std::array<std::array<double, 2>, 2>;
using V2 = std::array<double, 2>;
using C = std::complex<double>;

inline M2 identity() { return {{{1, 0}, {0, 1}}}; }
inline M2 mul(const M2& a, const M2& b)
{
    M2 r{};
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 2; ++j) r[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j];
    return r;
}
inline V2 mul(const M2& a, const V2& v) { return {a[0][0] * v[0] + a[0][1] * v[1], a[1][0] * v[0] + a[1][1] * v[1]}; }
inline M2 lin(const M2& a, double sa, const M2& b, double sb)
{
    M2 r{};
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 2; ++j) r[i][j] = sa * a[i][j] + sb * b[i][j];
    return r;
}
inline double det(const M2& a) { return a[0][0] * a[1][1] - a[0][1] * a[1][0]; }
inline double trace(const M2& a) { return a[0][0] + a[1][1]; }
inline M2 inverse(const M2& a)
{
    const double d = det(a);
    if (d == 0) throw std::runtime_error("singular 2x2 matrix");
    return {{{a[1][1] / d, -a[0][1] / d}, {-a[1][0] / d, a[0][0] / d}}};
}
inline M2 transpose(const M2& a) { return {{{a[0][0], a[1][0]}, {a[0][1], a[1][1]}}}; }
// A − b kᵀ (single input) and A − l cᵀ (single output) are both rank-one updates.
inline M2 minus_outer(const M2& a, const V2& u, const V2& v)
{
    M2 r = a;
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 2; ++j) r[i][j] -= u[i] * v[j];
    return r;
}
// Roots of z² − t z + d, the characteristic polynomial of a 2x2 matrix.
inline std::array<C, 2> eigenvalues(const M2& a)
{
    const double t = trace(a), d = det(a);
    const C root = std::sqrt(C(t * t - 4 * d));
    return {(t + root) / 2.0, (t - root) / 2.0};
}
inline double spectral_radius(const M2& a)
{
    const auto e = eigenvalues(a);
    return std::max(std::abs(e[0]), std::abs(e[1]));
}
// Jury's test for z² − t z + d: both roots strictly inside the unit circle.
inline bool jury_stable(double t, double d) { return std::abs(d) < 1 && 1 - t + d > 0 && 1 + t + d > 0; }

struct Plant2 {
    M2 A;
    V2 B;
};
// DC motor θ' = ω, τ ω' = −ω + K u, input held for h: with a = 1/τ, e = e^(−a h),
// f = (1 − e)/a, Φ = [[1, f], [0, e]] and Γ = (K (h − f), K (1 − e)).
inline Plant2 motor_zoh(double tau, double gain, double h)
{
    const double a = 1 / tau, e = std::exp(-a * h), f = -std::expm1(-a * h) / a;
    return {{{{1, f}, {0, e}}}, {gain * (h - f), -gain * std::expm1(-a * h)}};
}
inline constexpr double motor_tau = .5, motor_gain = 2, h = .1;

// Ackermann: K = [0 1] W_c⁻¹ φ(A), W_c = [B, AB], φ(z) = z² − s z + p.
inline V2 ackermann(const M2& a, const V2& b, double s, double p)
{
    const V2 ab = mul(a, b);
    const M2 wc{{{b[0], ab[0]}, {b[1], ab[1]}}};
    const M2 phi = lin(lin(mul(a, a), 1, a, -s), 1, identity(), p);
    const M2 w = inverse(wc);
    return {w[1][0] * phi[0][0] + w[1][1] * phi[1][0], w[1][0] * phi[0][1] + w[1][1] * phi[1][1]};
}
// The dual (Feedback Systems 2e, eq. 8.9): L = φ(A) W_o⁻¹ [0; 1], W_o = [c; c A].
inline V2 observer_gain(const M2& a, const V2& c, double s, double p)
{
    const auto k = ackermann(transpose(a), c, s, p);
    return k;
}
inline double controllability_det(const M2& a, const V2& b)
{
    const V2 ab = mul(a, b);
    return b[0] * ab[1] - b[1] * ab[0];
}
inline double observability_det(const M2& a, const V2& c)
{
    const V2 ca{c[0] * a[0][0] + c[1] * a[1][0], c[0] * a[0][1] + c[1] * a[1][1]};
    return c[0] * ca[1] - c[1] * ca[0];
}

// CT11: the motor at h = 0.1 s with poles e^((−4 ± 4j) h).
inline V2 placed_gain()
{
    const auto m = motor_zoh(motor_tau, motor_gain, h);
    const C z = std::exp(C(-4, 4) * h);
    return ackermann(m.A, m.B, 2 * z.real(), std::norm(z));
}
// CT11 twin tanks τ ℓ' = −ℓ + u (both), τ = 1 s: pole p, input weight b.
inline double tank_pole() { return std::exp(-h); }
inline double tank_input() { return -std::expm1(-h); }
inline double tank_gain() { return (tank_pole() - .6) / (2 * tank_input()); }

// CT12: P = Q + AᵀPA − AᵀPB (R + BᵀPB)⁻¹ BᵀPA by fixed-point iteration from Q.
struct Lqr {
    M2 P;
    V2 K;
};
inline Lqr lqr(double r, double q11 = 1)
{
    const auto m = motor_zoh(motor_tau, motor_gain, h);
    const M2 q{{{q11, 0}, {0, 0}}};
    M2 p = q;
    V2 k{};
    for (int it = 0; it < 100000; ++it) {
        const V2 pb = mul(p, m.B);
        const double s = r + m.B[0] * pb[0] + m.B[1] * pb[1];
        const M2 pa = mul(p, m.A);
        k = {(m.B[0] * pa[0][0] + m.B[1] * pa[1][0]) / s, (m.B[0] * pa[0][1] + m.B[1] * pa[1][1]) / s};
        const M2 acl = minus_outer(m.A, m.B, k);
        // Joseph-like closed-loop form of the same recursion: Aclᵀ P Acl + Q + r kᵀk.
        M2 next = lin(mul(transpose(acl), mul(p, acl)), 1, q, 1);
        for (int i = 0; i < 2; ++i)
            for (int j = 0; j < 2; ++j) next[i][j] += r * k[i] * k[j];
        double change = 0;
        for (int i = 0; i < 2; ++i)
            for (int j = 0; j < 2; ++j) change = std::max(change, std::abs(next[i][j] - p[i][j]));
        p = next;
        if (change < 1e-15 * std::max(1.0, std::abs(p[0][0]))) break;
    }
    return {p, k};
}
inline constexpr std::array<double, 2> lqr_r{1, .01};

// CT13 observers on the angle measurement c = (1, 0); poles (z1, z2).
inline V2 angle_observer(double z1, double z2)
{
    const auto m = motor_zoh(motor_tau, motor_gain, h);
    return observer_gain(m.A, {1, 0}, z1 + z2, z1 * z2);
}
// The speed-only observer: L = (Φ₀₁, Φ₁₁ − 0.5), so A − L(0, 1) = diag(1, 0.5).
inline V2 speed_observer()
{
    const auto m = motor_zoh(motor_tau, motor_gain, h);
    return {m.A[0][1], m.A[1][1] - .5};
}
// Steady response of e[n+1] = (A − L c)e[n] − L d[n] to d = e^(jωn): G = −(e^(jω) I − A_L)⁻¹ L.
inline std::array<C, 2> ripple_gain(const V2& l, double omega)
{
    const auto m = motor_zoh(motor_tau, motor_gain, h);
    const M2 al = minus_outer(m.A, l, {1, 0});
    const C z = std::polar(1.0, omega);
    const C a00 = z - al[0][0], a01 = -al[0][1], a10 = -al[1][0], a11 = z - al[1][1];
    const C d = a00 * a11 - a01 * a10;
    return {-(a11 * l[0] - a01 * l[1]) / d, -(-a10 * l[0] + a00 * l[1]) / d};
}

// CT10: C1 T1' = u − g12 (T1 − T2) − g T1, the same for T2 without u; C = 1 J/K,
// g12 = 1 W/K, g = 0.1 W/K. A_c = [[−1.1, 1], [1, −1.1]] has eigenvectors (1, ±1) and
// eigenvalues μ = −0.1, −2.1; in modal form λ = e^(μh), β = ½ (λ − 1)/μ.
struct Modes {
    V2 lambda, beta;
    M2 A;
    V2 B;
};
inline Modes thermal_modes(double step = h)
{
    Modes m{};
    const V2 mu{-.1, -2.1};
    for (int i = 0; i < 2; ++i) {
        m.lambda[i] = std::exp(mu[i] * step);
        m.beta[i] = .5 * std::expm1(mu[i] * step) / mu[i];
    }
    m.A = {{{(m.lambda[0] + m.lambda[1]) / 2, (m.lambda[0] - m.lambda[1]) / 2},
            {(m.lambda[0] - m.lambda[1]) / 2, (m.lambda[0] + m.lambda[1]) / 2}}};
    m.B = {m.beta[0] + m.beta[1], m.beta[0] - m.beta[1]};
    return m;
}
// Closed form of mode i from q0 with constant heater power u.
inline double mode(int i, int n, double q0, double u)
{
    const auto m = thermal_modes();
    const double l = m.lambda[i], ln = std::pow(l, n);
    return ln * q0 + m.beta[i] * u * (1 - ln) / (1 - l);
}

// CT09 input: PRBS order 7, documented left-shifting Fibonacci LFSR, MSB first.
inline std::vector<double> prbs(int count, unsigned seed = 91, unsigned order = 7, int per_bit = 2, double low = -1, double high = 1)
{
    std::vector<double> out;
    unsigned state = seed;
    const unsigned mask = (1u << order) - 1;
    for (int n = 0; n < count; ++n) {
        out.push_back((state >> (order - 1)) & 1u ? high : low);
        if ((n + 1) % per_bit == 0) state = ((state << 1) | (((state >> (order - 1)) ^ (state >> (order - 2))) & 1u)) & mask;
    }
    return out;
}
// Least squares for y[n+1] = a y[n] + b u[n] by the 2x2 normal equations; also
// the condition number of the normal matrix (ratio of its eigenvalues).
struct Fit {
    double a, b, condition;
};
inline Fit fit(const std::vector<double>& y, const std::vector<double>& u)
{
    double syy = 0, syu = 0, suu = 0, ry = 0, ru = 0;
    for (std::size_t n = 0; n + 1 < y.size(); ++n) {
        syy += y[n] * y[n]; syu += y[n] * u[n]; suu += u[n] * u[n];
        ry += y[n] * y[n + 1]; ru += u[n] * y[n + 1];
    }
    const double t = syy + suu, d = syy * suu - syu * syu, disc = std::sqrt(std::max(0.0, t * t / 4 - d));
    const double big = t / 2 + disc, small = t / 2 - disc;
    const double condition = small <= 0 ? INFINITY : big / small;
    return {(suu * ry - syu * ru) / d, (syy * ru - syu * ry) / d, condition};
}

// Jury's conditions are linear in a loop-gain factor g for A − g b kᵀ:
// t(g) = tr A − g kᵀb, d(g) = det A − g kᵀ adj(A) b. The largest g with all three.
inline double gain_margin(const M2& a, const V2& b, const V2& k)
{
    const double kb = k[0] * b[0] + k[1] * b[1];
    const M2 adj{{{a[1][1], -a[0][1]}, {-a[1][0], a[0][0]}}};
    const V2 adjb = mul(adj, b);
    const double kadjb = k[0] * adjb[0] + k[1] * adjb[1];
    const double t0 = trace(a), d0 = det(a);
    // each condition c0 + c1 g > 0; collect the upper bounds for g > 0
    const std::array<std::pair<double, double>, 4> conditions{{{1 - d0, kadjb}, {1 + d0, -kadjb},
                                                                {1 - t0 + d0, kb - kadjb}, {1 + t0 + d0, -kb - kadjb}}};
    double upper = INFINITY;
    for (const auto& [c0, c1] : conditions)
        if (c1 < 0) upper = std::min(upper, -c0 / c1);
    return upper;
}
// The largest controller interval h_c below which the CT11 gains stabilize a motor
// of time constant tau: the first loss of Jury's conditions, found by bisection.
inline double interval_margin(double tau, const V2& k, double from = .1)
{
    const auto stable = [&](double hc) {
        const auto m = motor_zoh(tau, motor_gain, hc);
        const M2 acl = minus_outer(m.A, m.B, k);
        return jury_stable(trace(acl), det(acl));
    };
    double lo = from, hi = from;
    while (stable(hi)) { lo = hi; hi += .01; if (hi > 5) throw std::runtime_error("no interval margin below 5 s"); }
    for (int i = 0; i < 200; ++i) {
        const double mid = (lo + hi) / 2;
        (stable(mid) ? lo : hi) = mid;
    }
    return lo;
}

// ------------------------------------------------------------- the records
// record[element][port][n]: the reference of every output of every element.
using Record = std::map<std::string, std::vector<std::vector<double>>>;
using Overrides = std::map<std::string, double>; // "element.parameter" → value
inline double param(const Overrides& o, const std::string& key, double fallback)
{
    const auto it = o.find(key);
    return it == o.end() ? fallback : it->second;
}
inline void put(Record& r, const std::string& element, std::initializer_list<double> values)
{
    auto& ports = r[element];
    if (ports.empty()) ports.resize(values.size());
    std::size_t i = 0;
    for (const double v : values) ports[i++].push_back(v);
}

inline Record ct09(int count, const Overrides& o = {})
{
    const auto m = motor_zoh(motor_tau, motor_gain, h);
    const double a = m.A[1][1], b = m.B[1], ah = param(o, "a_hat.factor", .8), bh = param(o, "b_hat.factor", .4);
    const auto u = prbs(count);
    double yp = 0, ys = 0, yr = 2, previous = 0;
    Record r;
    for (int n = 0; n < count; ++n) {
        const double step = n >= 5 ? 1 : 0, one_step = ah * yp + bh * u[n];
        put(r, "prbs", {u[n]}); put(r, "motor_prbs", {yp}); put(r, "step", {step}); put(r, "motor_step", {ys});
        put(r, "hold", {1}); put(r, "motor_rest", {yr}); put(r, "a_hat", {ah * yp}); put(r, "b_hat", {bh * u[n]});
        put(r, "one_step", {one_step}); put(r, "prediction", {previous}); put(r, "residual", {yp - previous});
        previous = one_step;
        yp = a * yp + b * u[n]; ys = a * ys + b * step; yr = a * yr + b * 1;
    }
    return r;
}

// network: the explicit Adder/Delay realization's A and B (exact by default);
// x0 the initial temperatures of network and block; q0 the modal Delays' start.
struct ThermalCase {
    M2 network_A;
    V2 network_B;
    V2 x0{2, 0}, q0{1, 1};
};
inline Record ct10(int count, const Overrides& o = {}, std::optional<ThermalCase> variant = std::nullopt)
{
    const auto m = thermal_modes();
    const ThermalCase c = variant ? *variant : ThermalCase{m.A, m.B};
    const double u = param(o, "heater.value", .5);
    V2 x = c.x0, xb = c.x0, q = c.q0;
    Record r;
    for (int n = 0; n < count; ++n) {
        const V2 next{c.network_A[0][0] * x[0] + c.network_A[0][1] * x[1] + c.network_B[0] * u,
                      c.network_A[1][0] * x[0] + c.network_A[1][1] * x[1] + c.network_B[1] * u};
        const V2 qn{m.lambda[0] * q[0] + m.beta[0] * u, m.lambda[1] * q[1] + m.beta[1] * u};
        put(r, "heater", {u}); put(r, "T1", {x[0]}); put(r, "T2", {x[1]}); put(r, "next_T1", {next[0]}); put(r, "next_T2", {next[1]});
        put(r, "block", {xb[0], xb[1]}); put(r, "common", {q[0]}); put(r, "difference", {q[1]});
        put(r, "next_common", {qn[0]}); put(r, "next_difference", {qn[1]});
        put(r, "modal_T2", {q[0] - q[1]}); put(r, "residual", {x[1] - (q[0] - q[1])});
        x = next; q = qn;
        xb = {m.A[0][0] * xb[0] + m.A[0][1] * xb[1] + m.B[0] * u, m.A[1][0] * xb[0] + m.A[1][1] * xb[1] + m.B[1] * u};
    }
    return r;
}

inline Record ct11(int count, const Overrides& o = {})
{
    const auto m = motor_zoh(motor_tau, motor_gain, h);
    const auto k = placed_gain();
    const double k1 = param(o, "k1.factor", k[0]), k2 = param(o, "k2.factor", k[1]);
    const double p = tank_pole(), b = tank_input(), ka = param(o, "tank_k1.factor", tank_gain()), kb = param(o, "tank_k2.factor", tank_gain());
    V2 x{0, 0}, l{1, 0};
    Record r;
    for (int n = 0; n < count; ++n) {
        const double ref = n >= 5 ? 1 : 0, e = ref - x[0], u = k1 * e - k2 * x[1];
        const double pump = -(ka * l[0] + kb * l[1]);
        put(r, "reference", {ref}); put(r, "error", {e}); put(r, "k1", {k1 * e}); put(r, "k2", {k2 * x[1]}); put(r, "command", {u});
        put(r, "motor", {x[0], x[1]}); put(r, "tanks", {l[0], l[1]}); put(r, "tank_k1", {ka * l[0]}); put(r, "tank_k2", {kb * l[1]});
        put(r, "pump", {pump}); put(r, "tank_difference", {l[0] - l[1]}); put(r, "tank_common", {.5 * l[0] + .5 * l[1]});
        x = {m.A[0][0] * x[0] + m.A[0][1] * x[1] + m.B[0] * u, m.A[1][0] * x[0] + m.A[1][1] * x[1] + m.B[1] * u};
        l = {p * l[0] + b * pump, p * l[1] + b * pump};
    }
    return r;
}

inline Record ct12(int count, const Overrides& o = {})
{
    const auto m = motor_zoh(motor_tau, motor_gain, h);
    Record r;
    const std::array<std::string, 2> names{"gentle", "aggressive"};
    for (int i = 0; i < 2; ++i) {
        const auto& name = names[i];
        const auto design = lqr(lqr_r[i]);
        const double k1 = param(o, name + "_k1.factor", design.K[0]), k2 = param(o, name + "_k2.factor", design.K[1]);
        V2 x{1, 0};
        double angle = 0, effort = 0;
        for (int n = 0; n < count; ++n) {
            const double u = -(k1 * x[0]) - k2 * x[1];
            angle += x[0] * x[0]; effort += u * u;
            put(r, name + "_motor", {x[0], x[1]}); put(r, name + "_k1", {k1 * x[0]}); put(r, name + "_k2", {k2 * x[1]});
            put(r, name + "_command", {u}); put(r, name + "_angle_sq", {x[0] * x[0]}); put(r, name + "_effort_sq", {u * u});
            put(r, name + "_angle_sum", {angle}); put(r, name + "_effort_sum", {effort});
            put(r, name + "_cost", {angle + lqr_r[i] * effort});
            x = {m.A[0][0] * x[0] + m.A[0][1] * x[1] + m.B[0] * u, m.A[1][0] * x[0] + m.A[1][1] * x[1] + m.B[1] * u};
        }
    }
    return r;
}

inline constexpr double ct13_ripple = .02, ct13_ripple_hz = 2.5, ct13_input_hz = .2;
inline Record ct13(int count, const Overrides& o = {})
{
    const auto m = motor_zoh(motor_tau, motor_gain, h);
    const double ripple = param(o, "ripple.amplitude", ct13_ripple);
    struct Observer {
        std::string name;
        V2 l;
        bool speed;
        V2 x{0, 0};
    };
    std::vector<Observer> observers{{"fast", angle_observer(.2, .3), false}, {"slow", angle_observer(.8, .85), false},
                                    {"speed_only", speed_observer(), true}};
    V2 x{.5, 0};
    Record r;
    for (int n = 0; n < count; ++n) {
        const double u = std::sin(2 * std::numbers::pi * ct13_input_hz * h * n);
        const double d = ripple * std::sin(2 * std::numbers::pi * ct13_ripple_hz * h * n);
        const double y = x[0] + d;
        put(r, "input", {u}); put(r, "ripple", {d}); put(r, "sensor", {y}); put(r, "motor", {x[0], x[1]});
        for (auto& ob : observers) {
            const double meas = ob.speed ? x[1] : y, innovation = meas - (ob.speed ? ob.x[1] : ob.x[0]);
            put(r, ob.name + "_observer", {ob.x[0], ob.x[1]});
            put(r, ob.name + "_angle_error", {x[0] - ob.x[0]});
            if (!ob.speed) put(r, ob.name + "_speed_error", {x[1] - ob.x[1]});
            ob.x = {m.A[0][0] * ob.x[0] + m.A[0][1] * ob.x[1] + m.B[0] * u + ob.l[0] * innovation,
                    m.A[1][0] * ob.x[0] + m.A[1][1] * ob.x[1] + m.B[1] * u + ob.l[1] * innovation};
        }
        x = {m.A[0][0] * x[0] + m.A[0][1] * x[1] + m.B[0] * u, m.A[1][0] * x[0] + m.A[1][1] * x[1] + m.B[1] * u};
    }
    return r;
}

// CT14 at 100 Hz: clocks PulseGenerator(phase 0.005 cycles, duty 0.5) high while
// frac(0.005 + n/m) < 0.5; SampleHold takes its input on a rising edge.
inline constexpr double fine = .01, clock_phase = .005;
inline int clock_period(double frequency_hz)
{
    const double m = 1 / (frequency_hz * fine);
    if (std::abs(m - std::round(m)) > 1e-9) throw std::runtime_error("CT14 reference needs a whole number of samples per clock period");
    return static_cast<int>(std::round(m));
}
inline Record ct14(int count, const Overrides& o = {}, std::optional<Plant2> test_plant = std::nullopt)
{
    const auto plant = motor_zoh(motor_tau, motor_gain, fine);
    const auto k = placed_gain();
    struct Loop {
        std::string name;
        Plant2 plant;
        int m;
        double gc, gp;
        V2 x{0, 0};
        double held = 0;
        bool was_high = false;
    };
    std::vector<Loop> loops{{"nominal", plant, clock_period(param(o, "nominal_clock.frequency_hz", 10)), 1, 1},
                            {"test", test_plant ? *test_plant : plant, clock_period(param(o, "test_clock.frequency_hz", 10)),
                             param(o, "controller_scale.factor", 1), param(o, "motor_gain_ratio.factor", 1)}};
    Record r;
    for (int n = 0; n < count; ++n) {
        const double ref = n >= 50 ? 1 : 0;
        put(r, "reference", {ref});
        for (auto& lp : loops) {
            const bool high = (n % lp.m) + clock_phase * lp.m < .5 * lp.m;
            const double e = ref - lp.x[0], demand = k[0] * e - k[1] * lp.x[1], scaled = lp.gc * demand;
            if (high && !lp.was_high) lp.held = scaled;
            lp.was_high = high;
            const double applied = lp.gp * lp.held;
            put(r, lp.name + "_clock", {high ? 1.0 : 0.0}); put(r, lp.name + "_error", {e}); put(r, lp.name + "_k1", {k[0] * e});
            put(r, lp.name + "_k2", {k[1] * lp.x[1]}); put(r, lp.name + "_demand", {demand}); put(r, lp.name + "_hold", {lp.held});
            put(r, lp.name + "_motor", {lp.x[0], lp.x[1]});
            if (lp.name == "test") { put(r, "controller_scale", {scaled}); put(r, "motor_gain_ratio", {applied}); }
            const auto& a = lp.plant.A;
            const auto& b = lp.plant.B;
            lp.x = {a[0][0] * lp.x[0] + a[0][1] * lp.x[1] + b[0] * applied, a[1][0] * lp.x[0] + a[1][1] * lp.x[1] + b[1] * applied};
        }
    }
    return r;
}
} // namespace ss

// The Studio test's one F4 edit per lab (one scalar parameter).
struct StateSpaceEdit {
    std::string element, parameter;
    double value;
};
inline StateSpaceEdit state_space_edit(const std::string& lab)
{
    if (lab == "CT09") return {"a_hat", "factor", 0.8187307530779818};   // the true a
    if (lab == "CT10") return {"heater", "value", 1};                    // twice the heater power
    if (lab == "CT11") return {"tank_k1", "factor", 5};                  // any tank gain: ℓ1 − ℓ2 is unchanged
    if (lab == "CT12") return {"gentle_k1", "factor", 2};                // not the R = 1 optimum
    if (lab == "CT13") return {"ripple", "amplitude", 0};                // a clean sensor
    if (lab == "CT14") return {"controller_scale", "factor", 3.5};       // below the 3.8156 gain margin
    throw std::runtime_error("Unknown lab " + lab);
}
inline ss::Record state_space_record(const std::string& lab, int count, const ss::Overrides& o = {})
{
    if (lab == "CT09") return ss::ct09(count, o);
    if (lab == "CT10") return ss::ct10(count, o);
    if (lab == "CT11") return ss::ct11(count, o);
    if (lab == "CT12") return ss::ct12(count, o);
    if (lab == "CT13") return ss::ct13(count, o);
    if (lab == "CT14") return ss::ct14(count, o);
    throw std::runtime_error("Unknown lab " + lab);
}
// The reference of output `port` of `element` at sample n, before or after the edit.
inline double state_space_reference(const std::string& lab, const std::string& element, std::size_t port, int n, bool edited = false)
{
    static std::map<std::pair<std::string, bool>, ss::Record> cache;
    auto it = cache.find({lab, edited});
    if (it == cache.end()) {
        const auto found = std::find_if(state_space_labs.begin(), state_space_labs.end(), [&](const auto& l) { return l.id == lab; });
        if (found == state_space_labs.end()) throw std::runtime_error("Unknown lab " + lab);
        ss::Overrides o;
        if (edited) {
            const auto e = state_space_edit(lab);
            o[e.element + "." + e.parameter] = e.value;
        }
        it = cache.emplace(std::pair{lab, edited}, state_space_record(lab, state_space_steps(*found), o)).first;
    }
    const auto element_it = it->second.find(element);
    if (element_it == it->second.end()) throw std::runtime_error(lab + " has no reference for " + element);
    return element_it->second.at(port).at(static_cast<std::size_t>(n));
}
} // namespace s7tests::education
