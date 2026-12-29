// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "simulation_cli.hpp"

#include <s7/builtin_element_registry.hpp>
#include <s7/compiler.hpp>
#include <s7/json_parse.hpp>
#include <s7/observe.hpp>
#include <s7/schema_library.hpp>
#include <s7/signal_values.hpp>
#include <s7/sweep_results.hpp>
#include <s7/sweep_plan.hpp>
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid_io.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_set>
#include <unordered_map>
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

namespace {
namespace json = boost::json;

struct Probe {
    std::string name;
    s7::ProbePoint point;
};

struct Parameter {
    std::string address;
    std::string element;
    std::string name;
    json::array values;
    std::string label{};
};

struct Options {
    std::filesystem::path schema;
    std::filesystem::path sweepFile;
    std::size_t steps{};
    bool diagramSweep = false;
    bool snapTimings = false;
    std::optional<double> dt;
    std::optional<double> duration;
    std::vector<s7::Rate> rates;
    std::vector<std::string> libraries;
    std::vector<Probe> probes;
    std::vector<Parameter> parameters;
    std::vector<s7::SweepInstrument> instruments;
};

std::pair<std::string_view, std::string_view> split(std::string_view text, char separator, std::string_view syntax)
{
    const auto pos = separator == ':' ? text.rfind(separator) : text.find(separator);
    if (pos == std::string_view::npos || pos == 0 || pos + 1 == text.size())
        throw std::invalid_argument("Expected " + std::string(syntax) + ", got '" + std::string(text) + "'.");
    return {text.substr(0, pos), text.substr(pos + 1)};
}

template<class T>
T number(std::string_view text, std::string_view option)
{
    T value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size())
        throw std::invalid_argument(std::string(option) + " needs a number, got '" + std::string(text) + "'.");
    return value;
}

Options parse_options(std::span<char* const> arguments)
{
    Options options;
    std::unordered_set<std::string> addresses;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::string_view option = arguments[i];
        if (option == "--diagram-sweep") {
            options.diagramSweep = true;
            continue;
        }
        if (option == "--snap-timings") {
            options.snapTimings = true;
            continue;
        }
        if (option != "--schema" && option != "--steps" && option != "--duration" && option != "--dt" &&
            option != "--rates" && option != "--library" &&
            option != "--probe" && option != "--set" && option != "--sweep" && option != "--sweep-file")
            throw std::invalid_argument("Unknown argument '" + std::string(option) + "'.");
        if (++i == arguments.size()) throw std::invalid_argument("Missing value after " + std::string(option) + ".");
        const std::string_view value = arguments[i];
        if (option == "--schema") options.schema = value;
        else if (option == "--sweep-file") options.sweepFile = value;
        else if (option == "--steps") {
            options.steps = number<std::size_t>(value, option);
            if (options.steps == 0) throw std::invalid_argument("--steps must be positive.");
        } else if (option == "--duration") {
            options.duration = number<double>(value, option);
            if (!std::isfinite(*options.duration) || *options.duration <= 0)
                throw std::invalid_argument("--duration must be finite and positive.");
        } else if (option == "--rates") {
            if (!options.rates.empty()) throw std::invalid_argument("Pass --rates once.");
            options.rates = s7::sweep_rates(s7::parse_json(value));
        }
        else if (option == "--dt") options.dt = number<double>(value, option);
        else if (option == "--library") options.libraries.emplace_back(value);
        else if (option == "--probe") {
            const auto [element, port] = split(value, ':', "ELEMENT:PORT");
            options.probes.push_back({std::string(value), {std::string(element), number<std::size_t>(port, option)}});
        } else {
            const auto [address, text] = split(value, '=', "ELEMENT:PARAM=JSON");
            const auto [element, parameter] = split(address, ':', "ELEMENT:PARAM");
            if (!addresses.emplace(address).second)
                throw std::invalid_argument("Repeated parameter override '" + std::string(address) + "'.");
            boost::system::error_code error;
            auto parsed = s7::parse_json(text, error);
            if (error) throw std::invalid_argument("Invalid JSON for '" + std::string(address) + "': " + error.message());
            json::array values;
            if (option == "--sweep") {
                if (!parsed.is_array() || parsed.as_array().empty())
                    throw std::invalid_argument("Sweep '" + std::string(address) + "' needs a nonempty JSON array.");
                values = std::move(parsed.as_array());
            } else {
                values.push_back(std::move(parsed));
            }
            options.parameters.push_back({std::string(address), std::string(element), std::string(parameter), std::move(values)});
        }
    }
    if (options.schema.empty() || (options.steps > 0) == options.duration.has_value())
        throw std::invalid_argument("Pass --schema and exactly one of --steps or --duration.");
    if (options.diagramSweep && !options.parameters.empty())
        throw std::invalid_argument("Pass either --diagram-sweep or command-line overrides.");
    if (options.dt && !options.rates.empty()) throw std::invalid_argument("--dt conflicts with --rates.");
    if (options.dt) static_cast<void>(s7::Rate::from_seconds(*options.dt));
    return options;
}

