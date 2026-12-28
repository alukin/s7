// SPDX-License-Identifier: GPL-3.0-or-later
// Independent scalar recurrences. No S7 headers or library linkage.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {
using State = std::array<double, 4>;
using Stages = std::array<double, 8>;
using System = std::array<Stages, 8>;
using Clock = std::chrono::steady_clock;

struct Model {
    std::string_view name;
    std::size_t size;
    double first;
    double second;
    std::size_t evaluations = 0;
    std::size_t solves = 0;

    State f(const State& z)
    {
        ++evaluations;
        const auto [x, y, s, c] = z;
        if (name == "pendulum") {
            if (size == 4) return {y, -s, c*y, -s*y};
            return {y, -std::sin(x)};
        }
        if (name == "duffing") return {y, -x - x*x*x};
        if (name == "stuart") {
            const auto gain = first*(1-x*x-y*y);
            return {gain*x-second*y, second*x+gain*y};
        }
        if (name == "logistic") return {first*x*(1-x)};
        if (name == "quadrature") {
            const double x2 = x*x;
            return {1., x2*x2*(first+second*x2)};
        }
        if (name == "harmonic") return {-y, x};
        throw std::invalid_argument("unknown model");
    }
};

State plus(State base, const State& increment, double multiplier, std::size_t size)
{
    for (std::size_t i = 0; i < size; ++i) base[i] += multiplier*increment[i];
    return base;
}

double norm(const Stages& data, std::size_t size)
{
    double result = 0;
    for (std::size_t i=0; i<size; ++i) {
        if (!std::isfinite(data[i])) return std::numeric_limits<double>::infinity();
        result = std::max(result, std::abs(data[i]));
    }
    return result;
}

Stages solve(System matrix, Stages rhs, std::size_t size)
{
    for (std::size_t col=0; col<size; ++col) {
        std::size_t pivot=col;
        for (std::size_t row=col+1; row<size; ++row)
            if (std::abs(matrix[row][col]) > std::abs(matrix[pivot][col])) pivot=row;
        if (!(std::abs(matrix[pivot][col]) > 1e-15)) throw std::runtime_error("singular");
        std::swap(matrix[col], matrix[pivot]);
        std::swap(rhs[col], rhs[pivot]);
        for (std::size_t row=col+1; row<size; ++row) {
            const double multiplier = matrix[row][col]/matrix[col][col];
            for (std::size_t k=col+1; k<size; ++k) matrix[row][k]-=multiplier*matrix[col][k];
            rhs[row]-=multiplier*rhs[col];
        }
    }
    for (std::size_t i=size; i-- > 0;) {
        for (std::size_t j=i+1; j<size; ++j) rhs[i]-=matrix[i][j]*rhs[j];
        rhs[i]/=matrix[i][i];
    }
    return rhs;
}

State gauss(Model& model, const State& base, double h)
{
    constexpr double b = 0.28867513459481288225;
    if (model.name == "quadrature") {
        // u'=1 gives both stage abscissae directly. The y stage cannot affect y'.
        const State first{base[0]+h*(.5-b), base[1]};
        const State second{base[0]+h*(.5+b), base[1]};
        return {base[0]+h, base[1]+h*(model.f(first)[1]+model.f(second)[1])/2};
    }
    const auto count = model.size;
    const auto total = 2*count;
    // Solve for the stage positions, rather than the derivatives S7 solves for.
    const auto residual = [&](const Stages& z) {
        State a{}, bstate{};
        std::copy_n(z.begin(), count, a.begin());
        std::copy_n(z.begin()+count, count, bstate.begin());
        const auto fa = model.f(a), fb = model.f(bstate);
        Stages r{};
        for (std::size_t i=0; i<count; ++i) {
            r[i] = a[i]-base[i]-h*(fa[i]/4+(.25-b)*fb[i]);
            r[count+i] = bstate[i]-base[i]-h*((.25+b)*fa[i]+fb[i]/4);
        }
        return r;
    };
    Stages z{};
    std::copy_n(base.begin(), count, z.begin());
    std::copy_n(base.begin(), count, z.begin()+count);
    auto r = residual(z);
    for (int iteration=0; iteration<18; ++iteration) {
        const double old_norm = norm(r,total);
        if (old_norm <= 5e-14*(1+norm(z,total))) {
            State a{}, bstate{};
            std::copy_n(z.begin(), count, a.begin());
            std::copy_n(z.begin()+count, count, bstate.begin());
            const auto fa = model.f(a), fb = model.f(bstate);
            State result = base;
            for (std::size_t i=0; i<count; ++i) result[i] += h*(fa[i]+fb[i])/2;
            return result;
        }
        System jacobian{};
        for (std::size_t i=0; i<total; ++i) {
            auto a=z, bpoint=z;
            const double delta=6e-6*std::max(1.,std::abs(z[i]));
            a[i]+=delta;
            bpoint[i]-=delta;
            const auto ra=residual(a), rb=residual(bpoint);
            for (std::size_t j=0; j<total; ++j) jacobian[j][i]=(ra[j]-rb[j])/(a[i]-bpoint[i]);
        }
        const auto correction=solve(jacobian,r,total);
        ++model.solves;
        bool improved=false;
        for (double scale=1; scale>=1./2048; scale/=2) {
            auto candidate=z;
            for (std::size_t i=0; i<total; ++i) candidate[i]-=scale*correction[i];
            auto new_r=residual(candidate);
            if (norm(new_r,total)<old_norm) {
                z=candidate;
                r=new_r;
                improved=true;
                break;
            }
        }
        if (!improved) throw std::runtime_error("newton_line_search");
    }
    throw std::runtime_error("newton_limit");
}

