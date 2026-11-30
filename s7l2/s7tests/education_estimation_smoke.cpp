// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// IN06–IN08 and SP16: each saved diagram runs through the production loader,
// validator, compiler and runtime. Exact graph relations are checked on the
// probed samples against the independent references of
// education_estimation_reference.hpp; stochastic claims are checked as
// multi-seed statistics (the Gaussian noise of s7noise uses
// std::normal_distribution, whose values differ between standard libraries,
// so stored noise samples are never compared). The references also agree
// with the library fixture of tools/gen_education_estimation_fixtures.py.
//
//   s7tests_education_estimation [core]   IN06, IN07 (s7noise)
//   s7tests_education_estimation spectral IN08, SP16 (s7noise + s7spectral from
//                                          S7_EDUCATION_SPECTRAL_PLUGIN; exit 77 when absent)
#include "diagram_harness.hpp"
#include "education_assets.hpp"
#include "education_estimation_reference.hpp"
#include <s7/plugin_loader.hpp>
#include <s7/schema_library.hpp>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <set>

namespace {
using namespace s7tests::education;
using Document = boost::json::object;
using Series = std::map<std::string, std::vector<double>>; // "element:port" -> samples
using StepHook = std::function<void(const s7::NodeRuntime&, std::size_t step)>;
void require(bool ok, const std::string& what) { if (!ok) throw std::runtime_error(what); }

const EstimationLab& lab_of(const std::string& id)
{
    for (const auto& lab : estimation_labs) if (lab.id == id) return lab;
    throw std::runtime_error("Unknown lab " + id);
}
Document load(const std::string& id)
{
    return s7tests::read_json_object(s7tests::education_diagram_path(S7_ESTIMATION_LABS_DIR, lab_of(id).file + ".s7diagram"));
}
boost::json::object& params(Document& doc, const std::string& id)
{
    for (auto& e : doc.at("schema").at("elements").as_array())
        if (e.at("id").as_string() == id) return e.as_object()["params"].as_object();
    throw std::runtime_error("Missing element " + id);
}
std::vector<double> numbers(const boost::json::value& v)
{
    std::vector<double> out;
    for (const auto& x : v.as_array()) out.push_back(x.to_number<double>());
    return out;
}
Image matrix(const boost::json::value& v)
{
    Image out;
    for (const auto& row : v.as_array()) out.push_back(numbers(row));
    return out;
}
std::string key(const std::string& element, std::size_t port = 0) { return element + ":" + std::to_string(port); }
void close(double actual, double reference, double tolerance, const std::string& what)
{
    require(std::abs(actual - reference) <= tolerance * std::max(1.0, std::abs(reference)),
            what + ": " + std::to_string(actual) + " vs " + std::to_string(reference));
}
std::size_t steps_of(const std::string& id) { const auto& l = lab_of(id); return std::size_t(std::floor(l.seconds / l.h + 1e-9)); }

s7::Schema schema_of(const Document& doc)
{
    auto schema = s7::SchemaLibraryLoader::build_schema(doc.at("schema"));
    schema.set_rate(s7::Rate::from_seconds(doc.at("dt").to_number<double>()));
    return schema;
}

// Runs `steps` steps and records the scalar outputs `probes` ("element:port").
Series run(const Document& doc, const std::vector<std::pair<std::string, std::size_t>>& probes, std::size_t steps,
           const StepHook& hook = {})
{
    const double h = doc.at("dt").to_number<double>();
    auto schema = schema_of(doc);
    const auto checked = s7::Validator::validate(schema);
    require(checked.ok(), "production validation: " + (checked.errors.empty() ? std::string() : checked.errors.front()));
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    runtime.set_model_time_rate(s7::Rate::from_seconds(h));
    s7::ObservationService observe(runtime);
    std::vector<s7::ProbePoint> points;
    for (const auto& [element, port] : probes) points.push_back({element, port});
    Series out;
    for (std::size_t n = 0; n < steps; ++n) {
        runtime.step();
        const auto snapshot = observe.snapshot(points);
        require(snapshot.step == n + 1, "step count");
        for (std::size_t i = 0; i < points.size(); ++i) {
            const double value = snapshot.samples[i].to_display_double();
            require(std::isfinite(value), "finite output " + probes[i].first);
            out[key(probes[i].first, probes[i].second)].push_back(value);
        }
        if (hook) hook(runtime, n + 1);
    }
    return out;
}

// The committed array output of `id` at `step`, as doubles (row-major).
std::vector<double> array_output(const s7::NodeRuntime& runtime, const std::string& id, std::size_t port, s7::ArrayPool::Retention& admission,
                                 std::size_t step, bool gray8 = false)
{
    const auto* descriptor = runtime.array_output_descriptor(id, port);
    require(descriptor && runtime.admit_array_output(id, port, admission, 1, descriptor->byte_size()).has_value(), id + " admission");
    const auto sample = runtime.try_retain_array_output(id, port, admission);
    require(sample.has_value() && sample->domain_step == step, id + " committed step");
    if (gray8) require(sample->value.image && sample->value.image->pixel_format == s7::ImagePixelFormat::Gray8, id + " is a Gray8 frame");
    std::vector<double> out;
    switch (descriptor->type()) {
    case s7::SignalType::U8: for (const auto v : sample->value.lease.values<s7::SignalType::U8>()) out.push_back(v); break;
    case s7::SignalType::F32: for (const auto v : sample->value.lease.values<s7::SignalType::F32>()) out.push_back(v); break;
    case s7::SignalType::F64: for (const auto v : sample->value.lease.values<s7::SignalType::F64>()) out.push_back(v); break;
    default: throw std::runtime_error(id + ": unexpected array type");
    }
    return out;
}

// ------------------------------------------------------------------ IN06
void in06(const Document& fixture)
{
    const auto& fx = fixture.at("IN06").as_object();
    auto doc = load("IN06");
    const Ar1Model model;
    const auto taps = numbers(params(doc, "wiener").at("taps"));
    const auto reference = wiener_taps(model, taps.size());
    const auto library = numbers(fx.at("taps"));
    for (std::size_t k = 0; k < taps.size(); ++k) {
        close(taps[k], reference[k], 1e-12, "IN06 saved tap h[" + std::to_string(k) + "] solves the normal equations");
        close(reference[k], library[k], 1e-12, "IN06 Cholesky and Levinson-Durbin agree");
    }
    const double j_min = fir_mse(taps, model);
    close(j_min, fx.at("mse").to_number<double>(), 1e-12, "IN06 J_min");
    close(j_min, taps[0] * model.sensor_std * model.sensor_std, 1e-12, "IN06 J_min = σv² h[0]");
    close(fir_mse(std::vector<double>(8, 1.0 / 8), model), fx.at("moving_average_mse").to_number<double>(), 1e-12, "IN06 moving average");
    const double alpha = params(doc, "wiener_meter").at("b0").to_number<double>();

    // Exact graph recurrences on the saved run.
    const std::vector<std::pair<std::string, std::size_t>> probes{{"drive", 0}, {"signal", 0}, {"sensor_noise", 0}, {"observed", 0},
                                                                   {"wiener", 0}, {"error", 0}, {"wiener_meter", 0}, {"raw_meter", 0}};
    const auto exact = [&](const Series& t, const std::vector<double>& h) {
        const auto &w = t.at("drive:0"), &s = t.at("signal:0"), &v = t.at("sensor_noise:0"), &x = t.at("observed:0"),
                   &y = t.at("wiener:0"), &e = t.at("error:0");
        const auto wiener_meter = squared_meter(e, alpha), raw_meter = squared_meter(v, alpha);
        for (std::size_t n = 0; n < s.size(); ++n) {
            const auto tag = " n=" + std::to_string(n);
            close(s[n], w[n] + model.pole * (n ? s[n - 1] : 0), 1e-12, "IN06 AR(1) recurrence" + tag);
            close(x[n], s[n] + v[n], 1e-12, "IN06 observation" + tag);
            close(y[n], fir_output(h, x, n), 1e-12, "IN06 FIR Wiener output" + tag);
            close(e[n], s[n] - y[n], 1e-12, "IN06 error" + tag);
            close(t.at("wiener_meter:0")[n], wiener_meter[n], 1e-12, "IN06 Wiener meter" + tag);
            close(t.at("raw_meter:0")[n], raw_meter[n], 1e-12, "IN06 raw meter" + tag);
        }
    };
    const auto saved = run(doc, probes, steps_of("IN06"));
    exact(saved, taps);

    // Statistics over 20 independent seed pairs.
    constexpr std::size_t burn = 200, samples = 20000, seeds = 20;
    const std::vector<std::pair<std::string, std::size_t>> light{{"signal", 0}, {"observed", 0}, {"wiener", 0}};
    const auto trials = [&](double sensor_std, const std::vector<double>& h, std::vector<std::vector<double>>* orthogonality) {
        std::vector<double> mse;
        for (std::size_t k = 0; k < seeds; ++k) {
            auto trial = load("IN06");
            params(trial, "drive")["seed"] = 1000 + static_cast<int>(k);
            params(trial, "sensor_noise")["seed"] = 2000 + static_cast<int>(k);
            params(trial, "sensor_noise")["amplitude"] = sensor_std;
            auto& t = params(trial, "wiener")["taps"].emplace_array();
            for (const double tap : h) t.push_back(tap);
            const auto r = run(trial, k == 0 ? probes : light, burn + samples);
            if (k == 0) exact(r, h);
            const auto &s = r.at("signal:0"), &x = r.at("observed:0"), &y = r.at("wiener:0");
            double sum = 0;
            for (std::size_t n = burn; n < s.size(); ++n) sum += (s[n] - y[n]) * (s[n] - y[n]);
            mse.push_back(sum / double(samples));
            if (orthogonality) {
                for (std::size_t lag = 0; lag < h.size(); ++lag) {
                    double c = 0;
                    for (std::size_t n = burn; n < s.size(); ++n) c += (s[n] - y[n]) * x[n - lag];
                    (*orthogonality)[lag].push_back(c / double(samples));
                }
            }
        }
        return summarize(mse);
    };
    std::vector<std::vector<double>> orthogonality(taps.size());
    const auto matched = trials(1, taps, &orthogonality);
    require(contains(matched, j_min), "IN06 the mean MSE over 20 seeds contains J_min = " + std::to_string(j_min) + " (mean " +
                                         std::to_string(matched.mean) + ", sd " + std::to_string(matched.sd) + ")");
    require(matched.mean < .5, "IN06 the Wiener filter halves the raw 1 V² error");
    for (std::size_t lag = 0; lag < taps.size(); ++lag)
        require(contains(summarize(orthogonality[lag]), 0), "IN06 orthogonality E[e[n] x[n−" + std::to_string(lag) + "]] = 0");

    Ar1Model noisy = model;
    noisy.sensor_std = 2;
    const double mismatched = fir_mse(taps, noisy);
    const auto redesigned_taps = wiener_taps(noisy, taps.size());
    const double redesigned = fir_mse(redesigned_taps, noisy);
    close(mismatched, fx.at("mismatched_mse_sensor_2").to_number<double>(), 1e-12, "IN06 mismatched prediction");
    close(redesigned, fx.at("redesigned_mse_sensor_2").to_number<double>(), 1e-12, "IN06 redesigned prediction");
    const auto edited = trials(2, taps, nullptr), better = trials(2, redesigned_taps, nullptr);
    require(contains(edited, mismatched), "IN06 σv = 2 with the saved taps: mean MSE contains " + std::to_string(mismatched));
    require(contains(better, redesigned), "IN06 σv = 2, redesigned taps: mean MSE contains " + std::to_string(redesigned));
    require(better.mean < edited.mean, "IN06 a mismatched Wiener filter is no longer optimal");
    std::cout << "IN06 exact recurrences; MSE over 20 seeds " << matched.mean << " ± " << matched.sd << " (J_min " << j_min
              << "); σv = 2: saved taps " << edited.mean << " (" << mismatched << "), redesigned " << better.mean << " (" << redesigned
              << ")\n";
}

// ------------------------------------------------------------------ IN07
void in07(const Document& fixture)
{
    const auto& fx = fixture.at("IN07").as_object();
    auto doc = load("IN07");
    const double q = matrix(params(doc, "kalman").at("Q"))[0][0], r = matrix(params(doc, "kalman").at("R"))[0][0];
    const double p0 = matrix(params(doc, "kalman").at("initial_covariance"))[0][0];
    const double alpha = params(doc, "error_meter").at("b0").to_number<double>();
    close(q, fx.at("Q").to_number<double>(), 0, "IN07 Q");
    close(r, fx.at("R").to_number<double>(), 0, "IN07 R");
    const auto library = numbers(fx.at("variances"));
    const auto variances = riccati_variances(library.size(), q, r, p0);
    for (std::size_t n = 0; n < library.size(); ++n) close(variances[n], library[n], 1e-12, "IN07 Riccati and filterpy n=" + std::to_string(n));
    const double p_inf = steady_variance(q, r), k_inf = steady_gain(q, r);

    const std::vector<std::pair<std::string, std::size_t>> probes{{"process_noise", 0}, {"position", 0}, {"sensor_noise", 0}, {"measurement", 0},
                                                                   {"kalman", 0}, {"kalman", 1}, {"error", 0}, {"error_meter", 0}};
    const auto exact = [&](const Series& t, double r_filter) {
        const auto &w = t.at("process_noise:0"), &x = t.at("position:0"), &v = t.at("sensor_noise:0"), &z = t.at("measurement:0"),
                   &est = t.at("kalman:0"), &var = t.at("kalman:1"), &e = t.at("error:0");
        const auto expected_var = riccati_variances(x.size(), q, r_filter, p0);
        const auto expected_est = kalman_estimates(z, q, r_filter, p0);
        const auto meter = squared_meter(e, alpha);
        for (std::size_t n = 0; n < x.size(); ++n) {
            const auto tag = " n=" + std::to_string(n);
            close(x[n], (n ? x[n - 1] : 0) + w[n], 1e-12, "IN07 random walk" + tag);
            close(z[n], x[n] + v[n], 1e-12, "IN07 measurement" + tag);
            close(var[n], expected_var[n], 1e-12, "IN07 variance is the Riccati recurrence" + tag);
            close(est[n], expected_est[n], 1e-12, "IN07 estimate is the scalar Kalman recursion" + tag);
            close(e[n], x[n] - est[n], 1e-12, "IN07 error" + tag);
            close(t.at("error_meter:0")[n], meter[n], 1e-12, "IN07 meter" + tag);
            if (r_filter == r && n >= 50) close(var[n], p_inf, 1e-12, "IN07 variance at its closed-form limit from sample 50" + tag);
        }
    };
    const auto saved = run(doc, probes, steps_of("IN07"));
    exact(saved, r);
    close(saved.at("kalman:1")[0], q * r / (q + r), 1e-15, "IN07 first variance QR/(Q + R)");

    constexpr std::size_t burn = 50, samples = 2000, seeds = 20;
    const auto trials = [&](double sensor_std, double r_filter) {
        std::vector<double> mse;
        for (std::size_t k = 0; k < seeds; ++k) {
            auto trial = load("IN07");
            params(trial, "process_noise")["seed"] = 3000 + static_cast<int>(k);
            params(trial, "sensor_noise")["seed"] = 4000 + static_cast<int>(k);
            params(trial, "sensor_noise")["amplitude"] = sensor_std;
            params(trial, "kalman")["R"] = boost::json::array{boost::json::array{r_filter}};
            const auto t = run(trial, probes, burn + samples);
            if (k == 0) exact(t, r_filter);
            const auto& e = t.at("error:0");
            double sum = 0;
            for (std::size_t n = burn; n < e.size(); ++n) sum += e[n] * e[n];
            mse.push_back(sum / double(samples));
        }
        return summarize(mse);
    };
    const auto matched = trials(.5, r);
    require(contains(matched, p_inf), "IN07 the mean squared error over 20 seeds contains P∞ = " + std::to_string(p_inf) + " (mean " +
                                          std::to_string(matched.mean) + ")");
    // The Studio edit: a worse sensor (R_true = 1) while the filter still assumes R = 0.25.
    const double actual = fixed_gain_error_variance(k_inf, q, 1);
    const auto mismatched = trials(1, r);
    require(contains(mismatched, actual), "IN07 a mismatched R: mean squared error contains " + std::to_string(actual));
    require(mismatched.mean > 2 * p_inf, "IN07 the reported variance understates the actual error");
    const auto corrected = trials(1, 1);
    require(contains(corrected, steady_variance(q, 1)), "IN07 the corrected R is optimal again: " + std::to_string(steady_variance(q, 1)));
    require(corrected.mean < mismatched.mean, "IN07 telling the filter the true R lowers the error");
    std::cout << "IN07 exact Riccati/Kalman recurrences; P∞ " << p_inf << ", K∞ " << k_inf << "; squared error over 20 seeds "
              << matched.mean << " ± " << matched.sd << "; R_true = 1: " << mismatched.mean << " (" << actual << "), corrected "
              << corrected.mean << " (" << steady_variance(q, 1) << ")\n";
}

// ------------------------------------------------------------------ IN08
struct Tdoa {
    std::vector<double> lags;   // the lag at each update instant
    std::size_t updates{};
};
Tdoa in08_check(const Document& doc, bool exact_paths, std::vector<double>* last_correlation = nullptr)
{
    auto copy = doc;
    const auto window = std::size_t(params(copy, "xcorr").at("window").to_number<double>());
    const auto max_lag = std::size_t(params(copy, "xcorr").at("max_lag").to_number<double>());
    const auto hop = std::size_t(params(copy, "xcorr").at("hop").to_number<double>());
    const double meters = params(copy, "path_difference").at("factor").to_number<double>();
    const auto steps = steps_of("IN08");
    std::vector<std::pair<std::string, std::size_t>> probes{{"mic_a", 0}, {"mic_b", 0}, {"peak", 0}, {"peak", 1}, {"xcorr", 1}, {"path_difference", 0}};
    if (exact_paths) for (const auto* id : {"source", "path_a", "path_b", "noise_a", "noise_b"}) probes.push_back({id, 0});
    s7::ArrayPool::Retention admission;
    const auto t = run(copy, probes, steps, [&](const s7::NodeRuntime& runtime, std::size_t step) {
        if (last_correlation && step == steps) *last_correlation = array_output(runtime, "xcorr", 0, admission, step);
    });
    const auto &a = t.at("mic_a:0"), &b = t.at("mic_b:0"), &lag = t.at("peak:0"), &value = t.at("peak:1"), &valid = t.at("xcorr:1");
    if (exact_paths) {
        const auto& source = t.at("source:0");
        for (const auto& [name, mic] : {std::pair{std::string("a"), &a}, std::pair{std::string("b"), &b}}) {
            const auto taps = numbers(params(copy, "path_" + name).at("taps"));
            const auto delay = std::size_t(std::find(taps.begin(), taps.end(), 1.0) - taps.begin());
            const auto& path = t.at("path_" + name + ":0");
            const auto& noise = t.at("noise_" + name + ":0");
            for (std::size_t n = 0; n < steps; ++n) {
                require(path[n] == (n >= delay ? source[n - delay] : 0), "IN08 path " + name + " is a pure delay n=" + std::to_string(n));
                close((*mic)[n], path[n] + noise[n], 1e-15, "IN08 microphone " + name);
            }
        }
        for (const double s : source) require(s == 1 || s == -1, "IN08 PRBS levels ±1");
    }
    Tdoa out;
    for (std::size_t n = 0; n < steps; ++n) {
        const auto tag = " n=" + std::to_string(n);
        const long update = last_update(n, window, hop);
        if (update < 0) {
            require(valid[n] == 0 && lag[n] == -double(max_lag) && value[n] == 0, "IN08 before the window is full" + tag);
            continue;
        }
        require(valid[n] == 1, "IN08 valid once the window is full" + tag);
        const auto r = xcorr_coeff(b, a, std::size_t(update), window, max_lag);
        const auto best = std::size_t(std::max_element(r.begin(), r.end()) - r.begin()); // the first largest
        const auto chosen = std::size_t(lag[n] + double(max_lag));
        require(chosen < r.size() && (chosen == best || std::abs(r[chosen] - r[best]) <= 1e-12), "IN08 lag is the correlation peak" + tag);
        close(value[n], r[chosen], 1e-12, "IN08 peak coefficient" + tag);
        close(t.at("path_difference:0")[n], meters * lag[n], 1e-12, "IN08 path difference" + tag);
        if (std::size_t(update) == n) out.lags.push_back(lag[n]), ++out.updates;
        if (last_correlation && n + 1 == steps) {
            require(last_correlation->size() == r.size(), "IN08 correlation length");
            for (std::size_t i = 0; i < r.size(); ++i) close((*last_correlation)[i], r[i], 1e-12, "IN08 correlation array lag " + std::to_string(i));
        }
    }
    return out;
}

void in08(const Document& fixture)
{
    const auto& fx = fixture.at("IN08").as_object();
    auto doc = load("IN08");
    std::vector<double> correlation;
    const auto saved = in08_check(doc, true, &correlation);
    require(saved.updates == 55, "IN08 55 correlation windows in 2000 samples");
    for (const double lag : saved.lags) require(lag == 7, "IN08 the saved run finds the 7-sample TDOA in every window");

    const auto trials = [&](double noise_b) {
        std::vector<double> rates;
        for (int k = 0; k < 20; ++k) {
            auto trial = doc;
            params(trial, "noise_a")["seed"] = 5000 + k;
            params(trial, "noise_b")["seed"] = 6000 + k;
            params(trial, "noise_b")["amplitude"] = noise_b;
            const auto t = in08_check(trial, k == 0);
            rates.push_back(double(std::count(t.lags.begin(), t.lags.end(), 7.0)) / double(t.updates));
        }
        return rates;
    };
    for (const double rate : trials(1)) require(rate == 1, "IN08 at 0 dB every window finds lag 7");
    const auto buried = summarize(trials(8));
    const auto& mc = fx.at("noise_b_8").as_object();
    const double expected = mc.at("correct_rate").to_number<double>(), mc_error = mc.at("standard_error").to_number<double>();
    require(contains(buried, expected, 4 * mc_error), "IN08 at −18 dB the correct-lag rate contains the Monte Carlo " + std::to_string(expected) +
                                                         " (mean " + std::to_string(buried.mean) + ")");

    // Failure 1: microphone B's samples labelled two samples late (clock offset).
    auto offset = doc;
    auto& taps = params(offset, "path_b")["taps"].emplace_array();
    for (int i = 0; i < 30; ++i) taps.push_back(i == 29 ? 1 : 0);
    for (const double lag : in08_check(offset, true).lags) require(lag == 9, "IN08 a 2-sample clock offset reads as lag 9");
    // Failure 2: the search range excludes the true lag.
    auto short_range = doc;
    params(short_range, "xcorr")["max_lag"] = 4;
    params(short_range, "peak")["length"] = 9;
    params(short_range, "peak")["index_offset"] = -4;
    const auto blind = in08_check(short_range, false);
    std::set<double> seen(blind.lags.begin(), blind.lags.end());
    require(!seen.empty() && !seen.contains(7) && *seen.begin() >= -4 && *seen.rbegin() <= 4, "IN08 a ±4 search never finds lag 7");
    std::cout << "IN08 exact correlation peaks; lag 7 in 55/55 windows; −18 dB correct rate " << buried.mean << " ± " << buried.sd
              << " (Monte Carlo " << expected << "); clock offset reads 9; ±4 search saw " << seen.size() << " wrong lags\n";
}

// ------------------------------------------------------------------ SP16
struct Frames {
    std::map<std::size_t, std::map<std::string, std::vector<double>>> at; // step -> element -> pixels
};
Frames sp16_run(const Document& doc, std::set<std::size_t> keep)
{
    Frames frames;
    std::map<std::string, s7::ArrayPool::Retention> admissions;
    const std::vector<std::string> ids{"pattern", "blur", "edges", "spectrum"};
    run(doc, {{"pattern", 1}}, steps_of("SP16"), [&](const s7::NodeRuntime& runtime, std::size_t step) {
        for (const auto& id : ids) {
            auto values = array_output(runtime, id, 0, admissions[id], step, id != "spectrum" || runtime.array_output_descriptor(id, 0)->type() == s7::SignalType::U8);
            if (keep.contains(step)) frames.at[step][id] = std::move(values);
        }
    });
    return frames;
}
std::vector<double> flat(const Image& image)
{
    std::vector<double> out;
    for (const auto& row : image) out.insert(out.end(), row.begin(), row.end());
    return out;
}

void sp16(const Document& fixture)
{
    const auto& fx = fixture.at("SP16").as_object();
    auto doc = load("SP16");
    const auto rows = std::size_t(params(doc, "pattern").at("height").to_number<double>());
    const auto cols = std::size_t(params(doc, "pattern").at("width").to_number<double>());
    const auto low = matrix(params(doc, "blur").at("kernel")), edge = matrix(params(doc, "edges").at("kernel"));
    // The references agree with scipy.signal.convolve2d and numpy.fft.fft2 on frame 1.
    const auto first = test_pattern(1, rows, cols);
    const auto compare = [](const Image& mine, const boost::json::value& library, double tolerance, const std::string& what) {
        const auto ref = matrix(library);
        for (std::size_t i = 0; i < mine.size(); ++i)
            for (std::size_t j = 0; j < mine[i].size(); ++j) close(mine[i][j], ref[i][j], tolerance, what);
    };
    compare(convolve_same(first, low, Border::Fill, 0), fx.at("blur_fill_0"), 1e-12, "SP16 blur reference vs scipy");
    compare(convolve_same(first, low, Border::Fill, 120), fx.at("blur_fill_120"), 1e-12, "SP16 fill-120 reference vs scipy");
    compare(convolve_same(first, edge, Border::Symmetric), fx.at("edges_symm"), 1e-12, "SP16 edge reference vs scipy");
    compare(dft2_magnitude_shifted(first), fx.at("magnitude_shifted"), 1e-9, "SP16 direct DFT vs numpy.fft.fft2");

    const auto check = [&](const Frames& frames, double fill) {
        for (const auto& [step, outputs] : frames.at) {
            const auto tag = " frame " + std::to_string(step);
            const auto f = test_pattern(step, rows, cols);
            require(outputs.at("pattern") == flat(f), "SP16 checkerboard and bar" + tag);
            auto blur = convolve_same(f, low, Border::Fill, fill), edges = convolve_same(f, edge, Border::Symmetric);
            for (auto* image : {&blur, &edges}) for (auto& row : *image) for (auto& v : row) v = to_u8(v);
            require(outputs.at("blur") == flat(blur), "SP16 low-pass, rounded half to even" + tag);
            require(outputs.at("edges") == flat(edges), "SP16 edges, saturated" + tag);
            const auto magnitude = flat(dft2_magnitude_shifted(f));
            const double largest = *std::max_element(magnitude.begin(), magnitude.end());
            const auto& display = outputs.at("spectrum");
            for (std::size_t i = 0; i < magnitude.size(); ++i)
                require(std::abs(display[i] - to_u8(log_display(magnitude[i], largest))) <= 1, "SP16 log display within one grey level" + tag);
        }
    };
    const auto saved = sp16_run(doc, {1, 2, 32});
    check(saved, 0);
    require(saved.at.at(32).at("blur")[0] == 18, "SP16 zero fill darkens the last frame's top-left pixel to 18");

    // The spectrum's numbers: the same element with output = magnitude (F32).
    auto numeric = doc;
    params(numeric, "spectrum")["output"] = "magnitude";
    const auto magnitudes = sp16_run(numeric, {1, 2});
    const auto reference = flat(dft2_magnitude_shifted(first));
    const double largest = *std::max_element(reference.begin(), reference.end());
    std::size_t lit = 0;
    for (std::size_t i = 0; i < reference.size(); ++i) {
        const double one = magnitudes.at.at(1).at("spectrum")[i], two = magnitudes.at.at(2).at("spectrum")[i];
        require(std::abs(one - reference[i]) <= 4e-6 * largest, "SP16 FFT2D magnitude vs direct DFT bin " + std::to_string(i));
        require(std::abs(two - one) <= 4e-6 * largest, "SP16 moving the bar leaves the magnitude unchanged, bin " + std::to_string(i));
        if (reference[i] > 10) ++lit;
    }
    const auto at = [&](std::size_t r, std::size_t c) { return reference[r * cols + c]; };
    require(lit == 96, "SP16 exactly 96 nonzero bins");
    close(at(16, 16), 127200, 1e-12, "SP16 zero frequency is the pixel sum");
    close(at(16, 3), 4320, 1e-12, "SP16 the bar's row");
    close(at(8, 8), at(24, 24), 1e-12, "SP16 symmetric checkerboard peaks");

    // The Studio edit: mean-grey padding removes the dark border, not the interior.
    auto padded = doc;
    params(padded, "blur")["fill_value"] = 120;
    const auto grey = sp16_run(padded, {1, 2, 32});
    check(grey, 120);
    require(grey.at.at(32).at("blur")[0] == 70, "SP16 fill 120: 70.5 rounds half to even to 70");
    for (std::size_t r = 1; r + 1 < rows; ++r)
        for (std::size_t c = 1; c + 1 < cols; ++c)
            require(grey.at.at(32).at("blur")[r * cols + c] == saved.at.at(32).at("blur")[r * cols + c], "SP16 padding changes only the border");

    // A frame that does not fit the filter's input shape is refused.
    auto wrong = doc;
    params(wrong, "pattern")["width"] = 31;
    bool refused = false;
    try {
        refused = !s7::Validator::validate(schema_of(wrong)).ok();
    } catch (const std::exception&) {
        refused = true; // refused while the schema is built
    }
    require(refused, "SP16 a [32, 31] frame into a [32, 32] input is refused");
    std::cout << "SP16 exact pattern/low-pass/edges on frames 1, 2, 32; FFT2D within 4e-6 of the direct DFT, 96 lit bins, "
                 "bar-invariant magnitude; fill 120; shape mismatch refused\n";
}
} // namespace