json::object read_document(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open '" + path.string() + "'.");
    std::ostringstream text;
    text << input.rdbuf();
    boost::system::error_code error;
    auto document = s7::parse_json(text.str(), error);
    if (error || !document.is_object())
        throw std::invalid_argument("Expected a JSON object in '" + path.string() + "'. " + error.message());
    return std::move(document.as_object());
}

void load_diagram_sweep(Options& options, const json::object& document)
{
    if (!options.diagramSweep) return;
    const auto* config = document.if_contains("studio_run");
    if (config && !config->is_object()) throw std::invalid_argument("Invalid diagram Run Configuration.");
    const auto* axes = config ? config->as_object().if_contains("sweep") : nullptr;
    if (const auto* rates = config ? config->as_object().if_contains("sweep_rates") : nullptr) {
        if (!options.rates.empty() || options.dt)
            throw std::invalid_argument("The saved sampling-rate axis conflicts with --rates or --dt.");
        options.rates = s7::sweep_rates(*rates);
    }
    if ((!axes || axes->as_array().empty()) && options.rates.empty())
        throw std::invalid_argument("Mark at least one diagram parameter or sampling rate to sweep.");
    if (!axes) return;
    std::unordered_set<std::string> addresses;
    for (const auto& entry : axes->as_array()) {
        auto axis = s7::SweepAxis::from_json(entry);
        auto address = axis.address();
        if (!addresses.emplace(address).second)
            throw std::invalid_argument("Repeated parameter override '" + address + "'.");
        try {
            auto values = axis.values();
            const auto* label = entry.as_object().if_contains("label");
            options.parameters.push_back({std::move(address), std::move(axis.element), std::move(axis.parameter), std::move(values),
                                          label ? std::string(label->as_string()) : std::string{}});
        } catch (const std::exception& error) {
            throw std::invalid_argument(address + ": " + error.what());
        }
    }
}

void load_probes(Options& options, const json::object& document)
{
    if (!options.probes.empty()) return;
    if (const auto* probes = document.if_contains("probes")) {
        for (const auto& value : probes->as_array()) {
            const auto& probe = value.as_object();
            const auto& name = probe.at("name").as_string();
            const auto& element = probe.at("element").as_string();
            if (name.empty() || element.empty()) throw std::invalid_argument("Saved probes need a name and an element ID.");
            options.probes.push_back({std::string(name), {std::string(element), probe.at("port").to_number<std::size_t>()}});
        }
    }
}

