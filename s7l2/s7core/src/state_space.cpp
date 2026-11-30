// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/state_space.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace s7 {
namespace {

constexpr std::size_t kMaxStates = 32;
constexpr std::size_t kMaxPorts = 16;

void require_finite(const std::vector<double>& values, const std::string& what)
{
    for (const double value : values) {
        if (!std::isfinite(value)) throw std::invalid_argument(what + " must be finite.");
    }
}

void require_shape(const Matrix& m, const std::size_t rows, const std::size_t cols, const std::string& what)
{
    if (m.rows != rows || m.cols != cols) {
        throw std::invalid_argument(what + " must be " + std::to_string(rows) + "x" + std::to_string(cols) + ", not " +
                                    std::to_string(m.rows) + "x" + std::to_string(m.cols) + ".");
    }
}

void require_symmetric(const Matrix& m, const std::string& what)
{
    double scale = 0;
    for (const double value : m.values) scale = std::max(scale, std::abs(value));
    for (std::size_t r = 0; r < m.rows; ++r) {
        for (std::size_t c = r + 1; c < m.cols; ++c) {
            if (std::abs(m(r, c) - m(c, r)) > 1e-12 * std::max(1.0, scale)) throw std::invalid_argument(what + " must be symmetric.");
        }
        if (m(r, r) < 0) throw std::invalid_argument(what + " must have a non-negative diagonal.");
    }
}

Matrix multiply(const Matrix& a, const Matrix& b)
{
    Matrix out = Matrix::zeros(a.rows, b.cols);
    for (std::size_t r = 0; r < a.rows; ++r) {
        for (std::size_t k = 0; k < a.cols; ++k) {
            const double factor = a(r, k);
            for (std::size_t c = 0; c < b.cols; ++c) out(r, c) += factor * b(k, c);
        }
    }
    return out;
}

Matrix transpose(const Matrix& a)
{
    Matrix out = Matrix::zeros(a.cols, a.rows);
    for (std::size_t r = 0; r < a.rows; ++r) {
        for (std::size_t c = 0; c < a.cols; ++c) out(c, r) = a(r, c);
    }
    return out;
}

Matrix add(Matrix a, const Matrix& b)
{
    for (std::size_t i = 0; i < a.values.size(); ++i) a.values[i] += b.values[i];
    return a;
}

// The inverse of a small square matrix by Gauss-Jordan elimination with
// partial pivoting; a (numerically) singular matrix is an execution error.
Matrix inverse(Matrix a)
{
    const std::size_t n = a.rows;
    Matrix inv = Matrix::identity(n);
    double scale = 0;
    for (const double value : a.values) scale = std::max(scale, std::abs(value));
    for (std::size_t col = 0; col < n; ++col) {
        std::size_t pivot = col;
        for (std::size_t r = col + 1; r < n; ++r) {
            if (std::abs(a(r, col)) > std::abs(a(pivot, col))) pivot = r;
        }
        if (std::abs(a(pivot, col)) <= 1e-14 * std::max(1.0, scale)) {
            throw std::domain_error("KalmanFilter innovation covariance H P Hᵀ + R is singular.");
        }
        if (pivot != col) {
            for (std::size_t c = 0; c < n; ++c) {
                std::swap(a(pivot, c), a(col, c));
                std::swap(inv(pivot, c), inv(col, c));
            }
        }
        const double d = a(col, col);
        for (std::size_t c = 0; c < n; ++c) {
            a(col, c) /= d;
            inv(col, c) /= d;
        }
        for (std::size_t r = 0; r < n; ++r) {
            if (r == col) continue;
            const double f = a(r, col);
            if (f == 0) continue;
            for (std::size_t c = 0; c < n; ++c) {
                a(r, c) -= f * a(col, c);
                inv(r, c) -= f * inv(col, c);
            }
        }
    }
    return inv;
}

std::vector<std::string> checked_names(std::vector<std::string> names, const std::size_t count, const std::string& what)
{
    if (names.size() != count) {
        throw std::invalid_argument(what + " must name " + std::to_string(count) + " port(s), not " + std::to_string(names.size()) + ".");
    }
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i].empty()) throw std::invalid_argument(what + " must not contain an empty name.");
        for (std::size_t j = 0; j < i; ++j) {
            if (names[i] == names[j]) throw std::invalid_argument(what + " contains '" + names[i] + "' twice.");
        }
    }
    return names;
}

// D = 0 makes StateSpace causal memory; any nonzero entry, direct feedthrough.
Feedthrough state_space_feedthrough(const std::optional<Matrix>& d)
{
    const bool direct = d && std::any_of(d->values.begin(), d->values.end(), [](const double v) { return v != 0; });
    return direct ? Feedthrough::Direct : Feedthrough::None;
}

} // namespace

Matrix Matrix::identity(const std::size_t n)
{
    Matrix m = zeros(n, n);
    for (std::size_t i = 0; i < n; ++i) m(i, i) = 1;
    return m;
}

