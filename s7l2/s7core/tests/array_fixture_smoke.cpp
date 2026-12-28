// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/core.hpp"

#include <array>
#include <cstdlib>
#include <iostream>
#include <new>

#if defined(__ELF__)
namespace {
thread_local bool count_allocations{};
thread_local std::size_t allocations{};

void* checked_allocation(void* buffer)
{
    if (!buffer) throw std::bad_alloc();
    if (count_allocations) ++allocations;
    return buffer;
}
} // namespace

void* operator new(std::size_t size) { return checked_allocation(std::malloc(size == 0 ? 1 : size)); }
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }

void* operator new(std::size_t size, std::align_val_t alignment)
{
    void* buffer = nullptr;
    if (posix_memalign(&buffer, static_cast<std::size_t>(alignment), size == 0 ? 1 : size) != 0) {
        throw std::bad_alloc();
    }
    return checked_allocation(buffer);
}

void* operator new[](std::size_t size, std::align_val_t alignment) { return ::operator new(size, alignment); }
void operator delete(void* ptr, std::align_val_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::align_val_t) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t, std::align_val_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t, std::align_val_t) noexcept { std::free(ptr); }
#endif

namespace {
using namespace s7;

constexpr std::array<std::int64_t, 1> extent{8};
const ArrayDescriptor shape(SignalType::F32, extent);

void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

struct InjectedFault {};

struct Trace {
    const std::byte* produced{};
    std::size_t generated_bytes{};
    std::size_t forwarded_bytes{};
    std::size_t materialized_bytes{};

    void read(const DenseCpuArrayView& view)
    {
        forwarded_bytes += view.bytes().size();
        if (view.bytes().data() != produced) materialized_bytes += view.bytes().size();
    }
};

class Source final : public ArrayElement {
public:
    explicit Source(Trace& trace)
        : ArrayElement("InternalDeterministicVector"), trace_(trace),
          pool_(shape, 2, 0, std::make_shared<ArrayMemoryBudget>(2 * shape.byte_size())),
          out_(register_array_output("out", shape))
    {
        register_output(1, "sequence", SignalType::F64, &sequence_);
    }

    void step() override
    {
        auto writer = pool_.try_acquire().value();
        ++sequence_;
        auto data = writer.values<SignalType::F32>();
        for (std::size_t index = 0; index < data.size(); ++index) data[index] = static_cast<float>(sequence_ + 3 * index);
        auto frame = std::move(writer).seal();
        trace_.produced = frame.view().bytes().data();
        trace_.generated_bytes += shape.byte_size();
        static_cast<void>(out_.exchange({std::move(frame), ArraySourceOccurrence{1, 0, static_cast<std::uint64_t>(sequence_)}}));
    }

private:
    Trace& trace_;
    ArrayPool pool_;
    ArrayOutputSlot& out_;
    double sequence_{};
};

class Forward final : public ArrayElement {
public:
    explicit Forward(Trace& trace) : ArrayElement("InternalVectorForward"), trace_(trace),
                                    out_(register_array_output("out", shape))
    {
        register_array_input("in", shape);
    }

    void step() override
    {
        trace_.read(array_input(0).view());
        static_cast<void>(out_.exchange(array_input(0).share()));
    }

private:
    Trace& trace_;
    ArrayOutputSlot& out_;
};

class Reader final : public ArrayElement {
public:
    Reader(Trace& trace, bool& fault) : ArrayElement("InternalVectorReader"), trace_(trace), fault_(fault)
    {
        register_array_input("in", shape);
        register_output(0, "sum", SignalType::F64, &sum_);
    }