void load_instruments(Options& options, const json::object& document)
{
    const auto* diagram = document.if_contains("diagram");
    if (!diagram || !diagram->is_object()) return;
    const auto& layout = diagram->as_object();
    const auto* nodes = layout.if_contains("nodes");
    const auto* wires = layout.if_contains("wires");
    if (!nodes || !wires) return;
    std::unordered_map<std::string_view, const json::object*> by_id, by_target;
    for (const auto& item : wires->as_array()) {
        const auto& wire = item.as_object();
        by_id.emplace(wire.at("id").as_string(), &wire);
        const auto& target = wire.at("to").as_object().at("port").as_array();
        if (target.at(1).as_string() == "in" && target.at(2).to_number<std::size_t>() == 0)
            by_target.emplace(target.at(0).as_string(), &wire);
    }
    const auto* saved = document.if_contains("probes");
    for (const auto& item : nodes->as_array()) {
        const auto& node = item.as_object();
        const auto* type = node.if_contains("type");
        if (!type || !type->is_string() || type->as_string() != "SignalStatistics") continue;
        const auto id = std::string(node.at("id").as_string());
        const auto target = by_target.find(id);
        if (target == by_target.end()) continue; // disconnected observer
        const auto* from = &target->second->at("from").as_object();
        std::unordered_set<std::string_view> visited;
        while (const auto* junction = from->if_contains("wire")) {
            const auto wire = std::string_view(junction->as_string());
            if (!visited.emplace(wire).second || !by_id.contains(wire))
                throw std::invalid_argument("Invalid observation wire for instrument '" + id + "'.");
            from = &by_id.at(wire)->at("from").as_object();
        }
        const auto& port = from->at("port").as_array();
        if (port.at(1).as_string() != "out")
            throw std::invalid_argument("Instrument '" + id + "' needs a driving output.");
        const s7::ProbePoint point{std::string(port.at(0).as_string()), port.at(2).to_number<std::size_t>()};
        const auto found = std::ranges::find_if(options.probes, [&](const auto& probe) {
            return probe.point.element_id == point.element_id && probe.point.port == point.port;
        });
        const auto index = static_cast<std::size_t>(found - options.probes.begin());
        if (found == options.probes.end()) options.probes.push_back({id + "/signal0", point});
        const auto* config = node.if_contains("params");
        const auto window = config ? s7::MeasurementWindow::from_json(config->as_object()) : s7::MeasurementWindow{};
        std::string unit;
        if (saved) for (const auto& probe : saved->as_array()) {
            const auto& definition = probe.as_object();
            const auto* label = definition.if_contains("unit");
            if (label && definition.at("element").as_string() == point.element_id &&
                definition.at("port").to_number<std::size_t>() == point.port) {
                unit = std::string(label->as_string());
                break;
            }
        }
        const auto* label = node.if_contains("title");
        options.instruments.push_back({id, label ? std::string(label->as_string()) : id, std::move(unit), index, window});
    }
}

json::object& find_element(json::object& schema, std::string_view path)
{
    auto& elements = schema.at("elements").as_array();
    const auto slash = path.find('/');
    const auto id = path.substr(0, slash);
    const auto found = std::ranges::find_if(elements, [id](const auto& value) {
        return value.as_object().at("id").as_string() == id;
    });
    if (found == elements.end()) throw std::invalid_argument("Unknown element '" + std::string(path) + "'.");
    auto& element = found->as_object();
    if (slash == std::string_view::npos) return element;
    auto* nested = element.if_contains("schema");
    if (!nested || !nested->is_object())
        throw std::invalid_argument("Override '" + std::string(path) + "' needs an embedded schema at '" + std::string(id) + "'.");
    return find_element(nested->as_object(), path.substr(slash + 1));
}

void set_parameter(json::object& schema, const Parameter& parameter, const json::value& value)
{
    auto& element = find_element(schema, parameter.element);
    if (const auto* nested = element.if_contains("schema"); nested && nested->is_object()) {
        s7::ElementMetadata metadata;
        s7::describe_schema_ports(metadata, nested->as_object());
        if (std::ranges::none_of(metadata.parameters, [&](const auto& entry) { return entry.name == parameter.name; }))
            throw std::invalid_argument("No fixed input '" + parameter.name + "' on '" + parameter.element + "'.");
    }
    if (!element.contains("params")) element["params"] = json::object{};
    element.at("params").as_object()[parameter.name] = value;
}

std::string csv_field(std::string_view text)
{
    if (text.find_first_of(",\"\r\n") == std::string_view::npos) return std::string(text);
    std::string result = "\"";
    for (const char c : text) {
        result += c;
        if (c == '"') result += c;
    }
    return result + '"';
}