Matrix matrix_from_json(const boost::json::value& value, const std::string& label)
{
    const auto* rows = value.if_array();
    if (!rows || rows->empty()) throw std::invalid_argument(label + " must be a non-empty array of rows.");
    Matrix m;
    m.rows = rows->size();
    for (const auto& row_value : *rows) {
        const auto* row = row_value.if_array();
        if (!row || row->empty()) throw std::invalid_argument(label + " must be an array of non-empty rows (arrays of numbers).");
        if (m.cols == 0) m.cols = row->size();
        if (row->size() != m.cols) throw std::invalid_argument(label + " rows must all have the same length.");
        for (const auto& entry : *row) {
            if (!entry.is_number()) throw std::invalid_argument(label + " entries must be numbers.");
            m.values.push_back(entry.to_number<double>());
        }
    }
    require_finite(m.values, label);
    return m;
}

std::vector<double> vector_from_json(const boost::json::value& value, const std::string& label)
{
    const auto* array = value.if_array();
    if (!array) throw std::invalid_argument(label + " must be an array of numbers.");
    std::vector<double> out;
    for (const auto& entry : *array) {
        if (!entry.is_number()) throw std::invalid_argument(label + " entries must be numbers.");
        out.push_back(entry.to_number<double>());
    }
    require_finite(out, label);
    return out;
}

std::vector<std::string> names_from_json(const boost::json::value& value, const std::string& label)
{
    const auto* array = value.if_array();
    if (!array) throw std::invalid_argument(label + " must be an array of names.");
    std::vector<std::string> out;
    for (const auto& entry : *array) {
        if (!entry.is_string()) throw std::invalid_argument(label + " entries must be strings.");
        out.emplace_back(entry.as_string());
    }
    return out;
}

StateSpace::StateSpace(Matrix a, Matrix b, Matrix c, std::optional<Matrix> d, std::vector<double> initial_state,
                       std::vector<std::string> input_names, std::vector<std::string> output_names,
                       const std::optional<double> design_rate_hz)
    : Element("StateSpace", true, state_space_feedthrough(d)), a_(std::move(a)), b_(std::move(b)), c_(std::move(c)),
      design_rate_(design_rate_hz)
{
    const std::size_t n = a_.rows;
    if (n == 0 || n > kMaxStates) throw std::invalid_argument("StateSpace needs 1 to 32 states.");
    require_shape(a_, n, n, "StateSpace A");
    if (b_.rows != n) throw std::invalid_argument("StateSpace B must have one row per state.");
    if (c_.cols != n) throw std::invalid_argument("StateSpace C must have one column per state.");
    const std::size_t m = b_.cols, p = c_.rows;
    if (m == 0 || m > kMaxPorts || p == 0 || p > kMaxPorts) throw std::invalid_argument("StateSpace needs 1 to 16 inputs and outputs.");
    d_ = d ? std::move(*d) : Matrix::zeros(p, m);
    require_shape(d_, p, m, "StateSpace D");
    if (initial_state.empty()) initial_state.assign(n, 0.0);
    if (initial_state.size() != n) throw std::invalid_argument("StateSpace initial_state must have one value per state.");
    require_finite(initial_state, "StateSpace initial_state");
    input_names = checked_names(std::move(input_names), m, "StateSpace input_names");
    output_names = checked_names(std::move(output_names), p, "StateSpace output_names");

    direct_ = feedthrough() == Feedthrough::Direct;
    x_ = std::move(initial_state);
    next_.assign(n, 0.0);
    u_.assign(m, 0.0);
    y_.assign(p, 0.0);
    // Causal memory publishes y[0] = C x[0] before the first step.
    for (std::size_t r = 0; r < p; ++r) {
        for (std::size_t k = 0; k < n; ++k) y_[r] += c_(r, k) * x_[k];
    }
    for (std::size_t i = 0; i < m; ++i) register_input(i, input_names[i], SignalType::F64, nullptr);
    for (std::size_t i = 0; i < p; ++i) register_output(i, output_names[i], SignalType::F64, &y_[i]);
}

void StateSpace::step()
{
    const std::size_t n = x_.size(), m = u_.size(), p = y_.size();
    for (std::size_t i = 0; i < m; ++i) {
        u_[i] = read_input<double>(i);
        if (!std::isfinite(u_[i])) throw std::domain_error("StateSpace input must be finite.");
    }
    if (direct_) {
        for (std::size_t r = 0; r < p; ++r) {
            double sum = 0;
            for (std::size_t k = 0; k < n; ++k) sum += c_(r, k) * x_[k];
            for (std::size_t k = 0; k < m; ++k) sum += d_(r, k) * u_[k];
            y_[r] = sum;
        }
    }
    for (std::size_t r = 0; r < n; ++r) {
        double sum = 0;
        for (std::size_t k = 0; k < n; ++k) sum += a_(r, k) * x_[k];
        for (std::size_t k = 0; k < m; ++k) sum += b_(r, k) * u_[k];
        next_[r] = sum;
    }
    for (const double value : next_) {
        if (!std::isfinite(value)) throw std::domain_error("StateSpace state became non-finite.");
    }
    x_.swap(next_);
    if (!direct_) {
        // Staged for the next step: y[n+1] = C x[n+1].
        for (std::size_t r = 0; r < p; ++r) {
            double sum = 0;
            for (std::size_t k = 0; k < n; ++k) sum += c_(r, k) * x_[k];
            y_[r] = sum;
        }
    }
}

