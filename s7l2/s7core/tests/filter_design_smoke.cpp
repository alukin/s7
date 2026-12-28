// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

// Biquad and AnalogPrototypeFilter (docs/FILTER_DESIGN_ELEMENTS.md) against
// references computed here, independently of s7/filter_design.cpp:
//   1. the bilinear identity: the digital response at f equals the analog
//      prototype at the prewarped frequency (closed-form Butterworth and
//      Chebyshev I magnitudes; Bessel as a complex value from the reverse
//      Bessel polynomial),
//   2. defining points (-3.01 dB edges, Chebyshev ripple bounds, Biquad
//      notch, peak, allpass and shelf limits),
//   3. SciPy's designs (tests/fixtures/filter_design_scipy.json),
//   4. the RBJ analog prototypes for every Biquad kind,
//   5. responses measured through compiled graphs, at two rates,
//   6. complex and other floating types, stability, and refused parameters.

#include <s7/core.hpp>
#include <s7/filter_design.hpp>
#include <s7/json_parse.hpp>
#include <s7/signal_values.hpp>

#include <cmath>
#include <complex>
#include <fstream>
#include <iostream>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace fd = s7::filter_design;
using Complex = std::complex<long double>;
constexpr long double kPi = std::numbers::pi_v<long double>;

void require(const bool ok, const std::string& message)
{
    if (!ok) throw std::runtime_error(message);
}

std::string describe(const fd::PrototypeSpec& s, const long double rate)
{
    std::ostringstream out;
    out << "response " << static_cast<int>(s.response) << " band " << static_cast<int>(s.band) << " order " << s.order
        << " cutoff " << s.cutoff_hz << " low " << s.low_hz << " high " << s.high_hz << " ripple " << s.ripple_db << " at " << rate << " Hz";
    return out.str();
}

long double warp(const long double f, const long double fs) { return 2 * fs * std::tan(kPi * f / fs); }

// The normalized prototype frequency s_n = j * value seen by the analog
// prototype for a digital frequency f (bilinear transform, prewarped edges).
long double normalized(const fd::PrototypeSpec& s, const long double f, const long double fs)
{
    const long double w = warp(f, fs);
    switch (s.band) {
        case fd::Band::Lowpass: return w / warp(s.cutoff_hz, fs);
        case fd::Band::Highpass: return -warp(s.cutoff_hz, fs) / w;
        case fd::Band::Bandpass: {
            const long double lo = warp(s.low_hz, fs), hi = warp(s.high_hz, fs);
            return (w * w - lo * hi) / ((hi - lo) * w);
        }
        case fd::Band::Bandstop: {
            const long double lo = warp(s.low_hz, fs), hi = warp(s.high_hz, fs);
            return (hi - lo) * w / (lo * hi - w * w);
        }
    }
    return 0;
}

// Reverse Bessel polynomial by the coefficient recurrence
// a_k = a_{k+1} (2n - k)(k + 1) / (2 (n - k)), a_n = 1, and the -3.01 dB
// frequency of a0 / theta(s) found by bisection on the polynomial.
struct BesselReference {
    std::vector<long double> a;
    long double cutoff{};
    Complex at(const Complex s) const
    {
        Complex theta{};
        for (std::size_t k = a.size(); k-- > 0;) theta = theta * s + a[k];
        return a[0] / theta;
    }
};

BesselReference bessel_reference(const int n)
{
    BesselReference r;
    r.a.assign(n + 1, 0);
    r.a[n] = 1;
    for (int k = n - 1; k >= 0; --k) r.a[k] = r.a[k + 1] * (2.0L * n - k) * (k + 1.0L) / (2.0L * (n - k));
    long double low = 0, high = 1;
    while (std::norm(r.at(Complex(0, high))) > 0.5L) high *= 2;
    for (int i = 0; i < 200; ++i) {
        const long double middle = (low + high) / 2;
        (std::norm(r.at(Complex(0, middle))) > 0.5L ? low : high) = middle;
    }
    r.cutoff = (low + high) / 2;
    return r;
}

long double chebyshev_t(const int n, const long double x)
{
    const long double ax = std::abs(x);
    return ax <= 1 ? std::cos(n * std::acos(ax)) : std::cosh(n * std::acosh(ax));
}

// |H|^2 of the normalized analog prototype at s_n = j * value.
long double prototype_power(const fd::PrototypeSpec& s, const long double value)
{
    if (!std::isfinite(value)) return 0;
    switch (s.response) {
        case fd::Response::Butterworth: return 1 / (1 + std::pow(std::abs(value), 2.0L * s.order));
        case fd::Response::Chebyshev1: {
            const long double eps2 = std::pow(10.0L, s.ripple_db / 10.0L) - 1, t = chebyshev_t(s.order, value);
            return 1 / (1 + eps2 * t * t);
        }
        case fd::Response::Bessel: {
            const auto r = bessel_reference(s.order);
            return std::norm(r.at(Complex(0, value * r.cutoff)));
        }
    }
    return 0;
}