template<class T>
void write_scalar(T value)
{
    char buffer[96];
    const auto result = [&] {
        if constexpr (std::is_same_v<T, s7::float16_t> || std::is_floating_point_v<T>) {
            // Every F16/F32 value is exactly representable by double.
            return std::to_chars(buffer, buffer + sizeof buffer, static_cast<double>(value));
        } else {
            return std::to_chars(buffer, buffer + sizeof buffer, value);
        }
    }();
    if (result.ec != std::errc{}) throw std::runtime_error("Cannot format CSV sample.");
    std::cout.write(buffer, result.ptr - buffer);
}

void write_scalar(s7::float128_t value)
{
    std::cout << s7::format_binary128(value);
}

void write_probe(const s7::CompiledProbes& probes, std::size_t index)
{
    s7::visit_signal_type(probes.point(index).type, [&]<s7::SignalType Type> {
        constexpr auto info = s7::signal_type_info(Type);
        s7::signal_storage_t<Type> value{};
        probes.read(index, &value);
        if constexpr (info.kind == s7::SignalKind::ComplexFloat) {
            write_scalar(value.real());
            std::cout.put(',');
            write_scalar(value.imag());
        } else if constexpr (info.is_complex()) {
            write_scalar(value.re);
            std::cout.put(',');
            write_scalar(value.im);
        } else {
            write_scalar(value);
        }
    });
}

void write_header(const Options& options, const std::vector<s7::SignalType>& types)
{
    std::vector<std::string> columns{"run", "step", "time_s"};
    if (!options.rates.empty())
        columns.insert(columns.end(), {"sampling_rate_hz", "rate_num", "rate_den"});
    if (options.duration || !options.rates.empty()) columns.push_back("expected_steps");
    for (const auto& parameter : options.parameters) columns.push_back("param:" + parameter.address);
    for (std::size_t i = 0; i < types.size(); ++i) {
        const auto& name = options.probes[i].name;
        if (s7::is_complex_signal_type(types[i])) {
            columns.push_back(name + ".real");
            columns.push_back(name + ".imag");
        } else {
            columns.push_back(name);
        }
    }
    std::unordered_set<std::string> seen;
    for (const auto& column : columns)
        if (!seen.insert(column).second) throw std::invalid_argument("Duplicate CSV column '" + column + "'.");
    for (std::size_t i = 0; i < columns.size(); ++i) {
        if (i != 0) std::cout.put(',');
        std::cout << csv_field(columns[i]);
    }
    std::cout.put('\n');
}

// Each writer owns its staging directory, including when two writers target
// the same name. Only a completely written sweep is published.
class SweepOutput {
public:
    explicit SweepOutput(const std::filesystem::path& destination) : destination_(destination) {
        directory_ = destination.parent_path() / (".s7sweep-" + boost::uuids::to_string(boost::uuids::random_generator{}()));
        if (!std::filesystem::create_directory(directory_)) throw std::runtime_error("Cannot stage sweep results.");
        stream.open(directory_ / "results", std::ios::binary);
    }
    ~SweepOutput() {
        if (stream.is_open()) stream.close();
        std::error_code ignored;
        std::filesystem::remove(directory_ / "results", ignored);
        std::filesystem::remove(directory_, ignored);
    }
    void commit() {
        stream.close();
        if (!stream) throw std::runtime_error("Cannot close sweep results.");
        std::filesystem::rename(directory_ / "results", destination_);
    }
    std::ofstream stream;
private:
    std::filesystem::path destination_, directory_;
};

