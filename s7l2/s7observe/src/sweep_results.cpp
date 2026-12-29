// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <s7/sweep_results.hpp>
#include <s7/json_parse.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <istream>
#include <ostream>
#include <unordered_set>

namespace s7 {
namespace {
namespace json = boost::json;
constexpr std::string_view magic = "S7SWP01\n";
constexpr std::string_view variable_magic = "S7SWP02\n";
constexpr std::size_t max_metadata = 1 << 20;
constexpr std::size_t max_total_metadata = 16 << 20;
constexpr std::size_t max_loaded_samples = 128 << 20;
constexpr std::size_t max_runs = 65536;

void write(std::ostream& output, const char* data, std::size_t count)
{
    if (!output.write(data, static_cast<std::streamsize>(count)))
        throw std::runtime_error("Cannot write sweep results.");
}

struct Input {
    std::istream& stream;
    std::optional<std::uint64_t> remaining;
    bool read(char* data, std::size_t count) {
        if (remaining && count > *remaining) return false;
        if (count == 0) return true;
        if (!stream.read(data, static_cast<std::streamsize>(count)))
            throw std::runtime_error("Truncated sweep results.");
        if (remaining) *remaining -= count;
        return true;
    }
};

void write_metadata(std::ostream& output, const json::object& metadata)
{
    const auto bytes = json::serialize(metadata);
    if (bytes.size() > max_metadata) throw std::invalid_argument("Sweep metadata exceeds 1 MiB.");
    const auto n = static_cast<std::uint32_t>(bytes.size());
    const std::uint8_t size[]{static_cast<std::uint8_t>(n), static_cast<std::uint8_t>(n >> 8),
                              static_cast<std::uint8_t>(n >> 16), static_cast<std::uint8_t>(n >> 24)};
    write(output, reinterpret_cast<const char*>(size), sizeof size);
    write(output, bytes.data(), bytes.size());
}

std::optional<json::object> read_metadata(Input& input, std::size_t& remaining)
{
    std::uint8_t size[4]{};
    if (!input.read(reinterpret_cast<char*>(size), sizeof size)) return std::nullopt;
    const auto n = std::uint32_t(size[0]) | (std::uint32_t(size[1]) << 8) |
                   (std::uint32_t(size[2]) << 16) | (std::uint32_t(size[3]) << 24);
    if (n > max_metadata) throw std::invalid_argument("Sweep metadata exceeds 1 MiB.");
    if (n > remaining) throw std::invalid_argument("Sweep metadata exceeds the 16 MiB display limit.");
    remaining -= n;
    std::string bytes(n, '\0');
    if (!input.read(bytes.data(), n)) return std::nullopt;
    auto metadata = parse_json(bytes);
    return std::move(metadata.as_object());
}

void validate_header(const SweepHeader& header)
{
    if (header.steps == 0 || header.runs == 0 || header.runs > max_runs || header.probes.empty())
        throw std::invalid_argument("Invalid sweep dimensions (maximum 65,536 runs).");
    const auto unique_name = [](auto& seen, const auto& name) {
        if (name.empty() || !seen.insert(name).second)
            throw std::invalid_argument("Empty or duplicate sweep name: '" + name + "'.");
    };
    if (!header.parameter_labels.empty() && header.parameter_labels.size() != header.parameters.size())
        throw std::invalid_argument("Incorrect sweep parameter label count.");
    if (header.duration_seconds && (!std::isfinite(*header.duration_seconds) || *header.duration_seconds <= 0))
        throw std::invalid_argument("Sweep duration must be finite and positive.");
    if (header.rate_axis && (header.parameters.empty() || header.parameters.front() != "sampling_rate_hz"))
        throw std::invalid_argument("Missing sampling-rate axis.");
    std::unordered_set<std::string> names;
    for (const auto& name : header.parameters) unique_name(names, name);
    names.clear();
    for (const auto& probe : header.probes) unique_name(names, probe.name);
    names.clear();
    for (const auto& instrument : header.instruments) {
        unique_name(names, instrument.id);
        if (instrument.probe >= header.probes.size())
            throw std::invalid_argument("Instrument probe is out of range.");
    }
}

// The scalar encoding matches native storage on little-endian hosts, with
// component-wise byte reversal on big-endian hosts.
void convert_byte_order(std::byte* value, SignalType type)
{
    if constexpr (std::endian::native == std::endian::big) {
        const auto info = signal_type_info(type);
        const auto width = info.is_complex() ? info.storage_bytes / 2 : info.storage_bytes;
        for (std::size_t offset = 0; offset < info.storage_bytes; offset += width)
            std::reverse(value + offset, value + offset + width);
    }
}
} // namespace

void write_sweep_header(std::ostream& output, const SweepHeader& header)
{
    validate_header(header);
    json::array parameters, probes;
    for (const auto& name : header.parameters) parameters.emplace_back(name);
    for (const auto& probe : header.probes) {
        probes.push_back(json::object{{"name", probe.name}, {"element", probe.point.element_id},
                                     {"port", probe.point.port}, {"type", signal_type_name(probe.type)}});
    }
    const auto prefix = header.variable_length_format() ? variable_magic : magic;
    write(output, prefix.data(), prefix.size());
    json::object metadata{{"model", header.model}, {"steps", header.steps}, {"runs", header.runs},
                          {"parameters", std::move(parameters)}, {"probes", std::move(probes)}};
    if (header.duration_seconds) metadata["duration_seconds"] = *header.duration_seconds;
    if (header.rate_axis) metadata["rate_axis"] = true;
    if (!header.parameter_labels.empty()) {
        json::array labels;
        for (const auto& label : header.parameter_labels) labels.emplace_back(label);
        metadata["parameter_labels"] = std::move(labels);
    }
    if (!header.instruments.empty()) {
        json::array instruments;
        for (const auto& instrument : header.instruments)
            instruments.emplace_back(json::object{{"id", instrument.id}, {"label", instrument.label}, {"unit", instrument.unit},
                {"probe", instrument.probe}, {"window", instrument.window.to_json()}});
        metadata["signal_statistics"] = std::move(instruments);
    }
    write_metadata(output, metadata);
}

namespace {
void write_run_metadata(std::ostream& output, json::object metadata, std::span<const std::string> timing_warnings)
{
    if (!timing_warnings.empty()) {
        auto& warnings = metadata["timing_warnings"].emplace_array();
        warnings.reserve(timing_warnings.size());
        for (const auto& warning : timing_warnings) warnings.emplace_back(warning);
    }
    write_metadata(output, metadata);
}
}

void write_sweep_run(std::ostream& output, Rate rate, const json::array& settings,
                     std::span<const std::string> timing_warnings)
{
    write_run_metadata(output, {{"rate_num", rate.numerator}, {"rate_den", rate.denominator}, {"settings", settings}},
                       timing_warnings);
}

void write_sweep_run(std::ostream& output, Rate rate, const json::array& settings, std::size_t expected_steps,
                     std::span<const std::string> timing_warnings)
{
    write_run_metadata(output, {{"rate_num", rate.numerator}, {"rate_den", rate.denominator}, {"settings", settings},
                                {"expected_steps", expected_steps}}, timing_warnings);
}

void write_sweep_completion(std::ostream& output, std::size_t actual_steps)
{
    write_metadata(output, {{"actual_steps", actual_steps}, {"complete", true}});
}

void write_sweep_measurements(std::ostream& output, const std::vector<StatisticsReading>& readings)
{
    json::array values;
    for (const auto& reading : readings) values.emplace_back(reading.to_json());
    write_metadata(output, {{"readings", std::move(values)}});
}

void write_sweep_sample(std::ostream& output, const CompiledProbes& probes)
{
    std::array<std::byte, 32> sample{};
    for (std::size_t i = 0; i < probes.size(); ++i) {
        const auto type = probes.point(i).type;
        probes.read(i, sample.data());
        convert_byte_order(sample.data(), type);
        write(output, reinterpret_cast<const char*>(sample.data()), signal_type_info(type).storage_bytes);
    }
}

SweepResults SweepResults::read(std::istream& input, const std::function<bool()>& canceled)
{
    return std::move(read_impl(input, std::nullopt, canceled).value());
}

std::optional<SweepResults> SweepResults::read_prefix(std::istream& input, std::uint64_t available,
                                                      const std::function<bool()>& canceled)
{
    return read_impl(input, available, canceled);
}

std::optional<SweepResults> SweepResults::read_impl(std::istream& stream, std::optional<std::uint64_t> available,
                                                    const std::function<bool()>& canceled)
{
    Input input{stream, available};
    std::array<char, magic.size()> prefix{};
    if (!input.read(prefix.data(), prefix.size())) return std::nullopt;
    const std::string_view version(prefix.data(), prefix.size());
    if (version != magic && version != variable_magic)
        throw std::invalid_argument("Unsupported sweep results format.");
    auto metadata_budget = max_total_metadata;
    const auto decoded = read_metadata(input, metadata_budget);
    if (!decoded) return std::nullopt;
    const auto& metadata = *decoded;
    SweepResults result;
    auto& header = result.header_;
    header.model = std::string(metadata.at("model").as_string());
    header.steps = metadata.at("steps").to_number<std::size_t>();
    header.runs = metadata.at("runs").to_number<std::size_t>();
    if (version == variable_magic) {
        if (const auto* duration = metadata.if_contains("duration_seconds"))
            header.duration_seconds = duration->to_number<double>();
        if (const auto* rate_axis = metadata.if_contains("rate_axis"))
            header.rate_axis = rate_axis->as_bool();
        if (!header.variable_length_format()) throw std::invalid_argument("Missing sweep horizon or rate axis.");
    }
    for (const auto& name : metadata.at("parameters").as_array()) header.parameters.emplace_back(name.as_string());
    if (const auto* labels = metadata.if_contains("parameter_labels"))
        for (const auto& label : labels->as_array()) header.parameter_labels.emplace_back(label.as_string());
    for (const auto& entry : metadata.at("probes").as_array()) {
        const auto& probe = entry.as_object();
        const auto name = probe.at("type").as_string();
        const auto found = signal_type_from_name(name);
        if (!found) throw std::invalid_argument("Unknown sweep signal type.");
        result.offsets_.push_back(result.stride_);
        result.stride_ += signal_type_info(*found).storage_bytes;
        header.probes.push_back({std::string(probe.at("name").as_string()),
            {std::string(probe.at("element").as_string()), probe.at("port").to_number<std::size_t>()}, *found});
    }
    if (const auto* instruments = metadata.if_contains("signal_statistics")) {
        for (const auto& item : instruments->as_array()) {
            const auto& entry = item.as_object();
            header.instruments.push_back({std::string(entry.at("id").as_string()), std::string(entry.at("label").as_string()),
                std::string(entry.at("unit").as_string()), entry.at("probe").to_number<std::size_t>(),
                MeasurementWindow::from_json(entry.at("window").as_object())});
        }
    }
    validate_header(header);
    if (version == magic && header.steps > max_loaded_samples / result.stride_ / header.runs)
        throw std::invalid_argument("Sweep samples exceed the 128 MiB display limit.");
    auto remaining_samples = max_loaded_samples;
    result.runs_.reserve(header.runs);
    for (std::size_t i = 0; i < header.runs; ++i) {
        if (canceled && canceled()) return SweepResults{};
        auto run = read_metadata(input, metadata_budget);
        if (!run) return result;
        const auto rate = Rate::reduced(run->at("rate_num").to_number<std::uint64_t>(), run->at("rate_den").to_number<std::uint64_t>());
        const auto expected = version == variable_magic ? run->at("expected_steps").to_number<std::size_t>() : header.steps;
        if (!expected || expected > header.steps ||
            (header.duration_seconds && expected != rate.complete_steps(*header.duration_seconds)) ||
            (!header.duration_seconds && expected != header.steps))
            throw std::invalid_argument("Invalid sweep run step count.");
        static_cast<void>(rate.step_time_ns(expected));
        if (expected > remaining_samples / result.stride_)
            throw std::invalid_argument("Sweep samples exceed the 128 MiB display limit.");
        const auto bytes = expected * result.stride_;
        remaining_samples -= bytes;
        auto settings = std::move(run->at("settings").as_array());
        if (settings.size() != header.parameters.size()) throw std::invalid_argument("Incorrect sweep parameter count.");
        const auto length = input.remaining
            ? std::min<std::uint64_t>(bytes, *input.remaining / result.stride_ * result.stride_) : bytes;
        std::vector<std::byte> samples(length);
        input.read(reinterpret_cast<char*>(samples.data()), samples.size());
        result.runs_.push_back({rate, std::move(settings), std::move(samples), {}, expected});
        if (const auto* warnings = run->if_contains("timing_warnings")) {
            auto& destination = result.runs_.back().timing_warnings;
            for (const auto& warning : warnings->as_array()) destination.emplace_back(warning.as_string());
        }
        if (length < bytes) return result;
        if (!header.instruments.empty()) {
            auto readings = read_metadata(input, metadata_budget);
            if (!readings) return result;
            const auto& values = readings->at("readings").as_array();
            if (values.size() != header.instruments.size())
                throw std::invalid_argument("Incorrect sweep measurement count.");
            auto& measurements = result.runs_.back().measurements;
            for (const auto& value : values)
                measurements.push_back(StatisticsReading::from_json(value.as_object()));
        }
        if (version == variable_magic) {
            const auto completion = read_metadata(input, metadata_budget);
            if (!completion) return result;
            if (!completion->at("complete").as_bool() || completion->at("actual_steps").to_number<std::size_t>() != expected)
                throw std::invalid_argument("Incorrect sweep completion record.");
        }
        result.runs_.back().complete = true;
    }
    if (input.remaining ? *input.remaining != 0 : (stream.peek() != std::char_traits<char>::eof() || stream.bad()))
        throw std::invalid_argument("Unexpected data after the last sweep run.");
    return result;
}

double SweepResults::display_value(std::size_t run, std::size_t sample, std::size_t probe, bool imaginary) const
{
    if (sample >= available_steps(run)) throw std::out_of_range("Sweep sample index is out of range.");
    const auto type = header_.probes.at(probe).type;
    ObservationSample value;
    value.type = type;
    std::memcpy(value.storage.data(), runs_.at(run).samples.data() + sample * stride_ + offsets_[probe],
                signal_type_info(type).storage_bytes);
    convert_byte_order(value.storage.data(), type);
    if (!value.is_complex()) {
        if (imaginary) throw std::invalid_argument("A real sweep signal has no imaginary component.");
        return value.to_display_double();
    }
    return visit_signal_type(type, [&value, imaginary]<SignalType Type>() -> double {
        constexpr auto info = signal_type_info(Type);
        if constexpr (info.kind == SignalKind::ComplexFloat) {
            const auto sample = value.as<Type>();
            return static_cast<double>(imaginary ? sample.imag() : sample.real());
        } else if constexpr (info.is_complex()) {
            const auto sample = value.as<Type>();
            return static_cast<double>(imaginary ? sample.im : sample.re);
        } else {
            return 0; // Complex types were selected above.
        }
    });
}

} // namespace s7