    void step() override
    {
        trace_.read(array_input(0).view());
        sum_ = 0;
        for (const auto sample : array_input(0).values<SignalType::F32>()) sum_ += sample;
        if (fault_) throw InjectedFault{};
    }

private:
    Trace& trace_;
    const bool& fault_;
    double sum_{};
};

void check_fixture()
{
    Trace trace;
    bool fail = false;
    Schema schema("internal_vector_fixture");
    schema.set_rate(Rate::from_hz(100));
    schema.add_element("source", [&] { return std::make_unique<Source>(trace); });
    schema.add_element("forward", [&] { return std::make_unique<Forward>(trace); });
    schema.add_element("reader", [&] { return std::make_unique<Reader>(trace, fail); });
    schema.connect("source", 0, "forward", 0);
    schema.connect("forward", 0, "reader", 0);
#if defined(__ELF__)
    count_allocations = true;
    auto graph = Compiler::compile_experimental_arrays(schema);
    count_allocations = false;
    require(allocations > 0, "allocation counter did not detect setup");
#else
    auto graph = Compiler::compile_experimental_arrays(schema);
#endif
    NodeRuntime runtime(std::move(graph));
    runtime.step();
    fail = true;
    bool threw = false;
    try { runtime.step(); }
    catch (const InjectedFault&) { threw = true; }
    require(threw && runtime.step_count() == 1 && runtime.real_output_of("source", 1) == 1.0 &&
                runtime.real_output_of("reader") == 92.0, "late fault changed published state");
    fail = false;
    constexpr std::size_t measured_steps = 20'000;
    for (std::size_t index = 0; index < measured_steps; ++index) {
#if defined(__ELF__)
        count_allocations = true;
        allocations = 0;
#endif
        runtime.step();
#if defined(__ELF__)
        count_allocations = false;
        require(allocations == 0, "warmed step allocated on the stepping thread");
#endif
        const auto sequence = static_cast<double>(index + 2);
        require(runtime.real_output_of("source", 1) == sequence &&
                    runtime.real_output_of("reader") == 8.0 * sequence + 84.0,
                "committed output differs from the independent sequence oracle");
    }
    require(trace.generated_bytes == (measured_steps + 2) * shape.byte_size() &&
                trace.forwarded_bytes == 2 * trace.generated_bytes && trace.materialized_bytes == 0,
            "the fixture copied a payload while forwarding or reading");
}

template<SignalType Type>
void check_binary128_vector()
{
    using Value = signal_storage_t<Type>;
    auto& registry = ElementRegistry::instance();
    register_builtin_elements(registry);
    Schema schema("wide_vector_arithmetic");
    schema.set_rate(Rate::from_hz(1));
    const auto add = [&](const char* id, const char* kind, boost::json::object params) {
        params["type"] = signal_type_name(Type);
        if (std::string_view(kind) != "VectorConstant") params["components"] = 2;
        schema.add_element(make_element_spec(id, *registry.find(kind), std::move(params)));
    };
    constexpr auto precise = "1.00000000000000000000000082718061255302767487140869206996285356581211090087890625";
    constexpr auto small = "0.00000000000000000000000082718061255302767487140869206996285356581211090087890625";
    const auto delta = math::ldexp(float128_t{1}, -80);
    Value expected_product{}, expected_gain{};
    if constexpr (Type == SignalType::C128) {
        add("a", "VectorConstant", {{"values", boost::json::array{boost::json::array{precise, small}, 2}}});
        expected_product = Value{-1 - delta, -delta};
        expected_gain = Value{2*delta, 2*delta};
    } else {
        add("a", "VectorConstant", {{"values", boost::json::array{precise, 2}}});
        expected_product = -1 - delta;
        expected_gain = 2*delta;
    }
    add("b", "VectorConstant", {{"values", boost::json::array{-1, -1}}});
    add("sum", "VectorAdd", {});
    add("product", "VectorMultiply", {});
    add("gain", "VectorGain", {{"factor", 2}});
    add("product_value", "UnpackVector", {});
    add("gain_value", "UnpackVector", {});
    add("packed", "PackVector", {});
    add("forwarded", "VectorPassThrough", {});
    add("delayed", "VectorDelay", {{"initial_values", boost::json::array{precise, -1}}});
    add("delayed_value", "UnpackVector", {});
    schema.connect("a", 0, "sum", 0);
    schema.connect("b", 0, "sum", 1);
    schema.connect("a", 0, "product", 0);
    schema.connect("b", 0, "product", 1);
    schema.connect("sum", 0, "gain", 0);
    schema.connect("product", 0, "product_value", 0);
    schema.connect("gain", 0, "gain_value", 0);
    schema.connect("product_value", 0, "packed", 0);
    schema.connect("product_value", 1, "packed", 1);
    schema.connect("packed", 0, "forwarded", 0);
    schema.connect("forwarded", 0, "delayed", 0);
    schema.connect("delayed", 0, "delayed_value", 0);

    NodeRuntime runtime(Compiler::compile(schema));
    runtime.step();
    require(runtime.output_of<Type>("product_value") == expected_product, "Wide vector product lost precision");
    require(runtime.output_of<Type>("gain_value") == expected_gain, "Wide vector sum or gain lost precision");
    require(runtime.output_of<Type>("product_value", 1) == Value{-2} && runtime.output_of<Type>("gain_value", 1) == Value{2},
            "Wide vector arithmetic lost the second component");
    require(runtime.output_of<Type>("delayed_value") == Value{1 + delta} &&
            runtime.output_of<Type>("delayed_value", 1) == Value{-1},
            "Wide vector delay preserves its quoted initializer");
    runtime.step();
    require(runtime.output_of<Type>("delayed_value") == expected_product &&
            runtime.output_of<Type>("delayed_value", 1) == Value{-2},
            "Packing, forwarding and delaying a wide array preserves its payload");
}
} // namespace

int main() try {
    check_fixture();
    check_binary128_vector<SignalType::F128>();
    check_binary128_vector<SignalType::C128>();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