void simulate(const Options& options, const json::object& source, const s7::ElementRegistry& registry,
              std::ostream* sweep, bool live = false)
{
    std::vector<s7::ProbePoint> points;
    for (const auto& probe : options.probes) points.push_back(probe.point);
    constexpr std::size_t max_runs = 65'536;
    std::size_t combinations = 1;
    for (const auto& parameter : options.parameters) {
        if (combinations > max_runs / parameter.values.size())
            throw std::invalid_argument("Sweep contains too many combinations.");
        combinations *= parameter.values.size();
    }
    const bool rate_axis = !options.rates.empty();
    const auto rate_count = rate_axis ? options.rates.size() : 1;
    if (combinations > max_runs / rate_count)
        throw std::invalid_argument("Sweep contains too many combinations.");
    const auto runs = rate_count * combinations;
    const bool variable_format = options.duration.has_value() || rate_axis;
    const auto visit_run = [&](std::size_t run, const auto& execute) {
        json::array settings(options.parameters.size());
        const auto selected = rate_axis ? std::optional(options.rates[run / combinations]) : std::nullopt;
        try {
            auto schema = source;
            auto combination = run % combinations;
            for (std::size_t i = options.parameters.size(); i-- > 0;) {
                const auto& parameter = options.parameters[i];
                const auto& value = parameter.values[combination % parameter.values.size()];
                combination /= parameter.values.size();
                settings[i] = value;
                set_parameter(schema, parameter, value);
            }
            const auto graph = selected ? s7::SchemaLibraryLoader::build_schema(schema, *selected, registry)
                                        : s7::SchemaLibraryLoader::build_schema(schema, registry);
            std::vector<s7::TimingAdjustment> adjustments;
            s7::NodeRuntime runtime(options.snapTimings ? s7::Compiler::compile_with_timing_adjustments(graph, adjustments)
                                                       : s7::Compiler::compile(graph));
            const auto rate = graph.declared_rate().or_else([&] { return runtime.graph_rate(); });
            if (!rate) throw std::invalid_argument("Model time is ambiguous. Set dt or choose a sampling rate.");
            const auto count = options.duration ? rate->complete_steps(*options.duration) : options.steps;
            if (count == 0)
                throw std::invalid_argument("The requested duration yields zero complete steps at " +
                    rate->to_string() + ". The minimum duration is " + json::serialize(1.0/rate->to_hz()) + " s.");
            if (count > std::numeric_limits<std::size_t>::max())
                throw std::overflow_error("Sweep duration exceeds the supported step count.");
            static_cast<void>(rate->step_time_ns(count));
            runtime.set_model_time_rate(rate);
            const auto probes = s7::ObservationService(runtime).compile(points);
            execute(runtime, *rate, static_cast<std::size_t>(count), graph.name(), probes, settings, adjustments);
        } catch (const std::exception& error) {
            std::string message = "run " + std::to_string(run + 1) + ": " + error.what();
            if (selected) message += " rate=" + selected->to_string();
            for (std::size_t i = 0; i < settings.size(); ++i)
                message += " " + options.parameters[i].address + "=" + json::serialize(settings[i]);
            throw std::runtime_error(std::move(message));
        }
    };

    std::size_t maximum_steps = options.steps;
    std::vector<s7::SignalType> expected_types;
    if (variable_format) {
        // Validate every rate/parameter tuple before starting an experiment.
        // Rebuild for execution so large sweeps need only one graph in memory.
        for (std::size_t run = 0; run < runs; ++run) visit_run(run,
            [&](const auto&, s7::Rate, std::size_t count, const auto&, const auto& probes, const auto&, const auto&) {
                maximum_steps = std::max(maximum_steps, count);
                std::vector<s7::SignalType> types;
                for (std::size_t i = 0; i < probes.size(); ++i) types.push_back(probes.point(i).type);
                if (run == 0) expected_types = std::move(types);
                else if (types != expected_types) throw std::invalid_argument("Probe types changed between sweep runs.");
            });
    }
    std::vector<s7::SignalType> column_types;
    for (std::size_t run = 0; run < runs; ++run) {
        visit_run(run, [&](auto& runtime, s7::Rate rate, std::size_t steps, const auto& name,
                           const auto& probes, json::array settings, const std::vector<s7::TimingAdjustment>& adjustments) {
            std::vector<s7::SignalType> types;
            for (std::size_t i = 0; i < probes.size(); ++i)
                types.push_back(probes.point(i).type);
            if (run == 0) {
                if (sweep) {
                    s7::SweepHeader header{.model = name, .steps = maximum_steps, .runs = runs,
                        .duration_seconds = options.duration, .rate_axis = rate_axis};
                    if (rate_axis) {
                        header.parameters.push_back("sampling_rate_hz");
                        header.parameter_labels.push_back("Sampling rate (Hz)");
                    }
                    for (const auto& parameter : options.parameters) header.parameters.push_back(parameter.address);
                    if (rate_axis || std::ranges::any_of(options.parameters, [](const auto& parameter) { return !parameter.label.empty(); }))
                        for (const auto& parameter : options.parameters) header.parameter_labels.push_back(parameter.label);
                    for (std::size_t i = 0; i < types.size(); ++i)
                        header.probes.push_back({options.probes[i].name, points[i], types[i]});
                    header.instruments = options.instruments;
                    s7::write_sweep_header(*sweep, header);
                } else {
                    write_header(options, types);
                }
                column_types = types;
            } else if (types != column_types) {
                throw std::invalid_argument("Probe types changed between sweep runs.");
            }
            std::string settings_csv;
            std::vector<std::string> warnings;
            warnings.reserve(adjustments.size());
            for (const auto& adjustment : adjustments) {
                const auto seconds = static_cast<long double>(adjustment.samples) * adjustment.rate.denominator /
                                     adjustment.rate.numerator;
                const auto& warning = warnings.emplace_back(std::format(
                    "Element '{}' at {} adjusted '{}' from {} s to {} s ({} sample{}).",
                    adjustment.element, adjustment.rate.to_string(), adjustment.parameter,
                    adjustment.requested_seconds, static_cast<double>(seconds), adjustment.samples,
                    adjustment.samples == 1 ? "" : "s"));
                if (!live) std::cerr << "Warning: run " << run + 1 << ": " << warning << '\n';
            }
            if (sweep) {
                if (rate_axis) settings.emplace(settings.begin(), rate.to_hz());
                if (variable_format) s7::write_sweep_run(*sweep, rate, settings, steps, warnings);
                else s7::write_sweep_run(*sweep, rate, settings, warnings);
            } else {
                if (rate_axis) {
                    settings_csv = ',' + json::serialize(json::value(rate.to_hz())) + ',' +
                        std::to_string(rate.numerator) + ',' + std::to_string(rate.denominator);
                }
                if (variable_format) settings_csv += ',' + std::to_string(steps);
                for (const auto& setting : settings) settings_csv += ',' + csv_field(json::serialize(setting));
            }
            std::vector<s7::SignalStatistics> statistics(sweep ? options.instruments.size() : 0);
            auto nextFlush = std::chrono::steady_clock::now();
            for (std::size_t step = 0; step < steps; ++step) {
                try {
                    runtime.step();
                } catch (const std::exception& error) {
                    throw std::runtime_error("step " + std::to_string(step + 1) + ": " + error.what());
                }
                if (sweep) {
                    const auto time = probes.model_time_seconds();
                    if (time) for (std::size_t i = 0; i < statistics.size(); ++i) {
                        const auto& instrument = options.instruments[i];
                        if (!instrument.window.contains(*time)) continue;
                        s7::ObservationSample sample;
                        sample.type = types[instrument.probe];
                        if (sample.is_complex()) continue;
                        probes.read(instrument.probe, sample.storage.data());
                        statistics[i].sample(sample.to_display_double());
                    }
                    s7::write_sweep_sample(*sweep, probes);
                    if (live && step % 64 == 0) {
                        const auto now = std::chrono::steady_clock::now();
                        if (now >= nextFlush) {
                            sweep->flush();
                            nextFlush = now + std::chrono::milliseconds(125);
                        }
                    }
                    continue;
                }
                std::cout << run + 1 << ',' << probes.step() << ',';
                write_scalar(probes.model_time_seconds().value());
                std::cout << settings_csv;
                for (std::size_t i = 0; i < probes.size(); ++i) {
                    std::cout.put(',');
                    write_probe(probes, i);
                }
                std::cout.put('\n');
            }
            if (!statistics.empty()) {
                std::vector<s7::StatisticsReading> readings;
                for (std::size_t i = 0; i < statistics.size(); ++i) {
                    const auto& instrument = options.instruments[i];
                    const auto time = probes.model_time_seconds();
                    if (s7::is_complex_signal_type(types[instrument.probe]))
                        readings.push_back({0, {}, {}, {}, "Signal Statistics requires a real scalar"});
                    else if (instrument.window.stop && (!time || *time < *instrument.window.stop))
                        readings.push_back({0, {}, {}, {}, "Run ended before the measurement window closed"});
                    else readings.push_back(statistics[i].reading());
                }
                s7::write_sweep_measurements(*sweep, readings);
            }
            if (sweep && variable_format) s7::write_sweep_completion(*sweep, steps);
            if (live) sweep->flush();
        });
    }
}
} // namespace