bool stable(const fd::Section& s)
{
    return std::abs(s.a2) < 1 && std::abs(s.a1) < 1 + s.a2;
}

std::vector<long double> grid(const long double fs)
{
    std::vector<long double> f;
    for (int i = 0; i < 160; ++i) f.push_back(fs * 1e-4L * std::pow(0.4999L / 1e-4L, i / 159.0L));
    return f;
}

void check_close(const long double actual, const long double expected, const long double relative, const long double absolute,
                 const std::string& what)
{
    if (!(std::abs(actual - expected) <= relative * std::abs(expected) + absolute)) {
        std::ostringstream out;
        out.precision(17);
        out << what << ": " << actual << ", expected " << expected;
        throw std::runtime_error(out.str());
    }
}

// 1 and 2: the bilinear identity and defining points over a design grid.
void prototype_identity()
{
    std::size_t designs = 0;
    for (const long double fs : {1000.0L, 44100.0L, 48000.0L}) {
        const s7::Rate rate = s7::Rate::from_hz(static_cast<double>(fs));
        for (const auto response : {fd::Response::Butterworth, fd::Response::Chebyshev1, fd::Response::Bessel}) {
            for (const double ripple : response == fd::Response::Chebyshev1 ? std::vector<double>{0.1, 1, 3} : std::vector<double>{1}) {
                for (const auto band : {fd::Band::Lowpass, fd::Band::Highpass, fd::Band::Bandpass, fd::Band::Bandstop}) {
                    const bool single = band == fd::Band::Lowpass || band == fd::Band::Highpass;
                    const std::vector<std::pair<double, double>> edges = single
                        ? std::vector<std::pair<double, double>>{{1e-3, 0}, {0.02, 0}, {0.2, 0}, {0.45, 0}}
                        : std::vector<std::pair<double, double>>{{0.01, 0.02}, {0.1, 0.3}, {0.2, 0.45}};
                    for (const int order : {1, 2, 3, 4, 5, 8, 12}) {
                        for (const auto& [a, b] : edges) {
                            fd::PrototypeSpec spec{response, band, order, a * static_cast<double>(fs), a * static_cast<double>(fs),
                                                   b * static_cast<double>(fs), ripple};
                            const auto sections = fd::design(spec, rate);
                            const auto what = describe(spec, fs);
                            require(sections.size() == static_cast<std::size_t>(single ? (order + 1) / 2 : order), what + ": section count");
                            for (const auto& s : sections) require(stable(s), what + ": a pole on or outside the unit circle");
                            for (const auto f : grid(fs)) {
                                const long double expected = std::sqrt(prototype_power(spec, normalized(spec, f, fs)));
                                check_close(std::abs(fd::response_at(sections, f, rate)), expected, 1e-9L, 1e-12L,
                                            what + " at " + std::to_string(static_cast<double>(f)) + " Hz");
                            }
                            // Bessel: the complex value too (phase, hence the flat group delay).
                            if (response == fd::Response::Bessel) {
                                const auto r = bessel_reference(order);
                                for (const auto f : grid(fs)) {
                                    const long double value = normalized(spec, f, fs);
                                    if (!std::isfinite(value)) continue;
                                    const Complex expected = r.at(Complex(0, value * r.cutoff));
                                    const Complex actual = fd::response_at(sections, f, rate);
                                    require(std::abs(actual - expected) <= 1e-9L * std::abs(expected) + 1e-12L,
                                            what + ": Bessel phase at " + std::to_string(static_cast<double>(f)) + " Hz");
                                }
                            }
                            // Defining points at the edges.
                            const long double edge_power = response == fd::Response::Chebyshev1
                                ? 1 / std::pow(10.0L, ripple / 10.0L) : 0.5L;
                            for (const double edge : single ? std::vector<double>{spec.cutoff_hz} : std::vector<double>{spec.low_hz, spec.high_hz})
                                check_close(std::norm(fd::response_at(sections, edge, rate)), edge_power, 1e-10L, 0, what + ": edge gain");
                            if (response == fd::Response::Chebyshev1 && band == fd::Band::Lowpass) {
                                for (int i = 0; i <= 400; ++i) {
                                    const long double power = std::norm(fd::response_at(sections, spec.cutoff_hz * i / 400.0, rate));
                                    require(power <= 1 + 1e-10L && power >= edge_power - 1e-10L, what + ": outside the ripple band");
                                }
                                check_close(std::norm(fd::response_at(sections, 0, rate)), order % 2 ? 1 : edge_power, 1e-10L, 0, what + ": DC gain");
                            }
                            ++designs;
                        }
                    }
                }
            }
        }
    }
    std::cout << "bilinear identity and defining points: " << designs << " designs\n";
}

