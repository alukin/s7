// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <s7/observe.hpp>
#include <s7/signal_statistics.hpp>

#include <functional>
#include <iosfwd>
#include <span>

namespace s7 {

struct SweepProbe {
    std::string name;
    ProbePoint point;
    SignalType type;
};

struct SweepInstrument {
    std::string id, label, unit;
    std::size_t probe{};
    MeasurementWindow window;
};

struct SweepHeader {
    std::string model;
    std::size_t steps{};
    std::size_t runs{};
    std::vector<std::string> parameters;
    std::vector<SweepProbe> probes;
    std::vector<std::string> parameter_labels{};
    std::vector<SweepInstrument> instruments{};
    std::optional<double> duration_seconds{};
    bool rate_axis = false;

    [[nodiscard]] bool variable_length_format() const { return duration_seconds.has_value() || rate_axis; }
};

struct SweepRun {
    Rate rate;
    boost::json::array settings;
    std::vector<std::byte> samples;
    std::vector<StatisticsReading> measurements{};
    std::size_t expected_steps{};
    bool complete = false;
    std::vector<std::string> timing_warnings{};
};

// `.s7sweep` results use native-width little-endian components. The
// implicit step index starts at 1 in each run; its time is step / run.rate.
// When instruments are declared, one measurement record follows each run.
// V2 records each run's expected count and a completion record with its actual count.
void write_sweep_header(std::ostream& output, const SweepHeader& header);
void write_sweep_run(std::ostream& output, Rate rate, const boost::json::array& settings,
                     std::span<const std::string> timing_warnings = {});
void write_sweep_run(std::ostream& output, Rate rate, const boost::json::array& settings, std::size_t expected_steps,
                     std::span<const std::string> timing_warnings = {});
void write_sweep_completion(std::ostream& output, std::size_t actual_steps);
void write_sweep_measurements(std::ostream& output, const std::vector<StatisticsReading>& readings);
void write_sweep_sample(std::ostream& output, const CompiledProbes& probes);

class SweepResults {
public:
    static SweepResults read(std::istream& input, const std::function<bool()>& canceled = {});
    // Read a bounded snapshot of a stream still being written. Its last run
    // may be partial. Nothing is returned until the full header is present.
    static std::optional<SweepResults> read_prefix(std::istream& input, std::uint64_t available,
                                                  const std::function<bool()>& canceled = {});

    [[nodiscard]] const SweepHeader& header() const { return header_; }
    [[nodiscard]] const std::vector<SweepRun>& runs() const { return runs_; }
    [[nodiscard]] std::size_t available_steps(std::size_t run) const { return runs_.at(run).samples.size() / stride_; }
    // Explicit display conversion, like ObservationSample::to_display_double.
    [[nodiscard]] double display_value(std::size_t run, std::size_t sample, std::size_t probe, bool imaginary = false) const;

private:
    static std::optional<SweepResults> read_impl(std::istream& input, std::optional<std::uint64_t> available,
                                                 const std::function<bool()>& canceled);
    SweepHeader header_;
    std::vector<SweepRun> runs_;
    std::vector<std::size_t> offsets_;
    std::size_t stride_{};
};

} // namespace s7
