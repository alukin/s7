// SPDX-License-Identifier: GPL-3.0-or-later
// Independent binary128 stage-position solve for the nonlinear test graphs.
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdfloat>
#include <string>
#include <string_view>

namespace {
using Wide = std::float128_t;

template<std::size_t Size>
using State = std::array<Wide, Size>;

State<2> derivative(const State<2>& u)
{
    const auto [q, v] = u;
    return {v, -q-q*q*q};
}

State<4> derivative(const State<4>& u)
{
    const auto [q, v, s, c] = u;
    return {v, -s, c*v, -s*v};
}

struct Gauss {
    Wide h;
    Wide a12;
    Wide a21;
    unsigned iterations;

    template<std::size_t Size, class Field>
    State<Size> advance(State<Size> state, const Field& field) const
    {
        auto first = field(state);
        auto second = first;
        for (unsigned n = 0; n < iterations; ++n) {
            State<Size> a{}, b{};
            for (std::size_t i = 0; i < Size; ++i) {
                a[i] = state[i]+h*(first[i]/4+a12*second[i]);
                b[i] = state[i]+h*(a21*first[i]+second[i]/4);
            }
            first = field(a);
            second = field(b);
        }
        for (std::size_t i = 0; i < Size; ++i)
            state[i] += h*(first[i]+second[i])/2;
        return state;
    }
};

template<std::size_t Size, class Field>
void write_grid(const Gauss& scheme, State<Size> state, std::uint64_t count, const Field& field)
{
    for (std::uint64_t n = 0; n < count; ++n) {
        std::cout.write(reinterpret_cast<const char*>(state.data()), Size*sizeof(Wide));
        if (n+1 < count) state = scheme.advance(state, field);
    }
}
} // namespace

int main(int argc, char** argv)
{
    static_assert(std::endian::native == std::endian::little);
    static_assert(sizeof(Wide) == 16 && std::numeric_limits<Wide>::digits == 113);
    if (argc != 7 && argc != 9) return 2;
    const std::string_view model(argv[1]), mode(argv[2]);
    const bool exact = mode == "exact-wide";
    if (!exact && mode != "stored-16" && mode != "stored-24" && mode != "exact-tableau" && mode != "exact-step") return 2;
    const auto rate = std::stoull(argv[3]), count = std::stoull(argv[4]);
    if (rate == 0 || count == 0) return 2;
    Gauss scheme{
        exact || mode == "exact-step" ? Wide{1}/static_cast<Wide>(rate) : static_cast<Wide>(1.0/static_cast<double>(rate)),
        static_cast<Wide>(.25-0.28867513459481288225),
        static_cast<Wide>(.25+0.28867513459481288225),
        mode == "stored-16" ? 16u : 24u,
    };
    if (exact || mode == "exact-tableau") {
        const Wide offset = std::sqrt(Wide{3})/6;
        scheme.a12 = Wide{.25}-offset;
        scheme.a21 = Wide{.25}+offset;
    }
    if (model == "duffing" && argc == 7)
        write_grid(scheme, State<2>{std::stod(argv[5]), std::stod(argv[6])}, count,
                   [](const State<2>& state) { return derivative(state); });
    else if (model == "pendulum" && argc == 9)
        write_grid(scheme, State<4>{std::stod(argv[5]), std::stod(argv[6]), std::stod(argv[7]), std::stod(argv[8])}, count,
                   [](const State<4>& state) { return derivative(state); });
    else if (model == "stuart" && argc == 9) {
        const Wide a = std::stod(argv[7]);
        const Wide omega = std::stod(argv[8]);
        write_grid(scheme, State<2>{std::stod(argv[5]), std::stod(argv[6])}, count, [a, omega](const State<2>& state) {
            const auto [x, y] = state;
            const Wide gain = a*(1-x*x-y*y);
            return State<2>{gain*x-omega*y, omega*x+gain*y};
        });
    }
    else
        return 2;
    return std::cout ? 0 : 4;
}
