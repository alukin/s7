// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/state_space.hpp"
#include "s7/signal_values.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace s7 {
namespace {

constexpr std::size_t kMaxStates = 32;
constexpr std::size_t kMaxPorts = 16;

template <typename Real>
bool all_finite(const std::vector<Real>& values)
{
    return std::ranges::all_of(values, [](Real value) { return math::isfinite(value); });
}

template <typename Real>
void require_shape(const MatrixT<Real>& m, const std::size_t rows, const std::size_t cols, const std::string& what)
{
    if (m.rows != rows || m.cols != cols) {
        throw std::invalid_argument(what + " must be " + std::to_string(rows) + "x" + std::to_string(cols) + ", not " +
                                    std::to_string(m.rows) + "x" + std::to_string(m.cols) + ".");
    }
    if (m.values.size() != rows * cols) throw std::invalid_argument(what + " has missing or excess entries.");
    if (!all_finite(m.values)) throw std::invalid_argument(what + " must be finite.");
}

template <typename Real>
Real matrix_scale(const MatrixT<Real>& m)
{
    Real scale = 0;
    for (const Real value : m.values) scale = std::max(scale, math::abs(value));
    return scale;
}

template <typename Real>
void require_symmetric(const MatrixT<Real>& m, const std::string& what)
{
    const Real scale = matrix_scale(m);
    const Real tolerance = [&] {
        if constexpr (std::is_same_v<Real, double>) return 1e-12 * std::max(1.0, scale);
        else return (64 * std::numeric_limits<Real>::epsilon()) * scale;
    }();
    for (std::size_t r = 0; r < m.rows; ++r) {
        for (std::size_t c = r + 1; c < m.cols; ++c) {
            if (math::abs(m(r, c) - m(c, r)) > tolerance) throw std::invalid_argument(what + " must be symmetric.");
        }
        if (m(r, r) < 0) throw std::invalid_argument(what + " must have a non-negative diagonal.");
    }
}

template <typename Real>
MatrixT<Real> multiply(const MatrixT<Real>& a, const MatrixT<Real>& b)
{
    auto out = MatrixT<Real>::zeros(a.rows, b.cols);
    for (std::size_t r = 0; r < a.rows; ++r) {
        for (std::size_t k = 0; k < a.cols; ++k) {
            const Real factor = a(r, k);
            for (std::size_t c = 0; c < b.cols; ++c) out(r, c) += factor * b(k, c);
        }
    }
    return out;
}

template <typename Real>
MatrixT<Real> transpose(const MatrixT<Real>& a)
{
    auto out = MatrixT<Real>::zeros(a.cols, a.rows);
    for (std::size_t r = 0; r < a.rows; ++r) {
        for (std::size_t c = 0; c < a.cols; ++c) out(c, r) = a(r, c);
    }
    return out;
}

template <typename Real>
MatrixT<Real> add(MatrixT<Real> a, const MatrixT<Real>& b)
{
    for (std::size_t i = 0; i < a.values.size(); ++i) a.values[i] += b.values[i];
    return a;
}

// Solve a small system with one or more right-hand sides by Gauss-Jordan
// elimination with partial pivoting.
template <typename Real>
MatrixT<Real> solve(MatrixT<Real> a, MatrixT<Real> rhs)
{
    const std::size_t n = a.rows;
    if (!all_finite(a.values) || !all_finite(rhs.values)) {
        throw std::domain_error("KalmanFilter innovation system became non-finite.");
    }
    const Real scale = matrix_scale(a);
    const Real tolerance = [&] {
        if constexpr (std::is_same_v<Real, double>) return 1e-14 * std::max(1.0, scale);
        else return (64 * std::numeric_limits<Real>::epsilon()) * scale;
    }();
    for (std::size_t col = 0; col < n; ++col) {
        std::size_t pivot = col;
        for (std::size_t r = col + 1; r < n; ++r) {
            if (math::abs(a(r, col)) > math::abs(a(pivot, col))) pivot = r;
        }
        if (math::abs(a(pivot, col)) <= tolerance) {
            throw std::domain_error("KalmanFilter innovation covariance H P Hᵀ + R is singular.");
        }
        if (pivot != col) {
            for (std::size_t c = 0; c < n; ++c) std::swap(a(pivot, c), a(col, c));
            for (std::size_t c = 0; c < rhs.cols; ++c) std::swap(rhs(pivot, c), rhs(col, c));
        }
        const Real d = a(col, col);
        for (std::size_t c = 0; c < n; ++c) a(col, c) /= d;
        for (std::size_t c = 0; c < rhs.cols; ++c) rhs(col, c) /= d;
        for (std::size_t r = 0; r < n; ++r) {
            if (r == col) continue;
            const Real f = a(r, col);
            if (f == 0) continue;
            for (std::size_t c = 0; c < n; ++c) a(r, c) -= f * a(col, c);
            for (std::size_t c = 0; c < rhs.cols; ++c) rhs(r, c) -= f * rhs(col, c);
        }
    }
    return rhs;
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
template <typename Real>
Feedthrough state_space_feedthrough(const std::optional<MatrixT<Real>>& d)
{
    const bool direct = d && std::ranges::any_of(d->values, [](Real v) { return v != 0; });
    return direct ? Feedthrough::Direct : Feedthrough::None;
}

} // namespace

template <SignalType Type>
MatrixT<signal_storage_t<Type>> matrix_from_json(const boost::json::value& value, const std::string& label)
{
    const auto* rows = value.if_array();
    if (!rows || rows->empty()) throw std::invalid_argument(label + " must be a non-empty array of rows.");
    MatrixT<signal_storage_t<Type>> m;
    m.rows = rows->size();
    for (const auto& row_value : *rows) {
        const auto* row = row_value.if_array();
        if (!row || row->empty()) throw std::invalid_argument(label + " must be an array of non-empty rows (arrays of numbers).");
        if (m.cols == 0) m.cols = row->size();
        if (row->size() != m.cols) throw std::invalid_argument(label + " rows must all have the same length.");
        for (const auto& entry : *row) {
            m.values.push_back(signal_value_from_json<Type>(entry, label));
        }
    }
    return m;
}

template <SignalType Type>
std::vector<signal_storage_t<Type>> vector_from_json(const boost::json::value& value, const std::string& label)
{
    const auto* array = value.if_array();
    if (!array) throw std::invalid_argument(label + " must be an array of numbers.");
    std::vector<signal_storage_t<Type>> out;
    out.reserve(array->size());
    for (const auto& entry : *array) {
        out.push_back(signal_value_from_json<Type>(entry, label));
    }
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

template <SignalType Type>
StateSpaceT<Type>::StateSpaceT(Matrix a, Matrix b, Matrix c, std::optional<Matrix> d, std::vector<Real> initial_state,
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
    require_shape(b_, n, m, "StateSpace B");
    require_shape(c_, p, n, "StateSpace C");
    d_ = d ? std::move(*d) : Matrix::zeros(p, m);
    require_shape(d_, p, m, "StateSpace D");
    if (initial_state.empty()) initial_state.resize(n);
    if (initial_state.size() != n) throw std::invalid_argument("StateSpace initial_state must have one value per state.");
    if (!all_finite(initial_state)) throw std::invalid_argument("StateSpace initial_state must be finite.");
    input_names = checked_names(std::move(input_names), m, "StateSpace input_names");
    output_names = checked_names(std::move(output_names), p, "StateSpace output_names");

    direct_ = feedthrough() == Feedthrough::Direct;
    x_ = std::move(initial_state);
    next_.resize(n);
    u_.resize(m);
    y_.resize(p);
    next_y_.resize(p);
    // Causal memory publishes y[0] = C x[0] before the first step.
    for (std::size_t r = 0; r < p; ++r) {
        for (std::size_t k = 0; k < n; ++k) y_[r] += c_(r, k) * x_[k];
    }
    if (!all_finite(y_)) throw std::invalid_argument("StateSpace initial output became non-finite.");
    for (std::size_t i = 0; i < m; ++i) register_input(i, input_names[i], Type, nullptr);
    for (std::size_t i = 0; i < p; ++i) register_output(i, output_names[i], Type, &y_[i]);
}

template <SignalType Type>
void StateSpaceT<Type>::step()
{
    const std::size_t n = x_.size(), m = u_.size(), p = y_.size();
    for (std::size_t i = 0; i < m; ++i) {
        u_[i] = read_input<Real>(i);
        if (!math::isfinite(u_[i])) throw std::domain_error("StateSpace input must be finite.");
    }
    for (std::size_t r = 0; r < n; ++r) {
        Real sum = 0;
        for (std::size_t k = 0; k < n; ++k) sum += a_(r, k) * x_[k];
        for (std::size_t k = 0; k < m; ++k) sum += b_(r, k) * u_[k];
        next_[r] = sum;
    }
    if (!all_finite(next_)) throw std::domain_error("StateSpace state became non-finite.");
    // Direct feedthrough reads x[n]. The causal-memory output is staged from x[n+1].
    const auto& output_state = direct_ ? x_ : next_;
    for (std::size_t r = 0; r < p; ++r) {
        Real sum = 0;
        for (std::size_t k = 0; k < n; ++k) sum += c_(r, k) * output_state[k];
        if (direct_) for (std::size_t k = 0; k < m; ++k) sum += d_(r, k) * u_[k];
        next_y_[r] = sum;
    }
    if (!all_finite(next_y_)) throw std::domain_error("StateSpace output became non-finite.");
    x_.swap(next_);
    std::ranges::copy(next_y_, y_.begin());
}

template <SignalType Type>
KalmanFilterT<Type>::KalmanFilterT(Matrix a, Matrix h, Matrix q, Matrix r, std::vector<Real> initial_state,
                                 Matrix initial_covariance, std::vector<std::string> measurement_names,
                                 std::vector<std::string> output_names, const std::optional<double> design_rate_hz)
    : Element("KalmanFilter", true), a_(std::move(a)), h_(std::move(h)), q_(std::move(q)), r_(std::move(r)),
      p_(std::move(initial_covariance)), design_rate_(design_rate_hz)
{
    const std::size_t n = a_.rows;
    if (n == 0 || n > kMaxStates) throw std::invalid_argument("KalmanFilter needs 1 to 32 states.");
    require_shape(a_, n, n, "KalmanFilter A");
    if (h_.cols != n) throw std::invalid_argument("KalmanFilter H must have one column per state.");
    const std::size_t m = h_.rows;
    if (m == 0 || m > kMaxPorts) throw std::invalid_argument("KalmanFilter needs 1 to 16 measurements.");
    require_shape(h_, m, n, "KalmanFilter H");
    require_shape(q_, n, n, "KalmanFilter Q");
    require_shape(r_, m, m, "KalmanFilter R");
    require_shape(p_, n, n, "KalmanFilter initial_covariance");
    require_symmetric(q_, "KalmanFilter Q");
    require_symmetric(r_, "KalmanFilter R");
    require_symmetric(p_, "KalmanFilter initial_covariance");
    if (initial_state.empty()) initial_state.resize(n);
    if (initial_state.size() != n) throw std::invalid_argument("KalmanFilter initial_state must have one value per state.");
    if (!all_finite(initial_state)) throw std::invalid_argument("KalmanFilter initial_state must be finite.");
    measurement_names = checked_names(std::move(measurement_names), m, "KalmanFilter measurement_names");
    output_names = checked_names(std::move(output_names), 2 * n, "KalmanFilter output_names (estimates, then variances)");
    x_ = std::move(initial_state);
    k_ = Matrix::zeros(n, m);
    outputs_.resize(2 * n);
    for (std::size_t i = 0; i < n; ++i) {
        outputs_[i] = x_[i];
        outputs_[n + i] = p_(i, i);
    }
    for (std::size_t i = 0; i < m; ++i) register_input(i, measurement_names[i], Type, nullptr);
    for (std::size_t i = 0; i < 2 * n; ++i) register_output(i, output_names[i], Type, &outputs_[i]);
}

template <SignalType Type>
void KalmanFilterT<Type>::step()
{
    const std::size_t n = x_.size(), m = h_.rows;
    Matrix z = Matrix::zeros(m, 1);
    for (std::size_t i = 0; i < m; ++i) {
        z(i, 0) = read_input<Real>(i);
        if (!math::isfinite(z(i, 0))) throw std::domain_error("KalmanFilter measurement must be finite.");
    }
    const Matrix x = Matrix{n, 1, x_};
    const Matrix ht = transpose(h_);
    // Measurement update (Welch & Bishop, Table 1-2), Joseph covariance form.
    const Matrix pht = multiply(p_, ht);
    const Matrix s = add(multiply(h_, pht), r_);
    auto gain = [&] {
        if constexpr (Type == SignalType::F64) {
            return multiply(pht, solve(s, Matrix::identity(m)));
        } else {
            // Solve K S = P Hᵀ directly. S⁻¹ itself can overflow for a tiny
            // innovation covariance even when the gain is well scaled.
            return transpose(solve(transpose(s), transpose(pht)));
        }
    }();
    Matrix innovation = z;
    const Matrix hx = multiply(h_, x);
    for (std::size_t i = 0; i < m; ++i) innovation(i, 0) -= hx(i, 0);
    const Matrix estimate = add(x, multiply(gain, innovation));
    Matrix i_kh = Matrix::identity(n);
    const Matrix kh = multiply(gain, h_);
    for (std::size_t i = 0; i < i_kh.values.size(); ++i) i_kh.values[i] -= kh.values[i];
    const Matrix posterior = add(multiply(multiply(i_kh, p_), transpose(i_kh)),
                                 multiply(multiply(gain, r_), transpose(gain)));
    // Time update (Table 1-1) for the next step: x⁻ = A x̂, P⁻ = A P Aᵀ + Q.
    Matrix next_x = multiply(a_, estimate);
    Matrix next_p = add(multiply(multiply(a_, posterior), transpose(a_)), q_);
    if (!all_finite(estimate.values) || !all_finite(next_x.values)) {
        throw std::domain_error("KalmanFilter estimate became non-finite.");
    }
    if (!all_finite(posterior.values) || !all_finite(next_p.values)) {
        throw std::domain_error("KalmanFilter covariance became non-finite.");
    }
    for (std::size_t i = 0; i < n; ++i) {
        outputs_[i] = estimate(i, 0);
        outputs_[n + i] = posterior(i, i);
    }
    k_ = std::move(gain);
    x_ = std::move(next_x.values);
    p_ = std::move(next_p);
}

template class StateSpaceT<SignalType::F64>;
template class StateSpaceT<SignalType::F128>;
template class KalmanFilterT<SignalType::F64>;
template class KalmanFilterT<SignalType::F128>;
template Matrix matrix_from_json<SignalType::F64>(const boost::json::value&, const std::string&);
template MatrixT<float128_t> matrix_from_json<SignalType::F128>(const boost::json::value&, const std::string&);
template std::vector<double> vector_from_json<SignalType::F64>(const boost::json::value&, const std::string&);
template std::vector<float128_t> vector_from_json<SignalType::F128>(const boost::json::value&, const std::string&);

} // namespace s7
