// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "s7/net.hpp"

namespace {

using s7::SignalType;
namespace json = boost::json;

void expect(const bool condition, const std::string& what)
{
    if (!condition) {
        throw std::runtime_error("Check failed: " + what);
    }
}

void add(s7::Schema& schema, const std::string& id, const std::string& type, json::object params = {})
{
    const auto* descriptor = s7::ElementRegistry::instance().find(type);
    expect(descriptor != nullptr, "registered: " + type);
    schema.add_element(s7::make_element_spec(id, *descriptor, std::move(params)));
}

constexpr const char* kStream = "8a5e7c3b-1d2f-4a6b-9c8d-7e6f5a4b3c2d";

// Causal memory that throws while *fail is set: it steps after every direct
// element of its domain, so a network boundary has always acted by then.
class FaultingDelay final : public s7::Element {
public:
    explicit FaultingDelay(const bool* fail) : Element("FaultingDelay", true, s7::Feedthrough::None), fail_(fail)
    {
        register_input(0, "in", SignalType::F64, nullptr);
        register_output(0, "out", SignalType::F64, &value_);
    }
    void step() override
    {
        value_ = read_input<double>(0);
        if (*fail_) throw std::runtime_error("injected memory fault");
    }

private:
    const bool* fail_;
    double value_{};
};

// Adds the fault to a schema: a Constant into a FaultingDelay, beside the boundary under test.
void add_fault(s7::Schema& schema, const bool* fail)
{
    schema.add_element("fault_in", [] { return std::make_unique<s7::Constant>(0.0); });
    schema.add_element("fault", [fail] { return std::make_unique<FaultingDelay>(fail); });
    schema.connect("fault_in", 0, "fault", 0);
}

// Steps twice, fails once, then retries and steps once more: four committed steps.
void step_with_one_retry(s7::NodeRuntime& runtime, bool& fail)
{
    runtime.step();
    runtime.step();
    fail = true;
    bool failed = false;
    try {
        runtime.step();
    } catch (const std::runtime_error&) {
        failed = true;
    }
    fail = false;
    expect(failed, "the injected fault fails the step");
    runtime.step(); // the retry of the failed sample
    runtime.step();
    expect(runtime.step_count() == 4, "four committed steps");
}

std::uint64_t stream_elements(const s7::transport::IRuntimeNetEndpoint& endpoint, const s7::transport::StreamRole role)
{
    for (const auto& status : endpoint.stream_statuses()) {
        if (status.role == role) return status.elements;
    }
    return 0;
}

template <s7::SignalType Type>
void binary128_boundaries()
{
    using namespace s7;
    const auto delta = math::ldexp(float128_t{1}, -80);
    const auto decimal = format_binary128(1 + delta);
    boost::json::value sample(decimal);
    signal_storage_t<Type> expected{1 + delta};
    if constexpr (Type == SignalType::C128) {
        sample = boost::json::array{decimal, format_binary128(-delta)};
        expected = {1 + delta, -delta};
    }
    for (const bool array : {false, true}) {
        auto endpoint = std::make_shared<transport::InMemoryRuntimeNetEndpoint>();
        RuntimeNetContext::set_endpoint(endpoint);
        auto params = boost::json::object{{"stream_id", kStream}, {"type", signal_type_name(Type)}};
        if (array) params["shape"] = boost::json::array{2};
        Schema producer("wide producer"), consumer("wide consumer");
        producer.set_rate(Rate::from_hz(1));
        consumer.set_rate(Rate::from_hz(1));
        if (array) {
            add(producer, "samples", "VectorConstant", {{"type", signal_type_name(Type)}, {"values", boost::json::array{sample, 2}}});
            add(producer, "sink", "NetArraySink", params);
            add(consumer, "source", "NetArraySource", params);
            add(consumer, "sample", "UnpackVector", {{"components", 2}, {"type", signal_type_name(Type)}});
            consumer.connect("source", 0, "sample", 0);
        } else {
            add(producer, "samples", "Constant", {{"type", signal_type_name(Type)}, {"value", sample}});
            add(producer, "sink", "NetSink", params);
            add(consumer, "sample", "NetSource", params);
        }
        producer.connect("samples", 0, "sink", 0);
        NodeRuntime tx(Compiler::compile(producer)), rx(Compiler::compile(consumer));
        for (int n = 0; n < 3; ++n) {
            tx.step();
            rx.step();
            expect(rx.output_of<Type>("sample") == expected, "Network boundary lost binary128 signal bits");
            if (array)
                expect(rx.output_of<Type>("sample", 1) == signal_storage_t<Type>{2}, "Network array changed component order");
        }
        RuntimeNetContext::set_endpoint(nullptr);
    }
}

} // namespace