int run_simulation_cli(std::span<char* const> arguments)
{
    if (arguments.size() == 1 && std::string_view(arguments.front()) == "--help") {
        std::cout << "Usage: s7runtime simulate --schema FILE (--steps N | --duration SECONDS) [--dt SECONDS | --rates JSON]\n"
                     "       [--probe ELEMENT:PORT]... [--library FILE]... [--sweep-file FILE] [--snap-timings]\n"
                     "       [--diagram-sweep] or\n"
                     "       [--set ELEMENT:PARAM=JSON]... [--sweep ELEMENT:PARAM=JSON_ARRAY]...\n"
                     "Write CSV to stdout or a compact .s7sweep file with --sweep-file. Uses saved probes unless --probe is supplied.\n"
                     "Pass --sweep-file - to stream compact results to stdout as the simulation runs.\n"
                     "Sweeps run all combinations with fresh state. Sampling rate is the outer axis.\n"
                     "--rates takes a JSON list or a range with start, stop and step or factor.\n"
                     "Quote exact rational rates, e.g. --rates '[10,20,\"30000/1001\"]'.\n"
                     "--snap-timings aligns off-grid element times to the nearest valid sample, with a warning for each change.\n";
        return 0;
    }
    try {
        auto options = parse_options(arguments);
        auto document = read_document(options.schema);
        load_probes(options, document);
        if (!options.sweepFile.empty() || options.diagramSweep) load_instruments(options, document);
        if (options.probes.empty()) throw std::invalid_argument("Add a probe or a connected instrument.");
        load_diagram_sweep(options, document);
        auto schema = s7::schema_document_payload(std::move(document));
        if (options.dt) schema["dt"] = *options.dt;
        auto& registry = s7::ElementRegistry::instance();
        s7::register_builtin_elements(registry);
        for (const auto& path : options.libraries) s7::SchemaLibraryLoader::register_library_file(path, registry);
        if (!options.rates.empty()) {
            if (const auto* dt = schema.if_contains("dt"); dt && dt->is_number()) {
                const auto design_dt = dt->to_number<double>();
                json::value annotated(std::move(schema));
                s7::record_design_rates(annotated, design_dt, registry);
                schema = std::move(annotated.as_object());
            }
        }
        if (options.sweepFile.empty()) {
            std::cout.exceptions(std::ios::failbit | std::ios::badbit);
            simulate(options, schema, registry, nullptr);
            std::cout.flush();
        } else if (options.sweepFile == "-") {
#if defined(_WIN32)
            if (::_setmode(::_fileno(stdout), _O_BINARY) == -1)
                throw std::runtime_error("Cannot switch stdout to binary mode.");
#endif
            std::cout.exceptions(std::ios::failbit | std::ios::badbit);
            simulate(options, schema, registry, &std::cout, true);
        } else {
            const auto output = std::filesystem::weakly_canonical(options.sweepFile);
            if (output == std::filesystem::weakly_canonical(options.schema) ||
                std::ranges::any_of(options.libraries, [&](const auto& library) {
                    return output == std::filesystem::weakly_canonical(library);
                })) throw std::invalid_argument("Sweep output would overwrite an input file.");
            SweepOutput file(options.sweepFile);
            if (!file.stream) throw std::runtime_error("Cannot create sweep output.");
            simulate(options, schema, registry, &file.stream);
            file.commit();
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "s7runtime simulate: " << error.what() << '\n';
        return 1;
    }
}
