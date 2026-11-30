// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// SP02, SP04, SP13 (no argument) and SP12 (argument "SP12"; needs the
// s7spectral and s7wavelet plugins): each saved diagram runs through the
// production loader, validator, compiler and runtime. Every observed channel,
// and every other output the oracle defines, is compared sample by sample
// with education_signals_later_reference.hpp; then each lesson's variation,
// approximation envelope and failure case is checked.
#include "diagram_harness.hpp"
#include "education_assets.hpp"
#include "education_signals_later_reference.hpp"
#include "s7/plugin_loader.hpp"
#include <s7/schema_library.hpp>
#include <cstdlib>
#include <iostream>
#include <set>

namespace {
using namespace s7tests::education;
using Document = boost::json::object;
constexpr long double pi = std::numbers::pi_v<long double>;
void require(bool ok, const std::string& what) { if (!ok) throw std::runtime_error(what); }

Document load(const LaterLab& lab)
{
    auto doc = s7tests::read_json_object(s7tests::education_diagram_path(S7_SIGNALS_LATER_LABS_DIR, lab.file + ".s7diagram"));
    require(std::abs(doc.at("dt").to_number<double>() * lab.rate - 1) < 1e-15, lab.id + " saved rate");
    require(doc.at("studio_run").at("runtime_seconds").to_number<double>() == lab.seconds, lab.id + " saved duration");
    return doc;
}
void set(Document& doc, const std::string& id, const std::string& parameter, boost::json::value value)
{
    for (auto& e : doc.at("schema").at("elements").as_array())
        if (e.at("id").as_string() == id) { e.as_object()["params"].as_object()[parameter] = std::move(value); return; }
    throw std::runtime_error("Missing element " + id);
}
bool has_element(const Document& doc, const std::string& id)
{
    for (const auto& e : doc.at("schema").at("elements").as_array()) if (e.at("id").as_string() == id) return true;
    return false;
}

// The channels the diagram's observers display, from its wires.
std::vector<std::pair<std::string, std::size_t>> observed(const Document& doc)
{
    std::set<std::string> observers;
    for (const auto& node : doc.at("diagram").at("nodes").as_array())
        if (const auto* o = node.as_object().if_contains("observer"); o && o->as_bool()) observers.insert(std::string(node.at("id").as_string()));
    std::vector<std::pair<std::string, std::size_t>> result;
    for (const auto& wire : doc.at("diagram").at("wires").as_array()) {
        const auto& from = wire.at("from").at("port").as_array();
        const auto& to = wire.at("to").at("port").as_array();
        if (!observers.contains(std::string(to.at(0).as_string()))) continue;
        std::pair<std::string, std::size_t> channel{std::string(from.at(0).as_string()), std::size_t(from.at(2).to_number<std::int64_t>())};
        if (std::find(result.begin(), result.end(), channel) == result.end()) result.push_back(channel);
    }
    return result;
}

// Runs `count` steps at `rate` Hz and returns every observed channel plus
// every oracle channel whose element is in the graph.
LaterTraces run(const LaterLab& lab, Document doc, double rate, std::size_t count, const LaterTraces& oracle)
{
    doc["dt"] = 1 / rate;
    s7::configure_schema_discretization(doc.at("schema"), 1 / rate);
    std::vector<s7::ProbePoint> probes;
    std::vector<std::string> keys;
    for (const auto& [element, port] : observed(doc)) {
        require(oracle.contains(later_key(element, port)), lab.id + " oracle covers observed " + later_key(element, port));
        probes.push_back({element, port});
        keys.push_back(later_key(element, port));
    }
    require(!probes.empty(), lab.id + " has observed channels");
    for (const auto& [key, _] : oracle) {
        const auto split = key.rfind(':');
        const auto element = key.substr(0, split);
        if (std::find(keys.begin(), keys.end(), key) != keys.end() || !has_element(doc, element)) continue;
        probes.push_back({element, std::size_t(std::stoul(key.substr(split + 1)))});
        keys.push_back(key);
    }
    auto schema = s7::SchemaLibraryLoader::build_schema(doc.at("schema"));
    schema.set_rate(s7::Rate::from_hz(rate));
    const auto validation = s7::Validator::validate(schema);
    require(validation.ok(), lab.id + " production validation" + (validation.errors.empty() ? "" : ": " + validation.errors.front()));
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    runtime.set_model_time_rate(s7::Rate::from_hz(rate));
    s7::ObservationService observe(runtime);
    LaterTraces trace;
    for (std::size_t n = 0; n < count; ++n) {
        runtime.step();
        const auto snapshot = observe.snapshot(probes);
        require(snapshot.step == n + 1, lab.id + " step count");
        require(std::abs(*snapshot.model_time_seconds - double(n + 1) / rate) < 1e-9, lab.id + " sample timestamp");
        for (std::size_t i = 0; i < probes.size(); ++i) {
            const double value = snapshot.samples[i].to_display_double();
            require(std::isfinite(value), lab.id + " finite " + keys[i]);
            trace[keys[i]].push_back(value);
        }
    }
    return trace;
}

void compare(const LaterTraces& actual, const LaterTraces& reference, double tolerance, const std::string& tag)
{
    for (const auto& [key, values] : actual) {
        const auto& expected = reference.at(key);
        for (std::size_t n = 0; n < values.size(); ++n) {
            require(std::abs(values[n] - expected[n]) <= tolerance * std::max(1.0, std::abs(expected[n])),
                    tag + " " + key + " n=" + std::to_string(n) + ": " + std::to_string(values[n]) + " vs " + std::to_string(expected[n]));
        }
    }
}
double peak_abs(const std::vector<double>& v, std::size_t from = 0, std::size_t to = SIZE_MAX)
{
    double m = 0;
    for (std::size_t n = from; n < std::min(to, v.size()); ++n) m = std::max(m, std::abs(v[n]));
    return m;
}
// Direct DFT bin with peak-amplitude normalization 2/N (independent of production FFT code).
double dft_amplitude(const std::vector<double>& x, std::size_t k)
{
    std::complex<long double> sum{};
    for (std::size_t n = 0; n < x.size(); ++n) sum += static_cast<long double>(x[n]) * std::polar(1.0L, -2 * pi * k * n / x.size());
    return static_cast<double>(std::abs(sum) * 2 / x.size());
}

void sp02(const LaterLab& lab)
{
    const auto check = [&](Document doc, const BeatParams& p, std::size_t count, const std::string& tag) {
        const auto reference = beat_traces(p, count);
        const auto trace = run(lab, std::move(doc), double(p.rate), count, reference);
        compare(trace, reference, 1e-10, "SP02 " + tag);
        return trace;
    };
    auto doc = load(lab);
    const auto base = check(doc, {}, 256, "saved");
    require(peak_abs(base.at("residual:0")) < 1e-12, "SP02 the sum and the product form agree");
    for (const std::size_t n : {32, 96, 160, 224}) require(std::abs(base.at("sum:0")[n]) < 1e-12, "SP02 beat null every 0.5 s from 0.25 s");
    for (std::size_t k = 0; k <= 128; ++k) {
        const double expected = k == 20 || k == 24 ? 1 : 0; // 10 and 12 Hz in 0.5 Hz bins
        require(std::abs(dft_amplitude(base.at("sum:0"), k) - expected) < 1e-10, "SP02 sum spectrum bin " + std::to_string(k));
    }
    // One tone's phase: the beat moves 0.125 s earlier; the product branch no longer matches.
    auto phased = doc;
    set(phased, "tone_high", "phase", double(pi / 2));
    BeatParams p; p.high_phase = pi / 2;
    const auto shifted = check(phased, p, 256, "phase edit");
    require(std::abs(shifted.at("sum:0")[16]) < 1e-12 && std::abs(base.at("sum:0")[16]) > .5, "SP02 the null moves to 0.125 s");
    require(std::abs(peak_abs(shifted.at("residual:0")) - std::sqrt(2.0)) < 1e-3, "SP02 the stale product form misses by up to √2");
    set(phased, "carrier", "phase", double(pi / 4));
    set(phased, "envelope", "phase", double(3 * pi / 4));
    p.carrier_phase = pi / 4; p.envelope_phase = 3 * pi / 4;
    require(peak_abs(check(phased, p, 256, "repaired").at("residual:0")) < 1e-12, "SP02 the identity with φ/2 repairs the product");
    // Failure: 21 Hz. The 12 Hz tone aliases to 9 Hz with reversed sign; the identity still holds.
    BeatParams slow; slow.rate = 21;
    const auto aliased = check(doc, slow, 42, "21 Hz");
    for (std::size_t n = 0; n < 42; ++n) {
        const double alias = double(std::sin(2 * pi * 10 * n / 21) - std::sin(2 * pi * 9 * n / 21));
        require(std::abs(aliased.at("sum:0")[n] - alias) < 1e-10, "SP02 at 21 Hz the samples are 10 Hz minus 9 Hz");
    }
    require(peak_abs(aliased.at("residual:0")) < 1e-12, "SP02 the identity holds at any sample rate");
    for (std::size_t k = 0; k <= 21; ++k) {
        const double expected = k == 18 || k == 20 ? 1 : 0;
        require(std::abs(dft_amplitude(aliased.at("sum:0"), k) - expected) < 1e-10, "SP02 21 Hz spectrum: 9 and 10 Hz only");
    }
    // Extension: equal frequencies give no beat, amplitude 2 cos(φ/2) = 1.
    auto equal = doc;
    set(equal, "tone_high", "frequency_hz", 10);
    set(equal, "tone_high", "phase", double(2 * pi / 3));
    BeatParams same; same.high_hz = 10; same.high_phase = 2 * pi / 3;
    const auto steady = check(equal, same, 256, "equal frequencies");
    require(peak_abs(steady.at("sum:0")) <= 1 + 1e-12 && peak_abs(steady.at("sum:0"), 128) > .99, "SP02 equal tones: constant 1 V amplitude");
    std::cout << "SP02 exact sum/product, beat nulls, phase shift and repair, 21 Hz alias and equal-frequency cases\n";
}

double sqnr(const LaterTraces& t, const std::string& error) { return 10 * std::log10(t.at("signal_energy:0").back() / t.at(error).back()); }

void sp04(const LaterLab& lab)
{
    const auto check = [&](Document doc, const AdcParams& p, const std::string& tag) {
        const auto reference = adc_traces(p, 4096);
        // No held value may sit near a decision threshold, or rounding could flip a level.
        for (const auto value : reference.at("hold:0"))
            for (const int bits : {p.bits_a, p.bits_b}) require(threshold_distance(value, bits, 1) > 1e-6, "SP04 oracle margin " + tag);
        const auto trace = run(lab, std::move(doc), 4096, 4096, reference);
        compare(trace, reference, 1e-10, "SP04 " + tag);
        const auto& source = trace.at("source:0");
        const auto& hold = trace.at("hold:0");
        for (std::size_t n = 0; n < hold.size(); ++n) {
            require(hold[n] == source[n / 8 * 8], "SP04 the hold keeps the input taken at the clock edge");
            if (n % 8) require(hold[n] == hold[n - 1], "SP04 the held value changes only on a clock edge");
        }
        return trace;
    };
    auto doc = load(lab);
    const auto base = check(doc, {}, "saved");
    for (const auto& [error, bits] : {std::pair{"error4:0", 4}, std::pair{"error8:0", 8}}) {
        const double half = double(quantizer_step(bits, 1)) / 2;
        require(peak_abs(base.at(error)) <= half * (1 + 1e-12), "SP04 |error| ≤ Δ/2 inside the range");
        require(peak_abs(base.at(error)) > .99 * half, "SP04 the error reaches nearly Δ/2");
    }
    require(std::abs(base.at("signal_energy:0").back() - 4096 * .99 * .99 / 2) < 1e-8, "SP04 signal energy of whole cycles");
    const double s4 = sqnr(base, "error4_energy:0"), s8 = sqnr(base, "error8_energy:0");
    require(std::abs(s4 - textbook_sqnr_db(4, .99)) < .5 && std::abs(s8 - textbook_sqnr_db(8, .99)) < .5, "SP04 SQNR within 0.5 dB of 6.02b+1.76");
    require(s8 - s4 > 23 && s8 - s4 < 25, "SP04 four more bits give about 24 dB");
    require(peak_abs(base.at("hold_error:0")) <= .99 * 2 * double(pi) * 31 * 7 / 4096, "SP04 hold error below A·ω·7/F_s");
    // Variation: six bits.
    auto six = doc;
    set(six, "adc4", "bits", 6);
    AdcParams p6; p6.bits_a = 6;
    const double s6 = sqnr(check(six, p6, "6 bits"), "error4_energy:0");
    require(std::abs(s6 - textbook_sqnr_db(6, .99)) < .5, "SP04 6-bit SQNR within 0.5 dB");
    // Failure: overdrive to 1.2 V clips; the error leaves the Δ/2 bound.
    auto loud = doc;
    set(loud, "source", "amplitude", 1.2);
    AdcParams p12; p12.amplitude = 1.2L;
    const auto clipped = check(loud, p12, "1.2 V");
    require(peak_abs(clipped.at("error4:0")) > 2 * double(quantizer_step(4, 1)), "SP04 clipping error exceeds 2Δ");
    require(std::abs(peak_abs(clipped.at("error4:0")) - .2625) < 1e-3, "SP04 clipping error 1.2 − 0.9375 V");
    require(sqnr(clipped, "error4_energy:0") < 17 && sqnr(clipped, "error8_energy:0") < 20, "SP04 clipping caps SQNR");
    std::cout << "SP04 exact hold/quantizer/energies; SQNR " << s4 << ", " << s6 << ", " << s8 << " dB vs " << textbook_sqnr_db(4, .99) << ", "
              << textbook_sqnr_db(6, .99) << ", " << textbook_sqnr_db(8, .99) << " dB; clipped " << sqnr(clipped, "error4_energy:0") << " dB\n";
}

struct Sweep {
    double peak, lag, near, far;
};
void sp13(const LaterLab& lab)
{
    const double tau = 1 / (double(pi) * 4); // 1/(πB), B = 32/8 Hz
    const auto measure = [&](Document doc, double sweep, const std::string& tag) {
        set(doc, "chirp_cos", "sweep_time", sweep);
        set(doc, "chirp_sin", "sweep_time", sweep);
        ChirpParams p; p.sweep_time = sweep;
        const auto reference = chirp_traces(p, 3072);
        const auto trace = run(lab, std::move(doc), 256, 3072, reference);
        compare(trace, reference, 1e-9, "SP13 " + tag);
        const auto& envelope = trace.at("envelope:0");
        const auto coefficients = cookbook_bandpass(256, 32, 8);
        const auto sweep_samples = std::size_t(std::llround(sweep * 256));
        Sweep s{0, 0, 0, 0};
        std::size_t at = 0;
        for (std::size_t n = 0; n < envelope.size(); ++n) {
            if (envelope[n] > s.peak) { s.peak = envelope[n]; at = n; }
            if (n < 166) continue; // the 0.65 s start transient
            const auto f = chirp_frequency(p, n);
            const double deviation = std::abs(envelope[n] - double(biquad_magnitude(coefficients, 256, f)));
            if (std::abs(double(f) - 32) > 12) s.far = std::max(s.far, deviation);
            if (n < sweep_samples) s.near = std::max(s.near, deviation);
        }
        s.lag = at / 256.0 - sweep * (32 - 8) / (56 - 8);
        return s;
    };
    auto doc = load(lab);
    const auto c = cookbook_bandpass(256, 32, 8);
    require(std::abs(double(biquad_magnitude(c, 256, 32)) - 1) < 1e-15, "SP13 0 dB peak at 32 Hz");
    const auto slow = measure(doc, 12, "12 s sweep"), faster = measure(doc, 6, "6 s sweep"), fast = measure(doc, .75, "0.75 s sweep");
    require(slow.far < .002, "SP13 far from resonance the envelope follows |H(f)|");
    require(slow.peak > .98 && slow.peak <= 1, "SP13 a slow sweep nearly reaches the 0 dB peak");
    require(slow.lag > 1.5 * tau && slow.lag < 2.5 * tau, "SP13 the peak arrives about 2τ after the crossing");
    require(faster.near / slow.near > 1.5 && faster.near / slow.near < 2.5, "SP13 the quasi-steady error is first order in the sweep rate");
    require(fast.peak < .8 && fast.far > .03, "SP13 a fast sweep loses the peak and rings");
    std::cout << "SP13 exact chirp/recurrence; 12 s: peak " << slow.peak << ", lag " << slow.lag << " s (2τ = " << 2 * tau << "), far "
              << slow.far << ", near " << slow.near << "; 6 s near " << faster.near << "; 0.75 s: peak " << fast.peak << ", far " << fast.far << '\n';
}

int sp12(const LaterLab& lab)
{
    const char* spectral = std::getenv("S7_EDUCATION_SPECTRAL_PLUGIN");
    const char* wavelet = std::getenv("S7_EDUCATION_WAVELET_PLUGIN");
    if (!spectral || !wavelet || !std::filesystem::is_regular_file(spectral) || !std::filesystem::is_regular_file(wavelet)) {
        std::cout << "SP12 skipped: the s7spectral/s7wavelet plugins are not built (s7spectral_sdk_smoke)\n";
        return 77;
    }
    s7::PluginLoader loader;
    require(loader.load_plugin(spectral, s7::ElementRegistry::instance()), "SP12 loads s7spectral");
    require(loader.load_plugin(wavelet, s7::ElementRegistry::instance()), "SP12 loads s7wavelet");
    const auto check = [&](Document doc, const WaveletParams& p, const std::string& tag) {
        const auto reference = wavelet_traces(p, 1024);
        const auto trace = run(lab, std::move(doc), 256, 1024, reference);
        compare(trace, reference, 1e-10, "SP12 " + tag);
        return trace;
    };
    // Nonzero exactly on [first, last] within [from, 1024).
    const auto footprint = [](const std::vector<double>& v, std::size_t from, std::size_t first, std::size_t last, const std::string& what) {
        for (std::size_t n = from; n < v.size(); ++n) require((v[n] > 1e-12) == (n >= first && n <= last), "SP12 footprint " + what + " n=" + std::to_string(n));
    };
    const auto argmax = [](const std::vector<double>& v, std::size_t from) {
        return std::size_t(std::max_element(v.begin() + std::ptrdiff_t(from), v.end()) - v.begin());
    };
    const auto first_valid = [](const std::vector<double>& v) { return std::size_t(std::find(v.begin(), v.end(), 1.0) - v.begin()); };
    auto doc = load(lab);
    const auto base = check(doc, {}, "saved");
    const auto &w8 = base.at("wavelet8_magnitude:0"), &w32 = base.at("wavelet32_magnitude:0");
    const auto &f8 = base.at("fourier8_magnitude:0"), &f32 = base.at("fourier32_magnitude:0");
    require(first_valid(base.at("wavelet8:1")) == 246 && first_valid(base.at("wavelet32:1")) == 62, "SP12 full support after 2h samples");
    footprint(w8, 630, 640, 886, "wavelet 8 Hz");
    footprint(w32, 447, 640, 702, "wavelet 32 Hz");
    footprint(f8, 512, 640, 767, "Fourier 8 Hz");
    footprint(f32, 512, 640, 767, "Fourier 32 Hz");
    for (std::size_t n = 640; n <= 767; ++n) require(std::abs(f8[n] - .0625) < 1e-12 && std::abs(f32[n] - .0625) < 1e-12, "SP12 flat Fourier footprint 2·4/128");
    require(argmax(w8, 600) == 640 + 123 && argmax(w32, 600) == 640 + 31, "SP12 wavelet peaks lag the click by h");
    for (std::size_t n = 127; n < 384; ++n) require(std::abs(f8[n] - .1) < 1e-12 && f32[n] < 1e-12, "SP12 coherent tone in its own bin only");
    require(w8[123] / w8[300] > .45 && w8[123] / w8[300] < .55, "SP12 an edge value is a partial sum");
    // Edit: 12 cycles at 32 Hz, about the Fourier window's support.
    auto longer = doc;
    set(longer, "wavelet32", "cycles", 12);
    WaveletParams p; p.high_cycles = 12;
    const auto edited = check(longer, p, "12 cycles");
    require(first_valid(edited.at("wavelet32:1")) == 124, "SP12 12 cycles: 125 taps");
    footprint(edited.at("wavelet32_magnitude:0"), 509, 640, 764, "12-cycle wavelet");
    require(argmax(edited.at("wavelet32_magnitude:0"), 600) == 640 + 62, "SP12 12-cycle peak lags by 62");
    // Failure: a 1 Hz wavelet needs 1957 samples; none of the 1024 is valid.
    auto low = doc;
    set(low, "wavelet8", "frequency_hz", 1);
    WaveletParams p1; p1.low_hz = 1;
    const auto never = check(low, p1, "1 Hz");
    require(peak_abs(never.at("wavelet8:1")) == 0, "SP12 support longer than the record: never valid");
    // Failure: above Nyquist is refused before running.
    auto high = doc;
    set(high, "wavelet32", "frequency_hz", 200);
    bool refused = false;
    try {
        auto schema = s7::SchemaLibraryLoader::build_schema(high.at("schema"));
        schema.set_rate(s7::Rate::from_hz(256));
        if (!s7::Validator::validate(schema).ok()) refused = true;
        else {
            s7::NodeRuntime runtime(s7::Compiler::compile(schema));
            runtime.set_model_time_rate(s7::Rate::from_hz(256));
            runtime.step();
        }
    } catch (const std::exception&) {
        refused = true;
    }
    require(refused, "SP12 a wavelet above Nyquist is refused");
    std::cout << "SP12 exact Morlet/Fourier coefficients; supports 247/63/128, peaks " << w8[763] << ", " << w32[671]
              << "; 12-cycle edit, never-valid 1 Hz and refused 200 Hz cases\n";
    return 0;
}
} // namespace

int main(int argc, char** argv)
try {
    s7::register_builtin_elements(s7::ElementRegistry::instance());
    if (argc > 1 && std::string(argv[1]) == "SP12") return sp12(later_lab("SP12"));
    sp02(later_lab("SP02"));
    sp04(later_lab("SP04"));
    sp13(later_lab("SP13"));
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
