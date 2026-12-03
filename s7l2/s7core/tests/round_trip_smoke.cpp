// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <s7/core.hpp>
#include <stdexcept>

using namespace s7;
namespace {
void require(bool valid, const char* message) { if (!valid) throw std::runtime_error(message); }

class Counter final : public Element {
public:
    explicit Counter(unsigned fail = 0) : Element("Counter", true), fail_(fail) {
        register_output(0, "out", SignalType::F64, &value_);
    }
    void step() override {
        value_ = ++count_;
        if (count_ == fail_) throw std::runtime_error("injected counter failure");
    }
private:
    double value_{};
    unsigned count_{}, fail_{};
};

void run_case(bool feedback, unsigned capture_failure, unsigned receive_failure)
{
    Schema schema("round trip");
    schema.set_rate(Rate::from_hz(48000));
    schema.add_element("capture", [=]{ return std::make_unique<Counter>(capture_failure); });
    schema.add_element("receive", [=]{ return std::make_unique<Counter>(receive_failure); });
    schema.add_element("memory", []{ return std::make_unique<Delay>(-1); });
    schema.add_element("send", []{ return std::make_unique<Adder>(); });
    schema.add_element("playback", []{ return std::make_unique<Adder>(); });
    schema.connect(feedback ? "receive" : "capture", 0, "memory", 0);
    schema.connect("memory", 0, "send", 0);
    schema.connect("capture", 0, "send", 1);
    schema.connect("send", 0, "playback", 0);
    schema.connect("receive", 0, "playback", 1);
    auto graph = Compiler::compile(schema);
    auto& capture = *graph.elements.at("capture");
    auto& send = *graph.elements.at("send");
    auto& receive = *graph.elements.at("receive");
    auto& playback = *graph.elements.at("playback");
    NodeRuntime runtime(std::move(graph));
    try { runtime.configure_round_trip(capture, send, receive, playback, 4); }
    catch (const std::invalid_argument&) { if (feedback) return; throw; }
    require(!feedback, "accepted return-to-send dependency through causal memory");

    const auto check_sample = [&](std::size_t step) {
        const double previous = step == 1 ? -1.0 : double(step - 1);
        require(runtime.step_count() == step && runtime.real_output_of("capture") == step &&
                runtime.real_output_of("memory") == previous && runtime.real_output_of("send") == step + previous &&
                runtime.real_output_of("playback") == 2 * step + previous, "incoherent sample publication");
    };
    runtime.step_block(4, check_sample);
    try { runtime.step_block(3, check_sample); }
    catch (const std::runtime_error&) {
        if (!capture_failure && !receive_failure) throw;
        check_sample(capture_failure ? 4 : 5);
        try { runtime.step(); } catch (const std::logic_error&) { return; }
        throw std::runtime_error("faulted block replayed irreversible work");
    }
    require(!capture_failure && !receive_failure, "missing block fault");
    runtime.step();
    check_sample(8);
}
}
int main() {
    run_case(false, 0, 0);
    run_case(true, 0, 0);
    run_case(false, 6, 0);
    run_case(false, 0, 6);
}