// 3: SciPy's designs.
void scipy_fixture()
{
    std::ifstream in(S7_FILTER_FIXTURE);
    require(static_cast<bool>(in), "missing " S7_FILTER_FIXTURE);
    const auto fixture = s7::parse_json(std::string(std::istreambuf_iterator<char>(in), {})).as_object();
    std::size_t count = 0;
    long double worst = 0;
    for (const auto& value : fixture.at("cases").as_array()) {
        const auto& c = value.as_object();
        fd::PrototypeSpec spec;
        spec.response = fd::response(c.at("response").as_string());
        spec.band = fd::band(c.at("band").as_string());
        spec.order = static_cast<int>(c.at("order").to_number<std::int64_t>());
        if (c.contains("cutoff_hz")) spec.cutoff_hz = c.at("cutoff_hz").to_number<double>();
        if (c.contains("low_hz")) {
            spec.low_hz = c.at("low_hz").to_number<double>();
            spec.high_hz = c.at("high_hz").to_number<double>();
        }
        if (c.contains("ripple_db")) spec.ripple_db = c.at("ripple_db").to_number<double>();
        const double fs = c.at("rate_hz").to_number<double>();
        const auto rate = s7::Rate::from_hz(fs);
        const auto sections = fd::design(spec, rate);
        const auto& frequencies = c.at("frequencies_hz").as_array();
        const auto& reference = c.at("response_re_im").as_array();
        for (std::size_t i = 0; i < frequencies.size(); ++i) {
            const Complex expected(reference[i].as_array()[0].to_number<double>(), reference[i].as_array()[1].to_number<double>());
            const Complex actual = fd::response_at(sections, frequencies[i].to_number<double>(), rate);
            const long double error = std::abs(actual - expected) / (std::abs(expected) + 1e-6L);
            worst = std::max(worst, error);
            require(error <= 1e-9L, describe(spec, fs) + ": differs from SciPy at " + std::to_string(frequencies[i].to_number<double>()) + " Hz");
        }
        ++count;
    }
    std::cout << "SciPy fixture: " << count << " designs, largest relative difference " << static_cast<double>(worst) << "\n";
}

// 4: every Biquad kind against the RBJ analog prototype, s = j tan(pi f/fs) / tan(pi f0/fs).
Complex rbj_prototype(const fd::BiquadKind kind, const long double q, const long double gain_db, const Complex s)
{
    const long double a = std::pow(10.0L, gain_db / 40), root = std::sqrt(a);
    const Complex d = s * s + s / q + 1.0L;
    switch (kind) {
        case fd::BiquadKind::Lowpass: return 1.0L / d;
        case fd::BiquadKind::Highpass: return s * s / d;
        case fd::BiquadKind::Bandpass: return (s / q) / d;
        case fd::BiquadKind::Notch: return (s * s + 1.0L) / d;
        case fd::BiquadKind::Allpass: return (s * s - s / q + 1.0L) / d;
        case fd::BiquadKind::Peak: return (s * s + s * (a / q) + 1.0L) / (s * s + s / (a * q) + 1.0L);
        case fd::BiquadKind::Lowshelf: return a * (s * s + (root / q) * s + a) / (a * s * s + (root / q) * s + 1.0L);
        case fd::BiquadKind::Highshelf: return a * (a * s * s + (root / q) * s + 1.0L) / (s * s + (root / q) * s + a);
        case fd::BiquadKind::Lowpass1: return 1.0L / (1.0L + s);
        case fd::BiquadKind::Highpass1: return s / (1.0L + s);
        case fd::BiquadKind::Allpass1: return (1.0L - s) / (1.0L + s);
    }
    return 0;
}

