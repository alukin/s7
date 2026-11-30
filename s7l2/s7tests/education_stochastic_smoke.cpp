// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// SP15 and IN01–IN05: each saved diagram runs through the production loader,
// validator, compiler and runtime with the s7noise plugin (and, for IN02, the
// s7spectral plugin). Every recorded sample is compared with the exact graph
// relations of education_stochastic_reference.hpp, computed from the recorded
// noise; the statistical claims of each guide are then tested over many
// independent seeds against analytical moments, Q-function probabilities and
// 99.99 % intervals. Noise samples themselves are never compared with fixed
// numbers: std::normal_distribution is not portable across standard libraries.
//
// Usage: s7tests_education_stochastic            (SP15, IN01, IN03, IN04, IN05)
//        s7tests_education_stochastic <s7spectral plugin>   (IN02; exit 77 if absent)
#include "diagram_harness.hpp"
#include "education_assets.hpp"
#include "education_stochastic_reference.hpp"
#include <s7/plugin_loader.hpp>
#include <s7/schema_library.hpp>
#include <filesystem>
#include <iostream>
#include <sstream>

namespace {
using namespace s7tests::education::stochastic;
using Document = boost::json::object;
void require(bool ok, const std::string& what) { if (!ok) throw std::runtime_error(what); }

Document load(const StochasticLab& lab)
{
    return s7tests::read_json_object(s7tests::education_diagram_path(S7_STOCHASTIC_LABS_DIR, lab.file + ".s7diagram"));
}
boost::json::object& params(Document& doc, const std::string& id)
{
    for (auto& e : doc.at("schema").at("elements").as_array())
        if (e.at("id").as_string() == id) return e.as_object()["params"].as_object();
    throw std::runtime_error("Missing element " + id);
}

Series run(const StochasticLab& lab, const Document& doc)
{
    auto schema = s7::SchemaLibraryLoader::build_schema(doc.at("schema"));
    schema.set_rate(s7::Rate::from_hz(stochastic_rate));
    const auto validation = s7::Validator::validate(schema);
    require(validation.ok(), lab.id + " production validation" + (validation.errors.empty() ? "" : ": " + validation.errors.front()));
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    runtime.set_model_time_rate(s7::Rate::from_hz(stochastic_rate));
    s7::ObservationService observe(runtime);
    std::vector<s7::ProbePoint> probes;
    for (const auto& p : lab.probes) probes.push_back({p.element, p.port});
    const auto count = static_cast<int>(std::lround(lab.seconds * stochastic_rate));
    Series series;
    for (int n = 0; n < count; ++n) {
        runtime.step();
        const auto snapshot = observe.snapshot(probes);
        require(snapshot.step == std::size_t(n + 1), "step count");
        require(std::abs(*snapshot.model_time_seconds - (n + 1) / stochastic_rate) < 1e-12, "sample timestamp");
        for (std::size_t i = 0; i < probes.size(); ++i) {
            const double value = snapshot.samples[i].to_display_double();
            require(std::isfinite(value), lab.id + " finite output");
            series[probe_key(lab.probes[i].element, lab.probes[i].port)].push_back(value);
        }
    }
    return series;
}
Series run_seeded(const StochasticLab& lab, Document doc, const std::vector<std::pair<std::string, std::int64_t>>& seeds)
{
    for (const auto& [element, seed] : seeds) params(doc, element)["seed"] = seed;
    return run(lab, doc);
}

void relations(const std::string& lab, const Series& s, double tolerance, const RelationOptions& options = {})
{
    const auto v = stochastic_relations(lab, s, options);
    require(v.worst <= tolerance, "relation violated: " + v.where);
}
void check_z(std::span<const double> z, const std::string& what)
{
    const auto r = z_check(z);
    std::ostringstream text;
    text << what << ": " << z.size() << " seeds, mean z " << r.mean << ", sum z² " << r.sum_squares << " in [" << r.low << ", " << r.high << "]";
    require(r.ok, "statistics outside the 99.99 % interval: " + text.str());
    std::cout << "  " << text.str() << '\n';
}
void check_rate(double hits, double trials, double probability, const std::string& what)
{
    const auto [low, high] = wilson(hits, trials);
    std::ostringstream text;
    text << what << ": " << hits << "/" << trials << " = " << hits / trials << ", theory " << probability << ", 99.99 % Wilson ["
         << low << ", " << high << "]";
    require(low <= probability && probability <= high, "rate outside its interval: " + text.str());
    std::cout << "  " << text.str() << '\n';
}
bool differs(const std::vector<double>& a, const std::vector<double>& b) { return a != b; }

void sp15(const StochasticLab& lab)
{
    const auto doc = load(lab);
    const auto base = run(lab, doc);
    relations("SP15", base, 1e-12);
    require(base == run(lab, doc), "SP15 a nonzero seed repeats bitwise on one build");
    const auto& prbs = series_of(base, "prbs");
    // Four whole periods (508 samples): 64 highs and 63 lows per period.
    require(series_of(base, "prbs_mean")[126] == 1. / 127 && series_of(base, "prbs_mean")[507] == 1. / 127, "SP15 PRBS mean 1/127");
    require(series_of(base, "prbs_lag1")[126] == 0 && series_of(base, "prbs_lag1")[507] == -3. / 508, "SP15 PRBS lag-1 mean");
    require(std::equal(prbs.begin(), prbs.begin() + 127, prbs.begin() + 127), "SP15 PRBS7 period 127");
    // One period has a flat periodogram: |X[k]|² = 128 for k ≠ 0, X[0] = 1.
    const auto spectrum = direct_dft(std::span(prbs).first(127));
    require(std::abs(spectrum[0] - 1.) < 1e-9, "SP15 PRBS DC bin");
    for (std::size_t k = 1; k < 127; ++k) require(std::abs(std::norm(spectrum[k]) - 128) < 1e-9, "SP15 PRBS flat |X[k]|² = 128");
    // Another seed: another noise realization, the same PRBS.
    const auto other = run_seeded(lab, doc, {{"noise", 16}});
    relations("SP15", other, 1e-12);
    require(differs(series_of(other, "noise"), series_of(base, "noise")) && series_of(other, "prbs") == prbs, "SP15 the seed changes only the noise");
    // seed 0 draws from std::random_device: two runs differ.
    require(differs(series_of(run_seeded(lab, doc, {{"noise", 0}}), "noise"), series_of(run_seeded(lab, doc, {{"noise", 0}}), "noise")),
            "SP15 seed 0 is not reproducible");
    // 100 independent seeds: mean and lag-1 estimates at n = 507 and the
    // exponential tail of one 127-sample periodogram, P(|X|² > 3·127σ²) = e⁻³.
    std::vector<double> z_mean, z_lag;
    double tail = 0, bins = 0;
    for (int seed = 1001; seed <= 1100; ++seed) {
        const auto s = run_seeded(lab, doc, {{"noise", seed}});
        relations("SP15", s, 1e-12);
        z_mean.push_back(series_of(s, "noise_mean")[507] * std::sqrt(508.));
        z_lag.push_back(series_of(s, "noise_lag1")[507] * 508 / std::sqrt(507.));
        const auto x = direct_dft(std::span(series_of(s, "noise")).first(127));
        for (std::size_t k = 1; k <= 63; ++k, ++bins) tail += std::norm(x[k]) > 3 * 127;
    }
    std::cout << "SP15 exact PRBS7 sequence, mean 1/127, lag-1 −3/508 V², flat |X|² = 128; noise:\n";
    check_z(z_mean, "noise mean·√508");
    check_z(z_lag, "noise lag-1 mean·508/√507");
    check_rate(tail, bins, std::exp(-3.), "periodogram bins above 3× the PSD");
}

void in01(const StochasticLab& lab)
{
    const auto doc = load(lab);
    const auto base = run(lab, doc);
    relations("IN01", base, 1e-12);
    require(base == run(lab, doc), "IN01 a nonzero seed repeats bitwise on one build");
    require(differs(series_of(run_seeded(lab, doc, {{"noise", 0}}), "noise"), series_of(run_seeded(lab, doc, {{"noise", 0}}), "noise")),
            "IN01 seed 0 is not reproducible");
    // An ensemble of 400 seeds: S[n] ~ N(0, (n+1)σ²), the time average's 95 %
    // band ±1.96/16 at n = 255, and runs with different seeds uncorrelated.
    std::vector<double> z63, z255, z_pairs;
    std::vector<std::vector<double>> noise;
    double covered = 0;
    for (int seed = 1; seed <= 400; ++seed) {
        const auto s = run_seeded(lab, doc, {{"noise", seed}});
        relations("IN01", s, 1e-12);
        z63.push_back(series_of(s, "walk")[63] / 8);
        z255.push_back(series_of(s, "walk")[255] / 16);
        covered += std::abs(series_of(s, "time_average")[255]) < 1.9599639845400545 / 16;
        noise.push_back(series_of(s, "noise"));
    }
    for (std::size_t i = 0; i + 1 < noise.size(); i += 2) {
        double dot = 0;
        for (std::size_t n = 0; n < 256; ++n) dot += noise[i][n] * noise[i + 1][n];
        z_pairs.push_back(dot / 16);
    }
    std::cout << "IN01 exact walk/average relations; seed 0 not reproducible; ensemble:\n";
    check_z(z63, "walk[63]/√64");
    check_z(z255, "walk[255]/√256");
    check_rate(covered, 400, .95, "time average inside ±1.96σ/√256");
    check_z(z_pairs, "seed 2i−1 · seed 2i correlation·√256");
}

void in02(const StochasticLab& lab)
{
    const auto doc = load(lab);
    const auto base = run(lab, doc);
    relations("IN02", base, 1e-12);
    require(base == run(lab, doc), "IN02 repeatability");
    const auto valid_from = std::size_t(in02_window - 1);
    // 40 independent seed pairs: the lag is 7 at every valid step; the peak
    // value and the echo's autocorrelation agree with exact Gaussian moments.
    const double peak_mean = double(in02_window - in02_delay) / in02_window;
    const double peak_sd = std::sqrt((in02_window - in02_delay) * 2.25) / in02_window; // Var(s²) + Var(v s) = 2 + 0.25
    const std::vector<double> echo_r{1.25, 0, 0, 0, 0, 0, 0, .5};
    std::vector<double> z_peak, z_r0, z_r3, z_r7;
    for (int seed = 1; seed <= 40; ++seed) {
        const auto s = run_seeded(lab, doc, {{"source", seed}, {"interference", 1000 + seed}});
        relations("IN02", s, 1e-12);
        const auto& lag = series_of(s, "peak", 0);
        for (std::size_t n = valid_from; n < lag.size(); ++n) require(lag[n] == in02_delay, "IN02 the lag is +7 once valid");
        z_peak.push_back((series_of(s, "peak", 1).back() - peak_mean) / peak_sd);
        const auto echo = std::span(series_of(s, "echo")).last(in02_window);
        const auto z = [&](int m, double mean) {
            return (biased_correlation(echo, echo, m) - mean) / std::sqrt(biased_lag_variance(echo_r, in02_window, m));
        };
        z_r0.push_back(z(0, 1.25));
        z_r3.push_back(z(3, 0));
        z_r7.push_back(z(7, .5 * (in02_window - in02_delay) / in02_window));
    }
    std::cout << "IN02 exact relations and ArgMax = direct biased correlation; lag +7 for 40 seeds:\n";
    check_z(z_peak, "peak value about 249/256 V²");
    check_z(z_r0, "echo R(0) about 1.25 V²");
    check_z(z_r3, "echo R(3) about 0");
    check_z(z_r7, "echo R(7) about 0.5·249/256 V²");
    // Exchanging the inputs reverses the sign: the source leads by 7.
    auto swapped = load(lab);
    for (auto& c : swapped.at("schema").at("connections").as_array()) {
        auto& o = c.as_object();
        if (o.at("to_element") == "xcorr") o["to_port"] = o.at("from_element") == "source" ? 0 : 1;
    }
    const auto reversed = run(lab, swapped);
    relations("IN02", reversed, 1e-12, {.swapped = true});
    for (std::size_t n = valid_from; n < reversed.at("peak:0").size(); ++n) require(reversed.at("peak:0")[n] == -in02_delay, "IN02 swapped lag −7");
    // Failure: a search range ±4 cannot contain the delay. The answer is a noise peak.
    double largest = 0;
    for (int seed = 1; seed <= 40; ++seed) {
        auto narrow = load(lab);
        params(narrow, "xcorr")["max_lag"] = 4;
        params(narrow, "peak")["length"] = 9;
        params(narrow, "peak")["index_offset"] = -4;
        const auto s = run_seeded(lab, narrow, {{"source", seed}, {"interference", 1000 + seed}});
        relations("IN02", s, 1e-12, {.max_lag = 4});
        for (std::size_t n = valid_from; n < s.at("peak:0").size(); ++n) {
            require(std::abs(s.at("peak:0")[n]) <= 4, "IN02 narrow lag inside ±4");
            largest = std::max(largest, s.at("peak:1")[n]);
        }
    }
    require(largest < .5, "IN02 without the true lag the peak stays a noise value");
    std::cout << "  swapped inputs: lag −7; max_lag 4: largest noise peak " << largest << " V² (true peak ≈ 0.97)\n";
}

void in03(const StochasticLab& lab)
{
    const auto doc = load(lab);
    const auto base = run(lab, doc);
    relations("IN03", base, 1e-11);
    require(base == run(lab, doc), "IN03 repeatability");
    auto louder = load(lab);
    params(louder, "tone")["amplitude"] = 2;
    relations("IN03", run(lab, louder), 1e-11, {.edited = true});
    constexpr double fs = stochastic_rate, sigma2 = 1, amplitude = 1;
    // Hann peak at a coherent bin: |a + Z|² with a = A S1/2 and circular Z ~ CN(0, σ² S2).
    const auto peak_moments = [&](std::size_t n) {
        const auto w = periodic_hann(n);
        double s1 = 0, s2 = 0;
        for (const double v : w) { s1 += v; s2 += v * v; }
        const double a2 = std::pow(amplitude * s1 / 2, 2), scale = 2 / (fs * s2);
        return std::pair{scale * (a2 + sigma2 * s2), scale * std::sqrt(2 * a2 * sigma2 * s2 + sigma2 * sigma2 * s2 * s2)};
    };
    const auto [mean256, sd256] = peak_moments(256);
    const auto [mean1024, sd1024] = peak_moments(1024);
    std::vector<double> z256, z1024, z_power;
    double tail = 0, tail_bins = 0, bartlett_tail = 0, bartlett_sum = 0, bartlett_bins = 0;
    for (int seed = 1; seed <= 40; ++seed) {
        const auto s = run_seeded(lab, doc, {{"noise", seed}});
        relations("IN03", s, 1e-11);
        const auto& x = series_of(s, "signal");
        const auto& noise = series_of(s, "noise");
        const auto hann = periodic_hann(1024);
        // Integrated PSD = window-weighted mean square (Parseval), for every run.
        const auto psd = one_sided_psd(x, hann, fs);
        double integral = 0, weighted = 0, energy = 0;
        for (const double p : psd) integral += p * fs / 1024;
        for (std::size_t n = 0; n < x.size(); ++n) { weighted += hann[n] * hann[n] * x[n] * x[n]; energy += hann[n] * hann[n]; }
        require(std::abs(integral - weighted / energy) < 1e-10 * weighted / energy, "IN03 integrated PSD = weighted mean square");
        z1024.push_back((psd[128] - mean1024) / sd1024);
        z256.push_back((one_sided_psd(std::span(x).first(256), periodic_hann(256), fs)[32] - mean256) / sd256);
        // Mean square: E = mean(tone²) + σ², Var = (2σ⁴N + 4σ² Σ tone²)/N².
        double tone2 = 0;
        for (const double t : series_of(s, "tone")) tone2 += t * t;
        const double n = 1024;
        z_power.push_back((series_of(s, "mean_square").back() - tone2 / n - sigma2) / (std::sqrt(2 * sigma2 * sigma2 * n + 4 * sigma2 * tone2) / n));
        // Rectangular periodogram of the noise alone: independent Exp(1) bins.
        const auto spectrum = direct_dft(noise);
        for (std::size_t k = 1; k < 512; ++k, ++tail_bins) tail += std::norm(spectrum[k]) > 3 * 1024 * sigma2;
        // Bartlett: 16 non-overlapping 64-sample segments, each bin a Gamma(16)/16.
        std::vector<double> average(32);
        for (std::size_t segment = 0; segment < 16; ++segment) {
            const auto part = direct_dft(std::span(noise).subspan(64 * segment, 64));
            for (std::size_t k = 1; k < 32; ++k) average[k] += std::norm(part[k]) / (64 * sigma2) / 16;
        }
        for (std::size_t k = 1; k < 32; ++k, ++bartlett_bins) {
            bartlett_tail += average[k] > 1.5;
            bartlett_sum += average[k];
        }
    }
    std::cout << "IN03 exact relations and integrated PSD; 40 seeds:\n";
    check_z(z256, "Hann PSD at 8 Hz, N = 256, about " + std::to_string(mean256) + " V²/Hz");
    check_z(z1024, "Hann PSD at 8 Hz, N = 1024, about " + std::to_string(mean1024) + " V²/Hz");
    check_z(z_power, "mean square about 1.5 V²");
    check_rate(tail, tail_bins, std::exp(-3.), "one periodogram: bins above 3× the PSD");
    check_rate(bartlett_tail, bartlett_bins, erlang_tail(16, 24), "16-segment average: bins above 1.5× the PSD");
    const double bartlett_mean = bartlett_sum / bartlett_bins, bartlett_z = (bartlett_mean - 1) / std::sqrt(1. / 16 / bartlett_bins);
    require(std::abs(bartlett_z) <= z_9999, "IN03 the averaged periodogram is unbiased");
    std::cout << "  averaged periodogram mean " << bartlett_mean << " × 2σ²/Fs (z " << bartlett_z << ")\n";
}

void in04(const StochasticLab& lab)
{
    const auto doc = load(lab);
    const auto base = run(lab, doc);
    relations("IN04", base, 1e-12);
    require(base == run(lab, doc), "IN04 repeatability");
    const FirMoments model{in04_taps, 1};
    constexpr int count = 1024, segment = 64;
    std::vector<std::pair<double, double>> moments;
    for (int k = 0; k < 3; ++k) moments.push_back(model.cross(k, count));
    moments.push_back(model.power(count));
    std::vector<std::vector<double>> z(4);
    std::vector<double> ratio(segment / 2), ratio_var(segment / 2);
    std::vector<double> expected(segment / 2);
    for (int k = 1; k < segment / 2; ++k) {
        const auto [power, square] = model.segment_bin(k, segment);
        expected[std::size_t(k)] = power;
        ratio_var[std::size_t(k)] = 1 + std::pow(square / power, 2);
    }
    int averaged = 0;
    for (int seed = 1; seed <= 50; ++seed) {
        const auto s = run_seeded(lab, doc, {{"noise", seed}});
        relations("IN04", s, 1e-12);
        const std::vector<std::string> names{"h0", "h1", "h2", "output_power"};
        for (std::size_t i = 0; i < 4; ++i) z[i].push_back((series_of(s, names[i]).back() - moments[i].first) / std::sqrt(moments[i].second));
        // Bartlett periodogram of the output, segments 1…15 (segment 0 holds the start-up).
        const auto& y = series_of(s, "system");
        for (int part = 1; part < count / segment; ++part, ++averaged) {
            const auto x = direct_dft(std::span(y).subspan(std::size_t(part * segment), segment));
            for (int k = 1; k < segment / 2; ++k) ratio[std::size_t(k)] += std::norm(x[std::size_t(k)]) / expected[std::size_t(k)];
        }
    }
    std::cout << "IN04 exact FIR/correlation relations; 50 seeds:\n";
    const std::vector<std::string> labels{"ĥ0 about 1 V²", "ĥ1 about 0.5 V²", "ĥ2 about −0.25 V²", "output power about 1.3125 V²"};
    for (std::size_t i = 0; i < 4; ++i) check_z(z[i], labels[i] + " (mean " + std::to_string(moments[i].first) + ")");
    // Output PSD = |H|² × input PSD: every averaged bin within 4.5 standard errors
    // (segments sharing two samples of filter memory are treated as independent).
    for (int k = 1; k < segment / 2; ++k) {
        const double mean = ratio[std::size_t(k)] / averaged, se = std::sqrt(ratio_var[std::size_t(k)] / averaged);
        require(std::abs(mean - 1) <= 4.5 * se, "IN04 averaged output periodogram, bin " + std::to_string(k) + ": " + std::to_string(mean));
    }
    const double low = fir_power_gain(in04_taps, 2 * std::numbers::pi / segment), high = fir_power_gain(in04_taps, 2 * std::numbers::pi * 31 / segment);
    std::cout << "  averaged output PSD matches |H|²·2σ²/Fs in 31 bins (" << averaged << " segments); |H|² " << low << " at 1 Hz, " << high
              << " at 31 Hz\n";
    // σ = 2 V: if the library draws exactly twice the σ = 1 values, every estimate is ×4.
    auto louder = load(lab);
    params(louder, "noise")["amplitude"] = 2;
    const auto twice = run(lab, louder);
    relations("IN04", twice, 1e-12);
    const auto& w1 = series_of(base, "noise");
    const auto& w2 = series_of(twice, "noise");
    bool scaled = true;
    for (std::size_t n = 0; n < w1.size(); ++n) scaled = scaled && w2[n] == 2 * w1[n];
    if (scaled) {
        for (const auto* name : {"h0", "h1", "h2", "output_power"})
            require(std::abs(series_of(twice, name).back() - 4 * series_of(base, name).back()) < 1e-12 * std::max(1., std::abs(series_of(twice, name).back())),
                    std::string("IN04 σ = 2 V multiplies ") + name + " by 4");
        std::cout << "  σ = 2 V draws exactly 2× the σ = 1 V noise here: every estimate ×4\n";
    } else {
        std::cout << "  σ = 2 V noise is not exactly 2× the σ = 1 V draws in this standard library (relations still exact)\n";
    }
}

void in05(const StochasticLab& lab)
{
    const auto doc = load(lab);
    const auto base = run(lab, doc);
    relations("IN05", base, 1e-12);
    require(base == run(lab, doc), "IN05 repeatability");
    // Decision instants: H1 at the end of each pulse (n = 32k + 4), H0 16 samples
    // later (window 32k+16…32k+20 holds no pulse). Windows never overlap, so the
    // 2 × 64 trials per run are independent.
    const double sd = std::sqrt(5.);
    std::cout << "IN05 exact relations; 40 seeds × 64 pulses per threshold:\n";
    std::vector<std::pair<double, double>> roc;
    for (const double threshold : {2.5, 1., 4., 5.2}) {
        auto d = load(lab);
        params(d, "threshold")["value"] = threshold;
        double false_alarm = 0, detect = 0, mis_false_alarm = 0, mis_detect = 0, trials = 0;
        for (int seed = 1; seed <= 40; ++seed) {
            const auto s = run_seeded(lab, d, {{"noise", seed}});
            relations("IN05", s, 1e-12, {.threshold = threshold});
            const auto& decision = series_of(s, "decision");
            const auto& mis = series_of(s, "mismatched_decision");
            for (std::size_t k = 0; k < decision.size() / in05_period; ++k, ++trials) {
                const auto h1 = k * in05_period + 4, h0 = h1 + 16;
                detect += decision[h1]; false_alarm += decision[h0];
                mis_detect += mis[h1]; mis_false_alarm += mis[h0];
            }
        }
        const auto tag = " at γ = " + std::to_string(threshold) + " V";
        check_rate(false_alarm, trials, q_function(threshold / sd), "P_FA" + tag);
        check_rate(detect, trials, q_function((threshold - 5) / sd), "P_D" + tag);
        check_rate(mis_false_alarm, trials, q_function(threshold / sd), "unreversed P_FA" + tag);
        check_rate(mis_detect, trials, q_function((threshold - 1) / sd), "unreversed P_D" + tag);
        roc.emplace_back(false_alarm / trials, detect / trials);
    }
    std::cout << "  measured ROC (P_FA, P_D):";
    for (const auto& [f, d] : roc) std::cout << " (" << f << ", " << d << ")";
    std::cout << '\n';
}
} // namespace

int main(int argc, char** argv)
try {
    auto& registry = s7::ElementRegistry::instance();
    s7::register_builtin_elements(registry);
    s7::PluginLoader loader({}, std::cout);
    require(loader.load_plugin(S7_NOISE_PLUGIN, registry), "cannot load the s7noise plugin " S7_NOISE_PLUGIN);
    if (argc > 1) {
        // IN02 needs the out-of-tree s7spectral plugin (built by s7spectral_sdk_smoke).
        if (!std::filesystem::exists(argv[1])) {
            std::cout << "s7spectral plugin not built: " << argv[1] << '\n';
            return 77;
        }
        require(loader.load_plugin(argv[1], registry), std::string("cannot load ") + argv[1]);
        in02(stochastic_lab("IN02"));
        return 0;
    }
    sp15(stochastic_lab("SP15"));
    in01(stochastic_lab("IN01"));
    in03(stochastic_lab("IN03"));
    in04(stochastic_lab("IN04"));
    in05(stochastic_lab("IN05"));
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
