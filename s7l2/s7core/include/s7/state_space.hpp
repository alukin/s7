// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef S7CORE_INCLUDE_S7_STATE_SPACE_HPP
#define S7CORE_INCLUDE_S7_STATE_SPACE_HPP

// Discrete-time linear state-space model and a linear Kalman filter, F64,
// with matrices as parameters (docs/STATE_SPACE_ELEMENTS.md).

#include "s7/element.hpp"
#include "s7/elements.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace s7 {

/// A dense row-major matrix of doubles, the parameter form of these elements.
struct Matrix {
    std::size_t rows{}, cols{};
    std::vector<double> values; // rows * cols, row-major
    [[nodiscard]] double operator()(std::size_t r, std::size_t c) const { return values[r * cols + c]; }
    double& operator()(std::size_t r, std::size_t c) { return values[r * cols + c]; }
    [[nodiscard]] static Matrix zeros(std::size_t rows, std::size_t cols) { return {rows, cols, std::vector<double>(rows * cols)}; }
    [[nodiscard]] static Matrix identity(std::size_t n);
};

/// x[n+1] = A x[n] + B u[n],  y[n] = C x[n] + D u[n], from x[0] = initial_state.
/// Ports: one scalar input per column of B (named by input_names), one scalar
/// output per row of C (output_names). With D = 0 the element is causal memory
/// (it can close a feedback loop): it publishes y[0] = C x[0] first, and each
/// step stages y[n+1] = C x[n+1]. Otherwise it has direct feedthrough. The
/// matrices are discrete-time; design_rate_hz, when given, refuses another rate.
class StateSpace final : public Element {
public:
    StateSpace(Matrix a, Matrix b, Matrix c, std::optional<Matrix> d, std::vector<double> initial_state,
               std::vector<std::string> input_names, std::vector<std::string> output_names,
               std::optional<double> design_rate_hz = std::nullopt);
    void step() override;
    void adopt_rate(const Rate& rate) override { design_rate_.check(rate, "StateSpace matrices"); }
    // The state is not its published output: a retry after a fault is inexact (ADR-029).
    [[nodiscard]] bool memory_state_is_published() const override { return false; }
    [[nodiscard]] const std::vector<double>& state() const { return x_; }

private:
    Matrix a_, b_, c_, d_;
    bool direct_{};
    std::vector<double> x_, next_, u_;
    std::vector<double> y_;
    DesignRate design_rate_;
};

/// Linear Kalman filter for x[n+1] = A x[n] + w, z[n] = H x[n] + v,
/// w ~ (0, Q), v ~ (0, R), prior x[0] ~ (initial_state, initial_covariance).
/// At step n, with measurement z[n] and the prior (x⁻, P⁻) for step n:
///   S = H P⁻ Hᵀ + R,  K = P⁻ Hᵀ S⁻¹,  x̂ = x⁻ + K (z − H x⁻),
///   P = (I − K H) P⁻ (I − K H)ᵀ + K R Kᵀ   (Joseph form),
/// outputs x̂[n] and diag P[n], then predicts x⁻ = A x̂, P⁻ = A P Aᵀ + Q.
/// Ports: one input per row of H (measurement_names); outputs (output_names)
/// are the n estimates followed by the n variances. Direct feedthrough.
class KalmanFilter final : public Element {
public:
    KalmanFilter(Matrix a, Matrix h, Matrix q, Matrix r, std::vector<double> initial_state, Matrix initial_covariance,
                 std::vector<std::string> measurement_names, std::vector<std::string> output_names,
                 std::optional<double> design_rate_hz = std::nullopt);
    void step() override;
    void adopt_rate(const Rate& rate) override { design_rate_.check(rate, "KalmanFilter model"); }
    [[nodiscard]] const Matrix& covariance() const { return p_; }
    [[nodiscard]] const Matrix& gain() const { return k_; }

private:
    Matrix a_, h_, q_, r_;
    std::vector<double> x_; // the prior for the current step
    Matrix p_;              // its covariance
    Matrix k_;              // the gain of the latest update
    std::vector<double> outputs_;
    DesignRate design_rate_;
};

// Parameter parsing shared by the factories and tests: a JSON array of rows
// (or, with allow_vector, a flat array as one column).
[[nodiscard]] Matrix matrix_from_json(const boost::json::value& value, const std::string& label);
[[nodiscard]] std::vector<double> vector_from_json(const boost::json::value& value, const std::string& label);
[[nodiscard]] std::vector<std::string> names_from_json(const boost::json::value& value, const std::string& label);

} // namespace s7

#endif // S7CORE_INCLUDE_S7_STATE_SPACE_HPP
