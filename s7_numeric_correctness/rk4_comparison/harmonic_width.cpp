// SPDX-License-Identifier: GPL-3.0-or-later
// Native harmonic-oscillator controls with matching operation order across formats.
#include <array>
#include <bit>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdfloat>
#include <string>
#include <string_view>

namespace {
template<class Real>
using State = std::array<Real, 2>;

template<class Real>
State<Real> slope(const State<Real>& u)
{
    return {-u[1], u[0]};
}

template<class Real>
State<Real> add(State<Real> state, const State<Real>& delta, Real scale)
{
    state[0] += scale*delta[0];
    state[1] += scale*delta[1];
    return state;
}

template<class Real>
State<Real> rk4(State<Real> u, Real h)
{
    const auto a = slope(u);
    const auto b = slope(add(u, a, h/2));
    const auto c = slope(add(u, b, h/2));
    const auto d = slope(add(u, c, h));
    for (std::size_t coordinate = 0; coordinate < u.size(); ++coordinate)
        u[coordinate] += h*(a[coordinate]+2*b[coordinate]+2*c[coordinate]+d[coordinate])/6;
    return u;
}

template<class Real>
void write_trajectory(bool gauss, std::uint64_t rate, std::uint64_t count)
{
    const Real h = Real{1}/static_cast<Real>(rate);
    const Real a = 1-h*h/12, b = h/2;
    const Real denominator = a*a+b*b;
    // The real and imaginary parts of R(ih)-1. Keeping the small increment
    // separate avoids rounding the real part of R itself before every step.
    const Real re = -2*b*b/denominator, im = 2*a*b/denominator;
    State<Real> state{1, 0};
    for (std::uint64_t n = 0; n < count; ++n) {
        std::cout.write(reinterpret_cast<const char*>(state.data()), 2*sizeof(Real));
        if (gauss) {
            const auto [x, y] = state;
            state = {x+(re*x-im*y), y+(im*x+re*y)};
        } else {
            state = rk4(state, h);
        }
    }
}
} // namespace

int main(int argc, char** argv)
{
    static_assert(std::endian::native == std::endian::little);
    static_assert(sizeof(double) == 8 && std::numeric_limits<double>::digits == 53);
    static_assert(sizeof(std::float128_t) == 16 && std::numeric_limits<std::float128_t>::digits == 113);
    if (argc != 5) {
        std::cerr << "usage: harmonic-width F64|F128 gauss|rk4 RATE SAMPLES\n";
        return 2;
    }
    const std::string_view format(argv[1]), method(argv[2]);
    const auto rate = std::stoull(argv[3]), count = std::stoull(argv[4]);
    if ((method != "gauss" && method != "rk4") || !std::has_single_bit(rate) || count == 0) return 2;
    if (format == "F64")
        write_trajectory<double>(method == "gauss", rate, count);
    else if (format == "F128")
        write_trajectory<std::float128_t>(method == "gauss", rate, count);
    else
        return 2;
    return std::cout ? 0 : 4;
}