KalmanFilter::KalmanFilter(Matrix a, Matrix h, Matrix q, Matrix r, std::vector<double> initial_state, Matrix initial_covariance,
                           std::vector<std::string> measurement_names, std::vector<std::string> output_names,
                           const std::optional<double> design_rate_hz)
    : Element("KalmanFilter", true), a_(std::move(a)), h_(std::move(h)), q_(std::move(q)), r_(std::move(r)),
      p_(std::move(initial_covariance)), design_rate_(design_rate_hz)
{
    const std::size_t n = a_.rows;
    if (n == 0 || n > kMaxStates) throw std::invalid_argument("KalmanFilter needs 1 to 32 states.");
    require_shape(a_, n, n, "KalmanFilter A");
    if (h_.cols != n) throw std::invalid_argument("KalmanFilter H must have one column per state.");
    const std::size_t m = h_.rows;
    if (m == 0 || m > kMaxPorts) throw std::invalid_argument("KalmanFilter needs 1 to 16 measurements.");
    require_shape(q_, n, n, "KalmanFilter Q");
    require_shape(r_, m, m, "KalmanFilter R");
    require_shape(p_, n, n, "KalmanFilter initial_covariance");
    require_symmetric(q_, "KalmanFilter Q");
    require_symmetric(r_, "KalmanFilter R");
    require_symmetric(p_, "KalmanFilter initial_covariance");
    if (initial_state.empty()) initial_state.assign(n, 0.0);
    if (initial_state.size() != n) throw std::invalid_argument("KalmanFilter initial_state must have one value per state.");
    require_finite(initial_state, "KalmanFilter initial_state");
    measurement_names = checked_names(std::move(measurement_names), m, "KalmanFilter measurement_names");
    output_names = checked_names(std::move(output_names), 2 * n, "KalmanFilter output_names (estimates, then variances)");
    x_ = std::move(initial_state);
    k_ = Matrix::zeros(n, m);
    outputs_.assign(2 * n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        outputs_[i] = x_[i];
        outputs_[n + i] = p_(i, i);
    }
    for (std::size_t i = 0; i < m; ++i) register_input(i, measurement_names[i], SignalType::F64, nullptr);
    for (std::size_t i = 0; i < 2 * n; ++i) register_output(i, output_names[i], SignalType::F64, &outputs_[i]);
}

void KalmanFilter::step()
{
    const std::size_t n = x_.size(), m = h_.rows;
    Matrix z = Matrix::zeros(m, 1);
    for (std::size_t i = 0; i < m; ++i) {
        z(i, 0) = read_input<double>(i);
        if (!std::isfinite(z(i, 0))) throw std::domain_error("KalmanFilter measurement must be finite.");
    }
    const Matrix x = Matrix{n, 1, x_};
    const Matrix ht = transpose(h_);
    // Measurement update (Welch & Bishop, Table 1-2), Joseph covariance form.
    const Matrix pht = multiply(p_, ht);
    const Matrix s = add(multiply(h_, pht), r_);
    k_ = multiply(pht, inverse(s));
    Matrix innovation = z;
    const Matrix hx = multiply(h_, x);
    for (std::size_t i = 0; i < m; ++i) innovation(i, 0) -= hx(i, 0);
    const Matrix estimate = add(x, multiply(k_, innovation));
    Matrix i_kh = Matrix::identity(n);
    const Matrix kh = multiply(k_, h_);
    for (std::size_t i = 0; i < i_kh.values.size(); ++i) i_kh.values[i] -= kh.values[i];
    const Matrix posterior = add(multiply(multiply(i_kh, p_), transpose(i_kh)), multiply(multiply(k_, r_), transpose(k_)));
    for (std::size_t i = 0; i < n; ++i) {
        outputs_[i] = estimate(i, 0);
        outputs_[n + i] = posterior(i, i);
    }
    // Time update (Table 1-1) for the next step: x⁻ = A x̂, P⁻ = A P Aᵀ + Q.
    const Matrix next_x = multiply(a_, estimate);
    Matrix next_p = add(multiply(multiply(a_, posterior), transpose(a_)), q_);
    for (const double value : next_x.values) {
        if (!std::isfinite(value)) throw std::domain_error("KalmanFilter estimate became non-finite.");
    }
    x_ = next_x.values;
    p_ = std::move(next_p);
}

} // namespace s7