int main(int argc, char** argv)
try {
    const std::string part = argc > 1 ? argv[1] : "core";
    if (part != "core" && part != "spectral") {
        std::cerr << "usage: s7tests_education_estimation [core|spectral]\n";
        return 2;
    }
    auto& registry = s7::ElementRegistry::instance();
    s7::register_builtin_elements(registry);
    static s7::PluginLoader loader({}, std::cout); // keeps the libraries loaded
    require(loader.load_plugin(S7_ESTIMATION_NOISE_PLUGIN, registry), "cannot load s7noise from " S7_ESTIMATION_NOISE_PLUGIN);
    const auto fixture = s7tests::read_json_object(S7_ESTIMATION_FIXTURE);
    if (part == "core") {
        in06(fixture);
        in07(fixture);
        return 0;
    }
    const char* plugin = std::getenv("S7_EDUCATION_SPECTRAL_PLUGIN");
    if (!plugin || !*plugin || !std::filesystem::is_regular_file(plugin)) {
        std::cout << "s7spectral plugin not built (S7_EDUCATION_SPECTRAL_PLUGIN): IN08 and SP16 skipped\n";
        return 77;
    }
    require(loader.load_plugin(plugin, registry), std::string("cannot load s7spectral from ") + plugin);
    in08(fixture);
    sp16(fixture);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