void biquad_identity()
{
    std::size_t designs = 0;
    for (const long double fs : {1000.0L, 48000.0L}) {
        const auto rate = s7::Rate::from_hz(static_cast<double>(fs));
        for (const auto kind : {fd::BiquadKind::Lowpass, fd::BiquadKind::Highpass, fd::BiquadKind::Bandpass, fd::BiquadKind::Notch,
                                fd::BiquadKind::Allpass, fd::BiquadKind::Peak, fd::BiquadKind::Lowshelf, fd::BiquadKind::Highshelf,
                                fd::BiquadKind::Lowpass1, fd::BiquadKind::Highpass1, fd::BiquadKind::Allpass1}) {
            for (const double q : {0.3, 0.70710678118654752, 2.0, 25.0}) {
                for (const double gain : {-12.0, 0.0, 9.0}) {
                    for (const double fraction : {1e-3, 0.1, 0.45}) {
                        const fd::BiquadSpec spec{kind, fraction * static_cast<double>(fs), q, gain};
                        const auto sections = fd::design(spec, rate);
                        require(sections.size() == 1 && stable(sections[0]), "Biquad section is unstable");
                        const long double k = std::tan(kPi * spec.frequency_hz / fs);
                        for (const auto f : grid(fs)) {
                            const Complex expected = rbj_prototype(kind, q, gain, Complex(0, std::tan(kPi * f / fs) / k));
                            const Complex actual = fd::response_at(sections, f, rate);
                            require(std::abs(actual - expected) <= 1e-9L * std::abs(expected) + 1e-12L,
                                    "Biquad kind " + std::to_string(static_cast<int>(kind)) + " q " + std::to_string(q) + " gain " +
                                        std::to_string(gain) + " at " + std::to_string(static_cast<double>(f)) + " Hz");
                        }
                        const long double at_f0 = std::abs(fd::response_at(sections, spec.frequency_hz, rate));
                        const long double linear = std::pow(10.0L, gain / 20);
                        if (kind == fd::BiquadKind::Notch) require(at_f0 < 1e-12L, "Biquad notch is not zero at its frequency");
                        if (kind == fd::BiquadKind::Bandpass) check_close(at_f0, 1, 1e-12L, 0, "Biquad bandpass peak gain");
                        if (kind == fd::BiquadKind::Peak) check_close(at_f0, linear, 1e-12L, 0, "Biquad peak gain");
                        if (kind == fd::BiquadKind::Allpass || kind == fd::BiquadKind::Allpass1)
                            for (const auto f : grid(fs)) check_close(std::abs(fd::response_at(sections, f, rate)), 1, 1e-12L, 0, "Biquad allpass gain");
                        if (kind == fd::BiquadKind::Lowpass1 || kind == fd::BiquadKind::Highpass1)
                            check_close(at_f0, std::sqrt(0.5L), 1e-12L, 0, "first-order corner gain");
                        if (kind == fd::BiquadKind::Lowshelf) check_close(std::abs(fd::response_at(sections, 0, rate)), linear, 1e-12L, 0, "lowshelf DC gain");
                        if (kind == fd::BiquadKind::Highshelf) check_close(std::abs(fd::response_at(sections, fs / 2, rate)), linear, 1e-9L, 0, "highshelf Nyquist gain");
                        ++designs;
                    }
                }
            }
        }
    }
    std::cout << "Biquad prototypes: " << designs << " designs\n";
}

// ---- graphs ---------------------------------------------------------------

boost::json::object element(const std::string& id, const std::string& type, boost::json::object params)
{
    return {{"id", id}, {"type", type}, {"params", std::move(params)}};
}

boost::json::object wire(const std::string& from, const std::string& to, int port = 0, int from_port = 0)
{
    return {{"from_element", from}, {"from_port", from_port}, {"to_element", to}, {"to_port", port}};
}

s7::NodeRuntime compile(boost::json::value json, const double rate_hz)
{
    require(s7::configure_schema_discretization(json, 1.0 / rate_hz), "configure the graph rate");
    auto schema = s7::SchemaLibraryLoader::build_schema(json);
    const auto checked = s7::Validator::validate(schema);
    std::string errors;
    for (const auto& e : checked.errors) errors += e + "\n";
    require(checked.ok(), "graph does not validate:\n" + errors);
    return s7::NodeRuntime(s7::Compiler::compile(schema));
}

// Errors (validation messages or a thrown creation error) of a one-filter graph.
// The source has the filter's pinned type, so only the filter can refuse.
std::string refusal(const std::string& type, const boost::json::object& params, const double rate_hz)
{
    const auto* pinned = params.if_contains("type");
    const boost::json::value signal = pinned ? *pinned : boost::json::value("F64");
    boost::json::value json = boost::json::object{{"name", "refusal"},
        {"elements", boost::json::array{element("source", "AnalogOscillator", {{"type", signal}, {"frequency_hz", 10}}),
                                        element("filter", type, params)}},
        {"connections", boost::json::array{wire("source", "filter")}}};
    try {
        s7::configure_schema_discretization(json, 1.0 / rate_hz);
        const auto checked = s7::Validator::validate(s7::SchemaLibraryLoader::build_schema(json));
        std::string errors;
        for (const auto& e : checked.errors) errors += e + "\n";
        return errors;
    } catch (const std::exception& error) {
        return error.what();
    }
}

// Gain of `filter` at `frequency` measured on a unit sine through a compiled
// graph: output and input projected on the tone over whole periods.
long double measured_gain(const std::string& type, const boost::json::object& params, const double rate_hz, const double frequency,
                          const int settle, const int samples)
{
    boost::json::value json = boost::json::object{{"name", "measure"},
        {"elements", boost::json::array{element("source", "AnalogOscillator", {{"type", "F64"}, {"frequency_hz", frequency}}),
                                        element("filter", type, params)}},
        {"connections", boost::json::array{wire("source", "filter")}}};
    auto runtime = compile(json, rate_hz);
    Complex in{}, out{};
    for (int n = 0; n < settle + samples; ++n) {
        runtime.step();
        if (n < settle) continue;
        const auto tone = std::polar(1.0L, -2 * kPi * frequency * n / rate_hz);
        in += static_cast<long double>(runtime.real_output_of("source")) * tone;
        out += static_cast<long double>(runtime.real_output_of("filter")) * tone;
    }
    return std::abs(out) / std::abs(in);
}