int main()
try {
    auto& registry = s7::ElementRegistry::instance();
    s7::register_builtin_elements(registry);
    s7::register_net_elements(registry);
    binary128_boundaries<s7::SignalType::F128>();
    binary128_boundaries<s7::SignalType::C128>();
    for (auto field : {"max_elements_per_packet", "send_log_max_packets"}) {
        const auto compile_limit = [field](std::int64_t value) {
            s7::Schema schema("packet_limits");
            schema.set_rate(s7::Rate::from_hz(1000));
            add(schema, "in", "NetSource", {{"stream_id", kStream}, {"type", "F64"}, {field, value}});
            static_cast<void>(s7::Compiler::compile(schema));
        };
        compile_limit(4294967295LL);
        for (auto value : {-1LL, 0LL, 4294967296LL, 4294967297LL, 4294967298LL}) {
            bool rejected = false;
            try {
                compile_limit(value);
            } catch (const std::exception& ex) {
                rejected = std::string(ex.what()).find(field) != std::string::npos;
            }
            expect(rejected, "out-of-range stream limit rejected before narrowing");
        }
    }
    expect(registry.find("NetSink")->metadata().category == "network", "network category");
    expect(!registry.find("NetSource")->metadata().type_variables.empty(), "network elements are generic");

    {
        // NetSink publishes every step's value to the stream.
        auto endpoint = std::make_shared<s7::transport::InMemoryRuntimeNetEndpoint>();
        s7::RuntimeNetContext::set_endpoint(endpoint);
        const auto config = s7::net_stream_config(kStream);
        const auto consumer = endpoint->open_consumer(config);

        s7::Schema schema{"sink"};
        schema.set_rate(s7::Rate::from_hz(1));
        schema.add_element("source", [] { return std::make_unique<s7::Constant>(7.25); });
        schema.add_element("sink", [config] { return std::make_unique<s7::NetSink>(config); });
        schema.connect("source", 0, "sink", 0);
        s7::NodeRuntime runtime{s7::Compiler::compile(schema)};
        for (int n = 0; n < 3; ++n) {
            runtime.step();
        }
        std::vector<double> values(3);
        const auto result = endpoint->receive(consumer, values.data(), values.size());
        expect(result.received == 3 && values == std::vector<double>{7.25, 7.25, 7.25}, "NetSink values arrive");
        s7::RuntimeNetContext::set_endpoint(nullptr);
    }

    {
        // A retried sample (ADR-029, amended 2026-11-30): a NetSink that sent in
        // the failed attempt does not send again, so the stream keeps one value
        // per committed step, neither repeated nor lost.
        auto endpoint = std::make_shared<s7::transport::InMemoryRuntimeNetEndpoint>();
        s7::RuntimeNetContext::set_endpoint(endpoint);
        const auto config = s7::net_stream_config(kStream);
        const auto consumer = endpoint->open_consumer(config);
        bool fail = false;
        s7::Schema schema{"retried_sink"};
        schema.set_rate(s7::Rate::from_hz(1));
        add(schema, "one", "Constant", {{"value", 1}});
        add(schema, "count", "Accumulator");
        schema.add_element("sink", [config] { return std::make_unique<s7::NetSink>(config); });
        schema.connect("one", 0, "count", 0);
        schema.connect("count", 0, "sink", 0);
        add_fault(schema, &fail);
        s7::NodeRuntime runtime{s7::Compiler::compile(schema)};
        step_with_one_retry(runtime, fail);
        expect(runtime.retry_exactness().inexact_faults == 1, "the retry after the sink sent is reported (ADR-029)");
        std::vector<double> values(4);
        expect(endpoint->receive(consumer, values.data(), values.size()).received == 4, "four values");
        expect(values == std::vector<double>{runtime.real_output_of("count") - 3, runtime.real_output_of("count") - 2,
                                             runtime.real_output_of("count") - 1, runtime.real_output_of("count")},
               "consecutive values, the retried one once");
        expect(stream_elements(*endpoint, s7::transport::StreamRole::Producer) == 4, "nothing more was sent");
        s7::RuntimeNetContext::set_endpoint(nullptr);
    }

    {
        // A NetSource that received in the failed attempt gives the same value to the retry.
        auto endpoint = std::make_shared<s7::transport::InMemoryRuntimeNetEndpoint>();
        s7::RuntimeNetContext::set_endpoint(endpoint);
        const auto config = s7::net_stream_config(kStream);
        const auto producer = endpoint->open_producer(config);
        for (double value = 1; value <= 6; ++value) static_cast<void>(endpoint->publish(producer, &value, 1));
        bool fail = false;
        s7::Schema schema{"retried_source"};
        schema.set_rate(s7::Rate::from_hz(1));
        schema.add_element("in", [config] { return std::make_unique<s7::NetSource>(config); });
        add(schema, "sum", "Accumulator");
        schema.connect("in", 0, "sum", 0);
        add_fault(schema, &fail);
        s7::NodeRuntime runtime{s7::Compiler::compile(schema)};
        step_with_one_retry(runtime, fail);
        expect(runtime.real_output_of("in") == 4.0, "the fourth committed step has the fourth value");
        expect(runtime.real_output_of("sum") == 1.0 + 2.0 + 3.0 + 4.0, "every value once, none skipped");
        expect(stream_elements(*endpoint, s7::transport::StreamRole::Consumer) == 4, "four values consumed");
        s7::RuntimeNetContext::set_endpoint(nullptr);
    }

    {
        // The same for array boundaries: one array per committed step on each side.
        auto endpoint = std::make_shared<s7::transport::InMemoryRuntimeNetEndpoint>();
        s7::RuntimeNetContext::set_endpoint(endpoint);
        const json::object array{{"type", "F64"}, {"shape", json::array{3}}, {"stream_id", kStream}};
        bool fail = false;
        s7::Schema sending{"retried_array_sink"};
        sending.set_rate(s7::Rate::from_hz(1));
        add(sending, "values", "VectorConstant", {{"type", "F64"}, {"values", json::array{1, 2, 3}}});
        add(sending, "sink", "NetArraySink", array);
        sending.connect("values", 0, "sink", 0);
        add_fault(sending, &fail);
        s7::Schema receiving{"retried_array_source"};
        receiving.set_rate(s7::Rate::from_hz(1));
        add(receiving, "in", "NetArraySource", array);
        bool receiver_fails = false;
        add_fault(receiving, &receiver_fails);
        s7::NodeRuntime sender{s7::Compiler::compile(sending)};
        step_with_one_retry(sender, fail);
        expect(stream_elements(*endpoint, s7::transport::StreamRole::Producer) == 4 * 3, "four arrays sent, the retried one once");
        s7::NodeRuntime receiver{s7::Compiler::compile(receiving)};
        step_with_one_retry(receiver, receiver_fails);
        expect(stream_elements(*endpoint, s7::transport::StreamRole::Consumer) == 4 * 3, "four arrays consumed, none skipped");
        s7::RuntimeNetContext::set_endpoint(nullptr);
    }

    {
        // Typed graph to graph: the stream type is inferred on both ends (I16).
        auto endpoint = std::make_shared<s7::transport::InMemoryRuntimeNetEndpoint>();
        s7::RuntimeNetContext::set_endpoint(endpoint);

        s7::Schema producer{"producer"};
        producer.set_rate(s7::Rate::from_hz(1));
        add(producer, "x", "Constant", {{"type", "I16"}, {"value", -1234}});
        add(producer, "out", "NetSink", {{"stream_id", kStream}, {"max_elements_per_packet", 4}});
        producer.connect("x", 0, "out", 0);

        s7::Schema consumer{"consumer"};
        consumer.set_rate(s7::Rate::from_hz(1));
        add(consumer, "in", "NetSource", {{"stream_id", kStream}});
        add(consumer, "double_it", "Gain", {{"type", "I16"}, {"factor", 2}});
        consumer.connect("in", 0, "double_it", 0);

        s7::NodeRuntime sending{s7::Compiler::compile(producer)};
        s7::NodeRuntime receiving{s7::Compiler::compile(consumer)};
        for (int n = 0; n < 5; ++n) {
            sending.step();
            receiving.step(); // waits for the partial batch, which is flushed for it
            expect(receiving.output_of<SignalType::I16>("in") == -1234, "I16 value received");
            expect(receiving.output_of<SignalType::I16>("double_it") == -2468, "received value used downstream");
        }
        expect(receiving.output_type_of("in") == SignalType::I16, "NetSource type inferred from downstream");
        s7::RuntimeNetContext::set_endpoint(nullptr);
    }

    {
        // A consumer waits for the producer, which publishes later from another thread.
        auto endpoint = std::make_shared<s7::transport::InMemoryRuntimeNetEndpoint>();
        s7::RuntimeNetContext::set_endpoint(endpoint);
        auto config = s7::net_stream_config(kStream);
        const auto producer = endpoint->open_producer(config);
        s7::Schema schema{"waiting"};
        schema.set_rate(s7::Rate::from_hz(1));
        schema.add_element("in", [config] { return std::make_unique<s7::NetSource>(config); });
        s7::NodeRuntime runtime{s7::Compiler::compile(schema)};
        std::thread later([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            const double value = 42.0;
            static_cast<void>(endpoint->publish(producer, &value, 1));
        });
        try {
            runtime.step();
        } catch (...) {
            later.join();
            throw;
        }
        later.join();
        expect(runtime.real_output_of("in") == 42.0, "NetSource waits for data instead of inventing a value");
        s7::RuntimeNetContext::set_endpoint(nullptr);
    }

    {
        // A stream with a sample rate runs at it: its group resolves to that
        // rate (a schema seed is only a default), and a node whose model time
        // differs is rejected, naming the stream element, not resampled.
        s7::Schema schema{"stream_rate"};
        schema.set_rate(s7::Rate::from_hz(1000));
        add(schema, "in", "NetSource", {{"stream_id", kStream}, {"sample_rate", json::array{44100, 1}}});
        add(schema, "gain", "Gain");
        schema.connect("in", 0, "gain", 0);
        s7::NodeRuntime runtime{s7::Compiler::compile(schema)};
        expect(runtime.graph_rate() == s7::Rate::from_hz(44100), "the stream's group runs at the stream rate");
        std::string error;
        try {
            runtime.set_model_time_rate(s7::Rate::from_hz(1000));
        } catch (const std::invalid_argument& ex) {
            error = ex.what();
        }
        expect(error.find("'in'") != std::string::npos || error.find("'gain'") != std::string::npos,
               "model time at another rate than the stream is rejected: " + error);
        runtime.set_model_time_rate(s7::Rate::from_hz(44100));
    }

    {
        // No data within max_wait: the stream faults and the step throws (no invented value).
        auto endpoint = std::make_shared<s7::transport::InMemoryRuntimeNetEndpoint>();
        s7::RuntimeNetContext::set_endpoint(endpoint);
        s7::Schema schema{"starved"};
        schema.set_rate(s7::Rate::from_hz(1));
        add(schema, "in", "NetSource", {{"stream_id", kStream}, {"max_wait_ms", 30}});
        s7::NodeRuntime runtime{s7::Compiler::compile(schema)};
        std::string error;
        try {
            runtime.step();
        } catch (const std::runtime_error& ex) {
            error = ex.what();
        }
        expect(error.find("UNDERRUN") != std::string::npos, "underrun faults the step: " + error);
        expect(endpoint->stream_statuses().front().state == "faulted", "stream status shows the fault");
        s7::RuntimeNetContext::set_endpoint(nullptr);
    }

    {
        s7::Schema schema{"no_id"};
        schema.set_rate(s7::Rate::from_hz(1));
        add(schema, "out", "NetSink");
        add(schema, "x", "Constant");
        schema.connect("x", 0, "out", 0);
        const auto errors = s7::Validator::validate(schema).errors;
        expect(!errors.empty() && errors.front().find("stream_id") != std::string::npos, "stream_id is required");
    }
    return 0;
} catch (const std::exception& ex) {
    std::cerr << "s7net smoke: " << ex.what() << '\n';
    return 1;
}