State advance(Model& model, std::string_view method, const State& base, double h)
{
    const auto count=model.size;
    if (method=="gauss") return gauss(model,base,h);
    const auto a=model.f(base);
    if (method=="euler") return plus(base,a,h,count);
    if (method=="cromer") {
        const auto v=base[1]+h*a[1];
        return {base[0]+h*v,v};
    }
    if (method=="rk4") {
        const auto b=model.f(plus(base,a,h/2,count));
        const auto c=model.f(plus(base,b,h/2,count));
        const auto d=model.f(plus(base,c,h,count));
        State z=base;
        for (std::size_t i=0; i<count; ++i) z[i]+=h*(a[i]+2*b[i]+2*c[i]+d[i])/6;
        return z;
    }
    if (method!="trap") throw std::invalid_argument("unknown method");
    auto z=plus(base,a,h,count);
    for (int k=0; k<64; ++k) {
        const auto trial=model.f(z);
        State candidate=base;
        bool converged=true;
        for (std::size_t i=0; i<count; ++i) {
            candidate[i]+=(a[i]+trial[i])*(h/2);
            const auto scale=std::max({std::abs(candidate[i]),std::abs(z[i]),std::abs(base[i])});
            constexpr auto relative=8*std::numeric_limits<double>::epsilon();
            const bool component=scale>1 ? std::abs(candidate[i]/scale-z[i]/scale)<=relative :
                std::abs(candidate[i]-z[i])<=std::max(std::numeric_limits<double>::denorm_min(),relative*scale);
            converged=converged && component && std::isfinite(candidate[i]);
        }
        if (converged) return candidate;
        z=candidate;
    }
    throw std::runtime_error("fixed_point_limit");
}

State checked_advance(Model& model, std::string_view method, const State& state, double step)
{
    State candidate = advance(model, method, state, step);
    if (!std::all_of(candidate.begin(), candidate.end(), [](double x) { return std::isfinite(x); }))
        throw std::runtime_error("nonfinite");
    return candidate;
}

void benchmark(Model initial_model, std::string_view method, State initial, double step,
               std::uint64_t count, std::uint64_t warmups, std::uint64_t repetitions)
{
    if (count == 0 || repetitions == 0 || warmups > std::numeric_limits<std::uint64_t>::max()-repetitions)
        throw std::invalid_argument("invalid benchmark counts");
    for (std::uint64_t run = 0; run < warmups+repetitions; ++run) {
        State state = initial, published{};
        Model model = initial_model;
        const auto start = Clock::now();
        for (std::uint64_t n = 0; n < count; ++n) {
            published = state;
            state = checked_advance(model, method, state, step);
        }
        const auto stepping = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();
        if (run < warmups) continue;
        std::cout << "bench " << stepping << ' ' << model.evaluations << ' ' << model.solves;
        for (std::size_t i = 0; i < model.size; ++i) std::cout << ' ' << published[i];
        for (std::size_t i = 0; i < model.size; ++i) std::cout << ' ' << state[i];
        std::cout << '\n';
    }
}
} // namespace

int main(int argc, char** argv)
{
    const bool timing = argc >= 11 && std::string_view(argv[argc-3]) == "--benchmark";
    const int initial_end = argc - (timing ? 3 : 0);
    if (initial_end<8 || initial_end>11) {
        std::cerr << "usage: control MODEL METHOD RATE COUNT PARAM1 PARAM2 INITIAL..."
                     " [--benchmark WARMUPS REPETITIONS]\n";
        return 2;
    }
    Model model{argv[1],static_cast<std::size_t>(initial_end-7),std::stod(argv[5]),std::stod(argv[6])};
    const auto method=std::string_view(argv[2]);
    const auto count=std::stoull(argv[4]);
    const auto step=1/std::stod(argv[3]);
    State state{};
    for (std::size_t i=0; i<model.size; ++i) state[i]=std::stod(argv[i+7]);
    std::int64_t stepping=0;
    std::cout << std::hexfloat;
    if (timing) {
        try {
            benchmark(model, method, state, step, count, std::stoull(argv[argc-2]), std::stoull(argv[argc-1]));
        } catch (const std::exception& error) {
            std::cerr << "benchmark failed: " << error.what() << '\n';
            return 4;
        }
        return 0;
    }
    for (std::size_t n=0; n<count; ++n) {
        State candidate{};
        const auto start=Clock::now();
        try {
            candidate=checked_advance(model,method,state,step);
        } catch (const std::runtime_error& error) {
            std::cout << "failed " << n << ' ' << error.what() << '\n';
            return 4;
        }
        stepping+=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();
        std::cout << n;
        for (std::size_t i=0; i<model.size; ++i) std::cout << ' ' << state[i];
        std::cout << '\n';
        state=candidate;
    }
    std::cout << "complete " << stepping << ' ' << model.evaluations << ' ' << model.solves << '\n';
}