// 5: responses measured through the runtime, and rate following.
void measured_responses()
{
    struct Case {
        std::string type;
        boost::json::object params;
        fd::PrototypeSpec prototype;
        fd::BiquadSpec biquad;
    };
    const std::vector<Case> cases{
        {"AnalogPrototypeFilter", {{"response", "butterworth"}, {"band", "lowpass"}, {"order", 4}, {"cutoff_hz", 1000}},
         {fd::Response::Butterworth, fd::Band::Lowpass, 4, 1000}, {}},
        {"AnalogPrototypeFilter", {{"response", "chebyshev1"}, {"band", "bandpass"}, {"order", 3}, {"low_hz", 1000}, {"high_hz", 2000}, {"ripple_db", 1}},
         {fd::Response::Chebyshev1, fd::Band::Bandpass, 3, 100, 1000, 2000, 1}, {}},
        {"AnalogPrototypeFilter", {{"response", "bessel"}, {"band", "highpass"}, {"order", 5}, {"cutoff_hz", 500}},
         {fd::Response::Bessel, fd::Band::Highpass, 5, 500}, {}},
        {"Biquad", {{"kind", "peak"}, {"frequency_hz", 1000}, {"q", 2}, {"gain_db", 9}}, {}, {fd::BiquadKind::Peak, 1000, 2, 9}},
    };
    const double fs = 48000;
    for (const auto& c : cases) {
        const auto sections = c.type == "Biquad" ? fd::design(c.biquad, s7::Rate::from_hz(fs)) : fd::design(c.prototype, s7::Rate::from_hz(fs));
        for (const double f : {250.0, 1000.0, 1500.0, 4000.0}) {
            const long double gain = measured_gain(c.type, c.params, fs, f, 4800, 4800);
            check_close(gain, std::abs(fd::response_at(sections, f, s7::Rate::from_hz(fs))), 1e-9L, 1e-12L,
                        c.type + " measured gain at " + std::to_string(f) + " Hz");
        }
    }
    // The same element, unchanged, at two run rates: its coefficients are
    // computed for each, so the cutoff stays at 100 Hz (-3.01 dB).
    for (const double rate : {1000.0, 8000.0}) {
        const long double gain = measured_gain("AnalogPrototypeFilter",
            {{"response", "butterworth"}, {"band", "lowpass"}, {"order", 3}, {"cutoff_hz", 100}}, rate, 100, static_cast<int>(rate), static_cast<int>(rate));
        check_close(gain, std::sqrt(0.5L), 1e-9L, 0, "cutoff gain at " + std::to_string(rate) + " Hz");
        const long double peak = measured_gain("Biquad", {{"kind", "peak"}, {"frequency_hz", 100}, {"q", 1}, {"gain_db", 6}}, rate, 100,
                                               static_cast<int>(rate), static_cast<int>(rate));
        check_close(peak, std::pow(10.0L, 6.0L / 20), 1e-9L, 0, "Biquad peak at " + std::to_string(rate) + " Hz");
    }
    std::cout << "measured responses and rate following passed\n";
}

// 6: complex and other floating types.
void types()
{
    const boost::json::object design{{"response", "chebyshev1"}, {"band", "lowpass"}, {"order", 5}, {"cutoff_hz", 2000}};
    const auto with_type = [&](const char* type) {
        auto params = design;
        params["type"] = type;
        return params;
    };
    // A real-coefficient filter on a complex signal filters re and im independently, exactly.
    boost::json::value json = boost::json::object{{"name", "complex"},
        {"elements", boost::json::array{element("re", "AnalogOscillator", {{"type", "F64"}, {"frequency_hz", 1000}}),
                                        element("im", "AnalogOscillator", {{"type", "F64"}, {"frequency_hz", 3000}, {"phase", 0.5}}),
                                        element("pack", "ReImToComplex", {}), element("complex", "AnalogPrototypeFilter", with_type("C64")),
                                        element("unpack", "ComplexToReIm", {}),
                                        element("real_re", "AnalogPrototypeFilter", with_type("F64")),
                                        element("real_im", "AnalogPrototypeFilter", with_type("F64")),
                                        element("narrow", "AnalogPrototypeFilter", with_type("F32")),
                                        element("narrow_in", "Convert", {{"from", "F64"}, {"to", "F32"}, {"mode", "value"}}),
                                        element("wide", "AnalogPrototypeFilter", with_type("F128")),
                                        element("wide_in", "Convert", {{"from", "F64"}, {"to", "F128"}, {"mode", "value"}})}},
        {"connections", boost::json::array{wire("re", "pack", 0), wire("im", "pack", 1), wire("pack", "complex"), wire("complex", "unpack"),
                                           wire("re", "real_re"), wire("im", "real_im"), wire("re", "narrow_in"), wire("narrow_in", "narrow"),
                                           wire("re", "wide_in"), wire("wide_in", "wide")}}};
    auto runtime = compile(json, 48000);
    for (int n = 0; n < 4800; ++n) {
        runtime.step();
        require(runtime.real_output_of("unpack", 0) == runtime.real_output_of("real_re"), "complex filtering differs from real (re)");
        require(runtime.real_output_of("unpack", 1) == runtime.real_output_of("real_im"), "complex filtering differs from real (im)");
        require(std::abs(static_cast<double>(runtime.output_of<s7::SignalType::F32>("narrow")) - runtime.real_output_of("real_re")) < 1e-5,
                "F32 filter differs from F64 by more than F32 rounding");
        require(std::abs(static_cast<double>(runtime.output_of<s7::SignalType::F128>("wide")) - runtime.real_output_of("real_re")) < 1e-12,
                "F128 filter differs from F64");
    }
    std::cout << "complex, F32 and F128 filters passed\n";
}

