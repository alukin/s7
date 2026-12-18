// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include <s7/hardware.hpp>
#include <s7/compiler.hpp>
#include <s7/elements.hpp>
#include <s7/realtime.hpp>
#include <s7/resampler.hpp>
#include <cassert>
#include <cstring>
#include <iostream>
#include <thread>
#if defined(__linux__)
#include <sched.h>
#endif
using namespace s7;
using namespace s7::hardware;
namespace {
template<class F> void rejects(F f) { bool threw=false; try { f(); } catch (const std::exception&) { threw=true; } assert(threw); }
struct Trace { int prepare{},start{},stop{}; std::size_t limit=100,prefill{},accepted_at_start{}; Status last=Status::Ok, drain_status=Status::Ok, start_status=Status::Ok; std::uint64_t frame_limit{}; std::vector<float> accepted, presented; bool mismatch{}, late_drain{}, late_write{}, device{}; };
Request request(Direction d=Direction::Capture) {
    Request r; r.backend="mock"; r.direction=d; r.channels={"0","1"}; r.block_frames=7; r.queue_frames=32; return r;
}
class MockStream final : public Stream, public FinitePlayback {
public:
    MockStream(Request r,std::shared_ptr<Trace> t) : Stream([&] { Descriptor d; d.actual=r;
        d.startup_prefill_frames=t->prefill;
        if (t->mismatch) d.actual.rate={96000,1};
        if (t->device) d.backend_details[std::string(realtime::device_detail_key)]="device";
        return d; }()),trace(t) {}
    ~MockStream() override { stop(); }
    void set_frame_limit(std::uint64_t frames) override { trace->frame_limit=frames; }
    DrainResult drain_playback(Deadline deadline, std::stop_token) override {
        if (trace->late_drain) std::this_thread::sleep_until(deadline + std::chrono::milliseconds(2));
        assert(state()==State::Running && trace->accepted.size()==2*trace->frame_limit);
        if (trace->drain_status!=Status::Ok) return {trace->drain_status, 17};
        trace->presented=trace->accepted;
        return {};
    }
    Status do_start(Deadline,std::stop_token) override { ++trace->start;trace->accepted_at_start=trace->accepted.size()/2; return trace->start_status; }
    void do_stop() noexcept override { ++trace->stop; }
    Transfer do_read(std::span<std::byte> b,std::size_t n,Deadline,std::stop_token) override {
        n=std::min(n,trace->limit-position);
        for (std::size_t i=0;i<n;++i) for (std::size_t c=0;c<2;++c) {
            float value=static_cast<float>((position+i)*2+c); std::memcpy(b.data()+(i*2+c)*sizeof(float),&value,sizeof(value));
        }
        position+=n; return {n,position==trace->limit?trace->last:Status::Ok,0,{}};
    }
    Transfer do_write(std::span<const std::byte> b,std::size_t n,Deadline deadline,std::stop_token) override {
        if (trace->late_write) std::this_thread::sleep_until(deadline + std::chrono::milliseconds(2));
        // Exercise arbitrary valid prefixes: owner must submit only the suffix.
        n=std::min<std::size_t>({n,3,trace->limit-position});
        for (std::size_t i=0;i<n*2;++i) { float v; std::memcpy(&v,b.data()+i*sizeof(float),sizeof(v)); trace->accepted.push_back(v); }
        position+=n; return {n,position==trace->limit?trace->last:Status::Ok,0,{}};
    }
private: std::shared_ptr<Trace> trace; std::size_t position{};
};
class MockProvider final : public Provider {
public:
    explicit MockProvider(std::shared_ptr<Trace> t):trace(std::move(t)){}
    std::string_view id() const noexcept override { return "mock"; }
    std::vector<DeviceInfo> devices() override { return {}; }
    std::unique_ptr<Stream> prepare(const Request& r) override { ++trace->prepare; return std::make_unique<MockStream>(r,trace); }
private: std::shared_ptr<Trace> trace;
};
class Sequence final : public Element {
public:
    Sequence() : Element("Sequence",true) { register_output(0,"a",SignalType::F32,&a); register_output(1,"b",SignalType::F32,&b); }
    void step() override { a=static_cast<float>(2*n); b=a+1; ++n; }
private: float a{},b{}; unsigned n{};
};
class Tap final : public Element {
public:
    explicit Tap(bool fail=false):Element("Tap",true),fail_(fail) {register_input(0,"in",SignalType::F32,nullptr);}
    void step() override {if(fail_ && values.size()==3)throw std::runtime_error("injected graph failure");values.push_back(read_input<float>(0));}
    std::vector<float> values;
private:bool fail_;
};
ExecutableGraph graph(Request r) {
    Schema s("hardware test");
    if (r.direction==Direction::Capture) s.add_element("io",[r]{ return std::make_unique<Source>(r); });
    else {
        s.add_element("sequence",[]{return std::make_unique<Sequence>();});
        s.add_element("io",[r]{return std::make_unique<Sink>(r);});
        s.connect("sequence",0,"io",0); s.connect("sequence",1,"io",1);
    }
    return Compiler::compile(s);
}
ExecutableGraph mixed_rate_audio_graph() {
    const auto capture = request();
    auto playback = request(Direction::Playback);
    playback.rate = {24000, 1};
    Schema schema("mixed-rate monitor");
    schema.add_element("capture", [capture] { return std::make_unique<Source>(capture); });
    schema.add_element("playback", [playback] { return std::make_unique<Sink>(playback, "AudioSink"); });
    for (std::size_t channel = 0; channel < capture.channels.size(); ++channel) {
        const auto id = "decimate" + std::to_string(channel);
        schema.add_element(id, [] { return std::make_unique<ResamplerT<SignalType::F32>>(0, 60, 24000.0); });
        schema.connect("capture", channel, id, 0);
        schema.connect(id, 0, "playback", channel);
    }
    return Compiler::compile(schema);
}
Run::Resolve resolve(std::shared_ptr<Trace> t) { return [t](std::string_view){return std::make_unique<MockProvider>(t);}; }
}
int main() {
    auto r=request();
    { auto bad=r; bad.channels={"0","0"}; rejects([&]{bad.validate();}); bad=r; bad.rate={0,1}; rejects([&]{bad.validate();});
      bad=r; bad.queue_frames=1; rejects([&]{bad.validate();}); bad=r; bad.queue_frames=16777217; rejects([&]{bad.validate();});
      bad=r;bad.device=std::string("default\0other",13);rejects([&]{bad.validate();}); }
    { auto t=std::make_shared<Trace>(); auto g=graph(r); assert(t->prepare==0); // Offline compilation never resolves/opens hardware.
      NodeRuntime rt(std::move(g)); rejects([&]{rt.step();}); rejects([&]{rt.step();}); }
    { auto t=std::make_shared<Trace>(); Run run(graph(r),resolve(t)); assert(t->prepare==1 && t->start==0);
      assert(!run.descriptor().session_id.empty());
      const auto result=run.execute(23,std::chrono::milliseconds(10));
      assert(result.status==Status::Ok && result.graph_frames==23 && result.transferred_frames==23);
      assert(run.runtime().output_of<SignalType::F32>("io",0)==44); assert(run.runtime().output_of<SignalType::F32>("io",1)==45);
      rejects([&]{run.execute(1,std::chrono::milliseconds(10));}); }
    { auto t=std::make_shared<Trace>(); t->limit=10; t->last=Status::Overflow;
      Run run(graph(r),resolve(t)); const auto result=run.execute(50,std::chrono::milliseconds(10));
      assert(result.status==Status::Overflow && result.graph_frames==10 && result.transferred_frames==10); }
    { auto t=std::make_shared<Trace>(); Run run(graph(request(Direction::Playback)),resolve(t));
      const auto result=run.execute(23,std::chrono::milliseconds(10)); assert(result.status==Status::Ok && result.transferred_frames==23);
      assert(t->accepted.size()==46); for (std::size_t i=0;i<46;++i) assert(t->accepted[i]==static_cast<float>(i)); }
    {
        auto trace = std::make_shared<Trace>();
        trace->late_write = true;
        Run run(graph(request(Direction::Playback)), resolve(trace));
        RunDeadlines timing;
        const auto result = run.execute(1, std::chrono::milliseconds(20), timing);
        if (result.status != Status::Timeout || result.transferred_frames != 1 ||
            timing.playback.late_returns != 1 || timing.drain.calls != 0)
            throw std::runtime_error("late final write must preserve accepted prefix and time out");
    }
    for (const auto status : {Status::Ok, Status::Timeout, Status::Disconnected}) {
        auto trace = std::make_shared<Trace>();
        trace->prefill = 7;
        trace->drain_status = status;
        trace->late_drain = status == Status::Ok;
        Run run(graph(request(Direction::Playback)), resolve(trace));
        RunDeadlines timing;
        auto result = run.execute(17, std::chrono::milliseconds(10), timing);
        assert(timing.capture.calls == 0 && timing.playback.calls == 7 && timing.start.calls == 1);
        assert(timing.drain.calls == 1 && timing.drain.timeouts == (status == Status::Timeout));
        if (trace->late_drain) {
            assert(timing.drain.late_returns == 1);
            assert(timing.drain.maximum_lateness >= std::chrono::milliseconds(2));
        }
        assert(result.status == status && result.transferred_frames == 17 && trace->stop == 1);
        if (status == Status::Ok) {
            assert(trace->presented.size() == 34);
            for (std::size_t i=0; i<34; ++i) assert(trace->presented[i] == static_cast<float>(i));
        } else assert(result.native_error == 17 && trace->presented.empty());
    }
    { auto t=std::make_shared<Trace>();t->prefill=10;Run run(graph(request(Direction::Playback)),resolve(t));
      const auto result=run.execute(23,std::chrono::milliseconds(10));assert(result.status==Status::Ok && t->accepted_at_start==10);
      for(std::size_t i=0;i<46;++i)assert(t->accepted[i]==static_cast<float>(i)); }
    {
        auto trace = std::make_shared<Trace>();
        trace->prefill = 10;
        Run run(graph(request(Direction::Playback)), resolve(trace));
        const auto result = run.execute(4, std::chrono::milliseconds(10));
        assert(result.status == Status::Ok && result.transferred_frames == 4);
        assert(trace->start == 1 && trace->accepted_at_start == 4);
    }
    // The first output tick is zero. Check runs ending before prefill and
    // after playback has started, and surface the backend's drain failure.
    for (const std::uint64_t frames : {8, 17}) {
        for (const auto status : {Status::Ok, Status::Timeout}) {
            auto trace = std::make_shared<Trace>();
            trace->drain_status = status;
            Run run(mixed_rate_audio_graph(), resolve(trace));
            RunDeadlines timing;
            const auto result = run.execute(frames, std::chrono::milliseconds(100), timing);
            const auto output_frames = (frames + 1) / 2;
            assert(result.graph_frames == frames && result.playback_frames == output_frames);
            assert(trace->frame_limit == output_frames && timing.drain.calls == 1 && trace->stop == 2);
            assert(result.status == status);
            if (status == Status::Ok) {
                assert(trace->presented == trace->accepted && trace->presented.size() == 2 * output_frames);
            } else {
                assert(result.native_error == 17 && trace->presented.empty());
            }
        }
    }
    {
        auto trace = std::make_shared<Trace>();
        Run run(graph(request(Direction::Playback)), resolve(trace));
        std::stop_source stop;
        const auto result = run.execute(4, std::chrono::milliseconds(10), stop.get_token(),
            [&](std::uint64_t step) { if (step == 1) stop.request_stop(); });
        assert(result.status == Status::Cancelled && result.transferred_frames == 0);
        assert(trace->start == 0 && trace->accepted.empty());
    }
#if defined(__linux__)
    // A run asks for real-time priority on its owner thread only when a
    // stream drives a device, and gives it back when execute() returns.
    {
        const auto policy = [] { return sched_getscheduler(0) & ~SCHED_RESET_ON_FORK; };
        bool grantable = false;
        std::thread([&] { grantable = realtime::ThreadScope(realtime::Role::RunOwner, "probe").result().granted(); }).join();
        for (const bool device : {false, true}) {
            auto trace = std::make_shared<Trace>();
            trace->device = device;
            Run run(graph(request(Direction::Playback)), resolve(trace));
            int during = -1;
            const auto result = run.execute(4, std::chrono::milliseconds(10), {}, [&](std::uint64_t) { during = policy(); });
            assert(result.status == Status::Ok);
            const bool realtime_during = during == SCHED_FIFO || during == SCHED_RR;
            assert(realtime_during == (device && grantable));
            assert(policy() == SCHED_OTHER);
        }
    }
#endif
    for(const auto block:{1u,3u,7u,16u}) {
        auto t=std::make_shared<Trace>();auto cfg=r;cfg.block_frames=block;
        Schema s("delay scalar equivalence");s.add_element("io",[cfg]{return std::make_unique<Source>(cfg);});
        s.add_element("delay",[]{return std::make_unique<DelayT<SignalType::F32>>(-123);});
        s.add_element("tap",[]{return std::make_unique<Tap>();});s.connect("io",0,"delay",0);s.connect("delay",0,"tap",0);
        auto g=Compiler::compile(s);auto* tap=static_cast<Tap*>(g.elements.at("tap").get());Run run(std::move(g),resolve(t));
        assert(run.execute(27,std::chrono::milliseconds(10)).status==Status::Ok);assert(tap->values.size()==27);
        for(std::size_t i=0;i<27;++i)assert(tap->values[i]==(i==0?-123.0f:static_cast<float>((i-1)*2)));
    }
    { auto t=std::make_shared<Trace>();Schema s("irreversible boundary failure");s.add_element("io",[r]{return std::make_unique<Source>(r);});
      s.add_element("tap",[]{return std::make_unique<Tap>(true);});s.connect("io",0,"tap",0);
      Run run(Compiler::compile(s),resolve(t));rejects([&]{run.execute(27,std::chrono::milliseconds(10));});
      rejects([&]{run.runtime().step();});assert(t->start==1 && t->prepare==1 && t->stop>0); }
    { auto t=std::make_shared<Trace>(); t->limit=9; t->last=Status::Underflow;
      Run run(graph(request(Direction::Playback)),resolve(t)); auto result=run.execute(23,std::chrono::milliseconds(10));
      assert(result.status==Status::Underflow && result.transferred_frames==9); assert(t->accepted.size()==18); }
    { auto t=std::make_shared<Trace>(); t->mismatch=true; rejects([&]{Run run(graph(r),resolve(t));}); assert(t->start==0); }
    { auto t=std::make_shared<Trace>(); Run run(graph(r),resolve(t)); std::stop_source stop; stop.request_stop();
      auto result=run.execute(23,std::chrono::milliseconds(10),stop.get_token()); assert(result.status==Status::Cancelled && result.graph_frames==0 && t->start==0); }
    { auto t=std::make_shared<Trace>(); MockStream s(r,t); Buffer b(r.block_frames*r.frame_bytes());
      rejects([&]{s.read(b.bytes(),1,Deadline::max());}); assert(s.start(Deadline::max())==Status::Ok);
      rejects([&]{s.read(b.bytes().first(1),1,Deadline::max());}); s.cancel();
      assert(s.read(b.bytes(),1,Deadline::max()).status==Status::Cancelled); s.stop(); rejects([&]{ static_cast<void>(s.start(Deadline::max())); }); }
    { auto t=std::make_shared<Trace>(); Schema s("two clocks"); s.add_element("a",[r]{return std::make_unique<Source>(r);});
      s.add_element("b",[r]{return std::make_unique<Source>(r);}); rejects([&]{Run run(Compiler::compile(s),resolve(t));}); assert(t->prepare==0); }
    for (Status terminal_status : {Status::Ok, Status::Disconnected}) {
        auto trace = std::make_shared<Trace>();
        trace->limit = 1;
        trace->last = terminal_status;
        {
            Run run(graph(r), resolve(trace));
            const auto result = run.execute(1, std::chrono::milliseconds(10));
            assert(result.status == terminal_status && trace->stop == 1);
        }
        assert(trace->stop == 1);
    }
    // Start is a waiting operation: a status other than Ok stops the stream.
    for (const auto status : {Status::Timeout, Status::Cancelled, Status::Disconnected}) {
        auto t = std::make_shared<Trace>();
        t->start_status = status;
        MockStream s(r, t);
        assert(s.start(Deadline::max()) == status && t->start == 1 && t->stop == 1);
        assert(s.state() == (terminal(status) ? State::Faulted : State::Stopped));
        rejects([&] { static_cast<void>(s.start(Deadline::max())); });
    }
    { // Cancellation before start: no backend call.
        auto t = std::make_shared<Trace>(); MockStream s(r, t); s.cancel();
        assert(s.start(Deadline::max()) == Status::Cancelled && t->start == 0 && s.state() == State::Faulted);
        auto u = std::make_shared<Trace>(); MockStream v(r, u); std::stop_source stop; stop.request_stop();
        assert(v.start(Deadline::max(), stop.get_token()) == Status::Cancelled && u->start == 0); }
    for (const auto direction : {Direction::Capture, Direction::Playback}) {
        auto t = std::make_shared<Trace>();
        t->prefill = 10;
        t->start_status = Status::Timeout;
        Run run(graph(request(direction)), resolve(t));
        RunDeadlines timing;
        const auto result = run.execute(23, std::chrono::milliseconds(10), timing);
        assert(result.status == Status::Timeout && result.graph_frames == (direction == Direction::Capture ? 0 : 10));
        assert(timing.start.calls == 1 && timing.start.timeouts == 1 && t->start == 1 && t->stop == 1);
        assert(timing.capture.calls == 0 && timing.drain.calls == 0);
    }
    { auto t=std::make_shared<Trace>(); Run run(graph(r),resolve(t)); RunDeadlines timing;
      assert(run.execute(5,std::chrono::milliseconds(10),timing).status==Status::Ok);
      assert(timing.start.calls==1 && timing.start.timeouts==0 && timing.capture.calls>0); }
    std::cout<<"hardware contract, scalar equivalence, partial I/O and faults passed\n";
}