using Wide = s7::float128_t;

Wide binary128(const char* text)
{
    return s7::signal_value_from_json<s7::SignalType::F128>(text, "expected response");
}

void binary128_runtime()
{
    // Cutoff is 1/4 + 2^-80 Hz, at 1 sample/s. A first-order low-pass has
    // b0 = tan(pi*f)/(1 + tan(pi*f)) and a1 = 2*b0 - 1. At 1/4, b0 is 1/2
    // and its derivative is pi/2. The quadratic remainder here is below 2^-154.
    constexpr auto cutoff = "0.250000000000000000000000827180612553027674871408692";
    constexpr Wide correction = s7::math::pi_v<Wide> * 0x1p-81;
    boost::json::value graph = boost::json::object{{"name", "binary128 filter coefficients"},
        {"elements", boost::json::array{
            element("real", "Constant", {{"type", "F128"}, {"value", 1}}),
            element("complex", "Constant", {{"type", "C128"}, {"value", boost::json::array{1, -2}}}),
            element("biquad", "Biquad", {{"kind", "lowpass1"}, {"frequency_hz", cutoff}}),
            element("prototype", "AnalogPrototypeFilter", {{"order", 1}, {"cutoff_hz", cutoff}})}},
        {"connections", boost::json::array{wire("real", "biquad"), wire("complex", "prototype")}}};
    auto runtime = compile(graph, 1);
    Wide worst{};
    for (const Wide base : {Wide{0.5}, Wide{1}}) {
        runtime.step();
        const auto expected = base + correction;
        const auto real = runtime.output_of<s7::SignalType::F128>("biquad");
        const auto complex = runtime.output_of<s7::SignalType::C128>("prototype");
        require(complex.imag() == -2 * complex.real(), "C128 filter components diverged");
        worst = std::max({worst, s7::math::abs(real - expected), s7::math::abs(complex.real() - expected)});
    }
    require(worst <= 0x1p-108, "binary128 filter lost a sub-binary64 cutoff difference: " + s7::format_binary128(worst));

    // These poles are stable in F128. A long double round trip can move
    // the coefficients onto the triangle boundary.
    const auto errors = refusal("Biquad", {{"type", "F128"}, {"frequency_hz", 0x1p-43}}, 1);
    require(errors.empty(), "F128 filter stability check narrowed its coefficients: " + errors);
    require(refusal("Biquad", {{"type", "F128"}, {"frequency_hz", 0.25}, {"q", "100.0000000000000000000000001"}}, 1)
                    .find("parameter 'q'") != std::string::npos,
            "F128 Biquad accepted a Q above the exact metadata bound");
    std::cout << "binary128 runtime filters: maximum step error " << s7::format_binary128(worst) << "\n";
}

void binary128_prototypes()
{
    // Independent 256-bit Arb reference at 47/256 of the sample rate.
    // Evaluate the analog transfer directly at the prewarped complex frequency.
    // Butterworth and Chebyshev I use products of normalized analog pole terms.
    // Bessel uses Horner evaluation of the reverse polynomial and a bisected
    // half-power point. No digital poles, pairing or sections are used.
    struct Reference {
        fd::Response response;
        fd::Band band;
        const char* real;
        const char* imag;
    };
    constexpr Reference cases[]{
        {fd::Response::Butterworth, fd::Band::Lowpass,
         "0.0713681733257041134868532985674829427356", "0.0614688347139363939600585032011576219545"},
        {fd::Response::Butterworth, fd::Band::Highpass,
         "0.754332451262761116774622949075865716908", "0.649700484197893412972852060006452121470"},
        {fd::Response::Butterworth, fd::Band::Bandpass,
         "0.897278233890634607111270826064460912695", "-0.441465481081028142906266995626828797214"},
        {fd::Response::Butterworth, fd::Band::Bandstop,
         "1.82313624152263386338393752206767701799e-15", "-8.96992357042004204403173753742896554127e-16"},
        {fd::Response::Chebyshev1, fd::Band::Lowpass,
         "0.000797743775252041447068622406520870804358", "0.00145260630607785338221685732375602352689"},
        {fd::Response::Chebyshev1, fd::Band::Highpass,
         "-0.389382021999860042343676526163044605717", "-0.881614859297010804217042405856103901552"},
        {fd::Response::Chebyshev1, fd::Band::Bandpass,
         "0.767443509208366621838473256829109602459", "-0.531643580889685063918300043752192975520"},
        {fd::Response::Chebyshev1, fd::Band::Bandstop,
         "1.96775260265363887709751846961446356109e-18", "-1.07509671291642798910395461818155718114e-19"},
        {fd::Response::Bessel, fd::Band::Lowpass,
         "0.0632851329049054829470616333054323541897", "0.592394450547225247107531966704202540875"},
        {fd::Response::Bessel, fd::Band::Highpass,
         "-0.787549345697451273116049675081763845402", "-0.0879829333028798843418043356835529219892"},
        {fd::Response::Bessel, fd::Band::Bandpass,
         "0.971058390716633820626877820637208375098", "-0.233715543355441897949277649572945327918"},
        {fd::Response::Bessel, fd::Band::Bandstop,
         "1.64059245169716932239264844920073027484e-11", "-3.96716866611262974367011281937731693867e-11"},
    };
    const Wide angle = -2 * s7::math::pi_v<Wide> * 47 / 256;
    using WideComplex = std::complex<Wide>;
    const WideComplex z1(s7::math::cos(angle), s7::math::sin(angle));
    Wide worst{};
    for (const auto& c : cases) {
        const fd::PrototypeSpec128 spec{c.response, c.band, 12, Wide{5} / 32, Wide{5} / 64, Wide{5} / 16, 1};
        WideComplex actual{1};
        for (const auto& s : fd::design(spec, s7::Rate{1, 1})) {
            actual *= ((s.b2 * z1 + s.b1) * z1 + s.b0) / ((s.a2 * z1 + s.a1) * z1 + Wide{1});
        }
        const WideComplex expected(binary128(c.real), binary128(c.imag));
        const Wide relative = s7::math::abs(actual - expected) / s7::math::abs(expected);
        // Evaluating the order-12 reverse polynomial near its roots loses
        // more digits than the closed-form prototypes.
        const Wide bound = c.response == fd::Response::Bessel ? 0x1p-82 : 0x1p-100;
        require(relative < bound, "binary128 prototype response " + std::to_string(static_cast<int>(c.response)) + "/" +
                std::to_string(static_cast<int>(c.band)) + " relative error: " + s7::format_binary128(relative));
        worst = std::max(worst, relative);
    }
    std::cout << "12 binary128 prototype designs: maximum relative complex error " << s7::format_binary128(worst) << "\n";
}

void binary128_biquads()
{
    // 100-decimal-digit analog prototype at s=(1-u)/((1+u)*tan(pi*f0)).
    // H(0) and H'(0) in u=z^-1 give the first two impulse samples without
    // deriving digital coefficients. The cutoff's perturbation is below binary64 resolution.
    constexpr struct {
        const char* kind;
        const char* first;
        const char* second;
    } cases[]{
        {"lowpass", "0.19101090607687895796403206608554288020065", "0.47249253255412350207570730569720915285632"},
        {"highpass", "0.42783173023430301043366201170718564599037", "-0.65302453455903730737700819050755576705159"},
        {"bandpass", "0.38115736368881803160230592220727147380898", "0.18053200200491380530130088481034661419527"},
        {"notch", "0.61884263631118196839769407779272852619102", "-0.18053200200491380530130088481034661419527"},
        {"allpass", "0.23768527262236393679538815558545705238205", "-0.36106400400982761060260176962069322839054"},
        {"peak", "1.14081517947171062567516505760596608906985", "0.07098736177620303788284722966851281659325"},
        {"lowshelf", "1.14091909284464458498870937028799892248269", "0.22158578444104490208895032635889553896588"},
        {"highshelf", "1.23806986269366881345315025654853766432178", "-0.24045410707764288841872498096283314210717"},
        {"lowpass1", "0.40054381631017099654420253941947896631465", "0.48021693505170998262264219338063640572949"},
        {"highpass1", "0.59945618368982900345579746058052103368535", "-0.48021693505170998262264219338063640572949"},
        {"allpass1", "-0.19891236737965800691159492116104206737071", "0.96043387010341996524528438676127281145900"},
    };
    const auto cutoff = s7::format_binary128(Wide{3}/16 + 0x1p-80);
    Wide worst{};
    for (const auto& c : cases) {
        boost::json::object settings{{"kind", c.kind}, {"frequency_hz", cutoff}, {"q", 0.75}, {"gain_db", 3}};
        boost::json::value graph = boost::json::object{{"name", "binary128 biquad impulse"},
            {"elements", boost::json::array{
                element("pulse", "StepGenerator", {{"type", "F128"}, {"initial_value", 1},
                                                    {"final_value", 0}, {"start_time", 1}}),
                element("imaginary", "Gain", {{"factor", -2}}),
                element("pack", "ReImToComplex", {}),
                element("real", "Biquad", settings), element("complex", "Biquad", settings),
                element("unpack", "ComplexToReIm", {})}},
            {"connections", boost::json::array{
                wire("pulse", "real"), wire("pulse", "pack"), wire("pulse", "imaginary"),
                wire("imaginary", "pack", 1), wire("pack", "complex"), wire("complex", "unpack")}}};
        auto runtime = compile(graph, 1);
        for (const auto expected : {binary128(c.first), binary128(c.second)}) {
            runtime.step();
            const auto real = runtime.output_of<s7::SignalType::F128>("real");
            const auto complex = runtime.output_of<s7::SignalType::C128>("complex");
            require(complex.real() == real && complex.imag() == -2 * real &&
                    runtime.output_of<s7::SignalType::F128>("unpack", 0) == real &&
                    runtime.output_of<s7::SignalType::F128>("unpack", 1) == -2 * real,
                    "C128 filter components must match the separate F128 signal");
            const auto error = s7::math::abs(expected - real);
            require(error < 0x1p-106, std::string(c.kind) + " binary128 impulse error " + s7::format_binary128(error));
            worst = std::max(worst, error);
        }
    }
    std::cout << "11 binary128 Biquad kinds: maximum impulse error " << s7::format_binary128(worst) << "\n";
}

// 6: refused parameters.
void refusals()
{
    const auto expect = [](const std::string& errors, const std::string& fragment, const std::string& what) {
        require(errors.find(fragment) != std::string::npos, what + " not refused as expected: " + errors);
    };
    expect(refusal("AnalogPrototypeFilter", {{"cutoff_hz", 600}}, 1000), "cutoff_hz = 600 Hz is not below half the rate (500 Hz)", "cutoff above Nyquist");
    expect(refusal("AnalogPrototypeFilter", {{"cutoff_hz", 600}}, 1000), "Element 'filter'", "the refused element is named");
    expect(refusal("Biquad", {{"frequency_hz", 500}}, 1000), "frequency_hz = 500 Hz is not below half the rate", "Biquad at Nyquist");
    expect(refusal("AnalogPrototypeFilter", {{"band", "bandpass"}, {"low_hz", 100}, {"high_hz", 900}}, 1000), "high_hz = 900 Hz", "band edge above Nyquist");
    expect(refusal("AnalogPrototypeFilter", {{"order", 0}}, 1000), "order", "order 0");
    expect(refusal("AnalogPrototypeFilter", {{"order", 13}}, 1000), "order", "order 13");
    expect(refusal("AnalogPrototypeFilter", {{"band", "bandstop"}, {"low_hz", 200}, {"high_hz", 200}}, 1000), "low_hz must be below high_hz", "empty band");
    expect(refusal("AnalogPrototypeFilter", {{"response", "chebyshev1"}, {"ripple_db", 0}}, 1000), "ripple_db must be a positive", "zero ripple");
    expect(refusal("Biquad", {{"kind", "lowpas"}}, 1000), "kind", "unknown kind");
    expect(refusal("Biquad", {{"q", 0}}, 1000), "q must be a positive", "zero q");
    expect(refusal("Biquad", {{"type", "F16"}}, 1000), "'filter'", "F16");
    require(refusal("Biquad", {{"type", "F16"}}, 1000).find("Type conflict") == std::string::npos, "F16 refused as a type conflict, not by the filter");
    // a2 = 1 - 1.3e-8: F32 (spacing 6e-8 below 1) rounds it to 1, a pole on
    // the unit circle, so F32 is refused while F64 runs the same design.
    expect(refusal("Biquad", {{"type", "F32"}, {"frequency_hz", 0.01}, {"q", 100}}, 48000),
           "unstable once its coefficients are rounded to F32", "F32 rounding instability");
    require(refusal("Biquad", {{"type", "F64"}, {"frequency_hz", 0.01}, {"q", 100}}, 48000).empty(), "the F64 design was refused");
    // The same cutoff is valid at a higher rate: the check uses each run's rate.
    require(refusal("AnalogPrototypeFilter", {{"cutoff_hz", 600}}, 8000).empty(), "cutoff 600 Hz refused at 8 kHz");
    std::cout << "refusals passed\n";
}
} // namespace

int main()
{
    try {
        s7::register_builtin_elements(s7::ElementRegistry::instance());
        // At tiny ripple, 10^(r/10)-1 rounds to zero if evaluated by
        // subtraction. Choose T8(x) large enough for its effect to be measurable.
        const fd::PrototypeSpec tiny{fd::Response::Chebyshev1, fd::Band::Lowpass, 8, 100, 0, 0, 1e-20};
        const s7::Rate rate{48000, 1};
        const auto sections = fd::design(tiny, rate);
        const auto t = chebyshev_t(8, normalized(tiny, 1000, 48000));
        const auto eps2 = std::log(10.0L) * 1e-21L; // First-order error below 1e-41.
        check_close(std::norm(fd::response_at(sections, 1000, rate)), 1 / (1 + eps2 * t * t),
                    1e-9L, 1e-12L, "tiny Chebyshev ripple");
        prototype_identity();
        scipy_fixture();
        biquad_identity();
        measured_responses();
        types();
        binary128_runtime();
        binary128_prototypes();
        binary128_biquads();
        refusals();
        std::cout << "filter design checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
