// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <s7/net_frames.hpp>
#include <s7/element_catalog.hpp>
#include <algorithm>
#include <future>
#include <iostream>

using namespace s7;
namespace json = boost::json;
namespace {
constexpr auto id = "8a5e7c3b-1d2f-4a6b-9c8d-7e6f5a4b3c2d";
void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
void add(Schema& schema, std::string name, const char* type, json::object params = {}) {
    schema.add_element(make_element_spec(std::move(name), *ElementRegistry::instance().find(type), std::move(params)));
}
json::object params(const char* encoding = "raw", int packet = 7) {
    return {{"stream_id",id},{"channels",json::array{"left","right"}},{"frame_rate",json::array{48000,1}},
        {"encoding",encoding},{"max_frames_per_packet",packet},{"window_packets",2},{"max_wait_ms",1000}};
}
class Thrower final : public Element {
public:
    Thrower() : Element("Thrower",true) { register_input(0,"in",SignalType::I16,nullptr); }
    void step() override { if (fail) throw std::runtime_error("deliberate downstream failure"); }
    static inline bool fail = false;
};
void local(const char* encoding) {
    auto endpoint = std::make_shared<transport::InMemoryRuntimeNetEndpoint>();
    RuntimeNetContext::set_endpoint(endpoint);
    Schema producer{"producer"}; producer.set_rate(Rate::from_hz(48000));
    add(producer,"left","Constant",{{"type","I16"},{"value",-1234}});
    add(producer,"right","Constant",{{"type","I16"},{"value",2345}});
    add(producer,"tx","NetFrameSink",params(encoding));
    producer.connect("left",0,"tx",0); producer.connect("right",0,"tx",1);
    Schema consumer{"consumer"}; consumer.set_rate(Rate::from_hz(48000));
    auto rx = params(encoding); // inferred through every downstream channel
    add(consumer,"rx","NetFrameSource",rx);
    add(consumer,"gain","Gain",{{"type","I16"},{"factor",2}});
    add(consumer,"delay","Delay",{{"type","I16"},{"initial_value",0}});
    consumer.connect("rx",0,"gain",0); consumer.connect("rx",1,"delay",0);
    NodeRuntime sending{Compiler::compile(producer)}, receiving{Compiler::compile(consumer)};
    for (int n=0;n<19;++n) {
        sending.step(); receiving.step();
        check(receiving.output_of<SignalType::I16>("rx",0)==-1234,"left frame channel differs");
        check(receiving.output_of<SignalType::I16>("rx",1)==2345,"right frame channel differs");
        check(receiving.output_of<SignalType::I16>("gain")==-2468,"downstream scalar result differs");
        check(receiving.output_of<SignalType::I16>("delay")== (n ? 2345:0),"frame boundary changed Delay causality");
    }
    RuntimeNetContext::set_endpoint(nullptr);
}
template <SignalType Type>
void binary128_frame(const char* encoding) {
    auto endpoint = std::make_shared<transport::InMemoryRuntimeNetEndpoint>();
    RuntimeNetContext::set_endpoint(endpoint);
    const auto delta = math::ldexp(float128_t{1}, -80);
    const auto decimal = format_binary128(1 + delta);
    json::value sample(decimal);
    signal_storage_t<Type> expected{1 + delta};
    if constexpr (Type == SignalType::C128) {
        sample = json::array{decimal, format_binary128(-delta)};
        expected = {1 + delta, -delta};
    }
    const auto type = signal_type_name(Type);
    auto frame = params(encoding);
    frame["type"] = type;
    Schema producer("wide frame producer"), consumer("wide frame consumer");
    add(producer, "left", "Constant", {{"value", sample}, {"type", type}});
    add(producer, "right", "Constant", {{"value", 2}, {"type", type}});
    add(producer, "tx", "NetFrameSink", frame);
    add(consumer, "rx", "NetFrameSource", frame);
    producer.connect("left", 0, "tx", 0);
    producer.connect("right", 0, "tx", 1);
    NodeRuntime tx(Compiler::compile(producer)), rx(Compiler::compile(consumer));
    for (int n = 0; n < 3; ++n) {
        tx.step();
        rx.step();
        check(rx.output_of<Type>("rx", 0) == expected && rx.output_of<Type>("rx", 1) == signal_storage_t<Type>{2},
              "Frame codec changed a binary128 channel");
    }
    RuntimeNetContext::set_endpoint(nullptr);
}
void interrupted_publish_batch() {
    auto endpoint = std::make_shared<transport::InMemoryRuntimeNetEndpoint>();
    transport::FrameStreamConfig cfg;
    cfg.descriptor.stream_id = wire::parse_stream_id(id);
    cfg.descriptor.channels = {"left", "right"};
    cfg.descriptor.type = SignalType::I16;
    cfg.descriptor.max_frames_per_packet = 2;
    cfg.descriptor.window_frames = cfg.descriptor.window_packets * cfg.descriptor.max_frames_per_packet;
    const auto reader = endpoint->open_frame_consumer(cfg);
    NetFrameSink sink(cfg);
    sink.bind_endpoint(endpoint);
    std::int16_t left = 1, right = -1;
    sink.bind_inputs(std::array{bind_input<SignalType::I16>(left), bind_input<SignalType::I16>(right)});
    sink.enable_block_publishing();
    sink.begin_paced_block();
    sink.step();
    sink.finish_paced_block(); // a scheduled activation cut the burst short
    std::array<std::int16_t, 2> tail{};
    check(endpoint->receive_frames(reader, tail.data(), 1).frames == 1 &&
          tail == std::array<std::int16_t, 2>{1, -1}, "early completion lost the short stereo packet");
    sink.begin_capture_block(5);
    for (int i = 0; i < 3; ++i) {
        sink.step();
        ++left;
        --right;
    }
    sink.on_step_failure(); // two frames were published, the third was locally staged
    std::array<std::int16_t, 4> output{};
    check(endpoint->receive_frames(reader, output.data(), 2).frames == 2 &&
          output == std::array<std::int16_t, 4>{1, -1, 2, -2}, "lost or reordered the sealed stereo prefix");
    const auto terminal = endpoint->receive_frames(reader, output.data(), 1);
    check(!terminal.frames && terminal.status == frames::Status::ContinuityLost, "published an unsealed suffix");
}
void buffered_return() {
    auto endpoint = std::make_shared<transport::InMemoryRuntimeNetEndpoint>();
    transport::FrameStreamConfig cfg;
    cfg.descriptor.stream_id = wire::parse_stream_id(id);
    cfg.descriptor.channels = {"left", "right"};
    cfg.descriptor.type = SignalType::I16;
    const auto tx = endpoint->open_frame_producer(cfg);
    NetFrameSource rx(cfg, 2);
    rx.bind_endpoint(endpoint);
    const std::int16_t frames[]{11, -12, 21, -22};
    for (int i = 0; i < 2; ++i) {
        rx.step();
        if (!i) check(endpoint->publish_frames(tx, frames, 2).frames == 2, "cannot queue early return");
        check(rx.output_ports()[0].as<std::int16_t>() == 0 && rx.output_ports()[1].as<std::int16_t>() == 0 &&
              rx.last_frame_info().frames == 0, "startup emitted data or claimed a received frame");
    }
    for (unsigned i = 0; i < 2; ++i) {
        rx.step();
        check(rx.output_ports()[0].as<std::int16_t>() == frames[2*i] &&
              rx.output_ports()[1].as<std::int16_t>() == frames[2*i+1] &&
              rx.last_frame_info().first_frame == i && rx.last_frame_info().frames == 1,
              "buffered return lost channel order or source position");
    }
}
void failure() {
    auto endpoint=std::make_shared<transport::InMemoryRuntimeNetEndpoint>(); RuntimeNetContext::set_endpoint(endpoint);
    auto p=params();p["type"]="I16";
    transport::FrameStreamConfig c; c.descriptor.stream_id=wire::parse_stream_id(id);c.descriptor.type=SignalType::I16;
    c.descriptor.channels={"left","right"};c.descriptor.max_frames_per_packet=7;c.descriptor.window_packets=2;c.descriptor.window_frames=14;
    const auto tx=endpoint->open_frame_producer(c);const std::int16_t values[]{10,20,30,40};
    check(endpoint->publish_frames(tx,values,2).frames == 2, "failure fixture publish failed");
    Schema schema{"failure"};schema.set_rate(Rate::from_hz(48000));add(schema,"rx","NetFrameSource",p);
    schema.add_element("fail",[]{return std::make_unique<Thrower>();});schema.connect("rx",0,"fail",0);
    NodeRuntime runtime{Compiler::compile(schema)};Thrower::fail=true;
    try { runtime.step();throw std::logic_error("downstream failure was ignored"); } catch(const std::runtime_error&) {}
    check(runtime.step_count()==0 && runtime.output_of<SignalType::I16>("rx")==0,"failed frame outputs were not restored");
    const auto statuses = endpoint->stream_statuses();
    const auto source = std::ranges::find(statuses, transport::StreamRole::Consumer, &transport::StreamStatus::role);
    check(source != statuses.end() && source->fault == stream::FaultCode::StreamStateLost &&
          source->elements == 2 && source->buffered_elements == 2,
          "downstream failure must report state loss with the remaining stereo frame still queued");
    Thrower::fail=false;bool latched=false;
    try {runtime.step();}catch(const std::runtime_error& e){latched=std::string(e.what()).find("latched")!=std::string::npos;}
    check(latched,"retry consumed another frame after graph failure");RuntimeNetContext::set_endpoint(nullptr);
}
void expired_receive_keeps_queued_sample() {
    transport::InMemoryRuntimeNetEndpoint endpoint;
    transport::FrameStreamConfig frame;
    frame.descriptor.stream_id = wire::parse_stream_id(id);
    frame.descriptor.max_frames_per_packet = frame.descriptor.window_packets = frame.descriptor.window_frames = 1;
    const auto tx = endpoint.open_frame_producer(frame);
    const auto rx = endpoint.open_frame_consumer(frame);
    float value = 1, output = 0;
    check(endpoint.publish_frames(tx, &value, 1).frames == 1, "frame queue setup failed");
    const auto expired = stream::Clock::now();
    auto result = endpoint.receive_frames(rx, &output, 1, expired);
    check(result.frames == 0 && result.status == frames::Status::DeadlineMissed && output == 0,
          "late queued frame reached the graph");
    check(endpoint.receive_frames(rx, &output, 1).status == frames::Status::DeadlineMissed,
          "expired frame deadline was not latched");

    const auto check_detail = [](const auto& ep, const std::string& detail) {
        const auto streams = ep.stream_statuses();
        const auto source = std::ranges::find(streams, transport::StreamRole::Consumer, &transport::StreamStatus::role);
        check(source != streams.end() && source->recent_faults.size() == 1 &&
              source->recent_faults.front().detail == detail, "incorrect frame receive deadline evidence");
    };
    check_detail(endpoint, "DEADLINE_MISSED buffered_frames=1 waited_for_data=false");
    transport::InMemoryRuntimeNetEndpoint empty;
    const auto empty_rx = empty.open_frame_consumer(frame);
    check(empty.receive_frames(empty_rx, &output, 1, stream::Clock::now() + std::chrono::milliseconds(30)).status ==
          frames::Status::DeadlineMissed, "empty return did not time out");
    check_detail(empty, "DEADLINE_MISSED buffered_frames=0 waited_for_data=true");

    stream::StreamConfig packet = net_stream_config("8a5e7c3b-1d2f-4a6b-9c8d-7e6f5a4b3c2e");
    const auto sender = endpoint.open_producer(packet);
    const auto consumer = endpoint.open_consumer(packet);
    double input = 23, received = 0;
    check(endpoint.publish(sender, &input, 1).accepted == 1, "packet queue setup failed");
    const auto late = endpoint.receive(consumer, &received, 1, expired);
    check(late.received == 0 && late.fault == stream::FaultCode::DeadlineMissed && received == 0,
          "late queued packet sample reached the graph");
    const auto retry = endpoint.receive(consumer, &received, 1);
    check(retry.received == 0 && retry.fault == stream::FaultCode::DeadlineMissed && received == 0,
          "a later read consumed the expired packet before recovery");
}

void publish_deadlines() {
    transport::InMemoryRuntimeNetEndpoint endpoint;
    transport::FrameStreamConfig frame;
    frame.descriptor.stream_id = wire::parse_stream_id(id);
    frame.descriptor.max_frames_per_packet = frame.descriptor.window_packets = frame.descriptor.window_frames = 1;
    const auto tx = endpoint.open_frame_producer(frame);
    float value = 7;
    const auto expired = endpoint.publish_frames(tx, &value, 1, stream::Clock::now());
    check(expired.frames == 0 && expired.status == frames::Status::DeadlineMissed &&
          endpoint.publish_frames(tx, &value, 1).frames == 0, "an expired frame was admitted");

    auto packet = net_stream_config("8a5e7c3b-1d2f-4a6b-9c8d-7e6f5a4b3c2e");
    packet.max_elements_per_packet = packet.send_log_max_packets = 1;
    packet.max_block = std::chrono::seconds(2);
    const auto sender = endpoint.open_producer(packet);
    const double input[]{4, 5, 6};
    const auto partial = endpoint.publish(sender, input, 3, {}, stream::Clock::now() + std::chrono::milliseconds(25));
    check(partial.fault == stream::FaultCode::DeadlineMissed && partial.accepted > 0 && partial.accepted < 3,
          "blocked packet publication lost its accepted prefix or deadline");
    const auto retry = endpoint.publish(sender, input, 1);
    check(retry.accepted == 0 && retry.fault == stream::FaultCode::DeadlineMissed,
          "faulted packet publication reported new admissions");
}

void endpoint_limits_and_close() {
    transport::InMemoryRuntimeNetEndpoint local;
    transport::FrameStreamConfig config;
    config.descriptor.stream_id=wire::parse_stream_id(id);
    config.descriptor.max_frames_per_packet=1;config.descriptor.window_packets=1;config.descriptor.window_frames=1;
    config.max_wait=std::chrono::seconds(5);
    const auto source=local.open_frame_consumer(config);
    auto waiting=std::async(std::launch::async,[&]{float value;return local.receive_frames(source,&value,1);});
    check(waiting.wait_for(std::chrono::milliseconds(20))==std::future_status::timeout,"empty frame queue was mistaken for a stream fault");
    local.close_stream(source);
    check(waiting.get().status==frames::Status::Closed,"stream close did not release blocked receive");
    check(local.stream_statuses().front().fault==stream::FaultCode::None,"healthy stream close was reported as a fault");
    check(!local.recover_stream(config.descriptor.stream_id),"legacy recovery cleared a frame boundary");
    transport::BeastRuntimeNetEndpoint limited(transport::TransportLimits{.frame_buffer_bytes=1024});
    bool denied=false;try{static_cast<void>(limited.open_frame_producer(config));}catch(const std::exception&){denied=true;}
    check(denied,"node frame budget was ignored");
    transport::BeastRuntimeNetEndpoint producer,consumer;
    const auto port=producer.configure_server(0);
    consumer.set_node_uuid("11111111-1111-4111-8111-111111111111");
    consumer.configure_client("ws://127.0.0.1:"+std::to_string(port));
    config.consumer_nodes={"22222222-2222-4222-8222-222222222222"};
    const auto sink=producer.open_frame_producer(config);
    config.consumer_nodes.clear();config.max_wait=std::chrono::milliseconds(500);
    const auto refused=consumer.open_frame_consumer(config);
    const float value=2;check(producer.publish_frames(sink,&value,1).frames==1,"restricted producer failed");
    float output=0;check(consumer.receive_frames(refused,&output,1).status==frames::Status::SinkUnderflow,"unauthorized frame consumer received data");
    check(producer.stream_statuses().front().unauthorized>0,"frame consumer refusal was not reported");
}
void socket(const char* encoding, bool tls) {
    transport::TransportLimits limits{.trace_frames = true};
    auto producer=std::make_shared<transport::BeastRuntimeNetEndpoint>(limits);
    auto consumer=std::make_shared<transport::BeastRuntimeNetEndpoint>(limits);
    transport::TlsConfig security;
    if(tls) {
        security.enabled=true;const std::string root=S7_TEST_CERT_DIR;
        security.cert_file=root+"/s7_runtime_node.cert.pem";security.key_file=root+"/s7_runtime_node.key.pem";security.ca_file=root+"/s7_root_ca.cert.pem";
    }
    const auto port=producer->configure_server(0,security);
    consumer->configure_client(std::string(tls?"wss://127.0.0.1:":"ws://127.0.0.1:")+std::to_string(port),security);
    Schema tx{"tx"};tx.set_rate(Rate::from_hz(48000));
    add(tx,"l","Constant",{{"type","I16"},{"value",-321}});add(tx,"r","Constant",{{"type","I16"},{"value",456}});
    add(tx,"left_sum","Accumulator",{{"type","I16"},{"initial_value",0}});
    add(tx,"right_sum","Accumulator",{{"type","I16"},{"initial_value",0}});
    tx.connect("l",0,"left_sum",0);tx.connect("r",0,"right_sum",0);
    add(tx,"out","NetFrameSink",params(encoding));tx.connect("left_sum",0,"out",0);tx.connect("right_sum",0,"out",1);
    auto p=params(encoding);p["type"]="I16";
    Schema rx{"rx"};rx.set_rate(Rate::from_hz(48000));add(rx,"in","NetFrameSource",p);
    NodeRuntime sending{Compiler::compile(tx)},receiving{Compiler::compile(rx)};
    RuntimeNetContext::set_endpoint(producer);sending.step(); // cache the producer endpoint before changing context
    RuntimeNetContext::set_endpoint(consumer);
    auto reader=std::async(std::launch::async,[&]{for(int n=0;n<29;++n){receiving.step();check(receiving.output_of<SignalType::I16>("in",0)==-321*(n+1) && receiving.output_of<SignalType::I16>("in",1)==456*(n+1),"socket frame channels differ");}});
    for(int n=1;n<29;++n) sending.step();
    reader.get();
    const auto status = consumer->stream_statuses().front();
    check(status.elements == 58 && status.packets > 0, "frame stream counters do not describe delivered samples");

    const auto verify_trace = [](const auto& events, transport::FrameTraceEvent::Kind kind) {
        std::uint64_t total = 0;
        for (const auto& event : events) {
            if (event.kind != kind) continue;
            check(event.first_frame == total && event.start <= event.end, "incorrect trace time or frame range");
            total += event.frames;
        }
        check(total == 29, "incomplete traced frame range");
    };
    verify_trace(producer->frame_trace(), transport::FrameTraceEvent::Kind::Publish);
    verify_trace(producer->frame_trace(), transport::FrameTraceEvent::Kind::Sealed);
    verify_trace(producer->frame_trace(), transport::FrameTraceEvent::Kind::QueuedForWrite);
    verify_trace(consumer->frame_trace(), transport::FrameTraceEvent::Kind::Admitted);

    // The packet is decoded on the first read. A deadline on the second
    // sample must leave its suffix queued and its packet unacknowledged.
    transport::FrameStreamConfig deadline_config;
    deadline_config.descriptor.stream_id = wire::parse_stream_id("84a00aea-ac62-443e-a02a-56b7ef11b564");
    deadline_config.descriptor.max_frames_per_packet = 3;
    deadline_config.descriptor.window_packets = 1;
    deadline_config.descriptor.window_frames = 3;
    const auto deadline_tx = producer->open_frame_producer(deadline_config);
    const auto deadline_rx = consumer->open_frame_consumer(deadline_config);
    auto packet_reader = consumer->make_frame_reader(deadline_rx);
    const std::array<float, 3> samples{4, 5, 6};
    check(producer->publish_frames(deadline_tx, samples.data(), samples.size()).frames == 3, "packet setup failed");
    float output = 0;
    frames::Info info;
    check(packet_reader->read(&output, info, stream::Clock::now() + std::chrono::seconds(2)) == frames::Status::Ok &&
          output == 4 && info.segment_start && info.frames == 1 && info.first_frame == 0, "wrong cached first frame");
    check(packet_reader->read(&output, info, stream::Clock::now()) == frames::Status::DeadlineMissed &&
          output == 4, "cached sample escaped its deadline");
    const auto streams = consumer->stream_statuses();
    const auto stopped = std::ranges::find(streams, deadline_config.descriptor.stream_id, &transport::StreamStatus::stream_id);
    check(stopped != streams.end() && stopped->elements == 1 && stopped->buffered_elements == 2 &&
          stopped->fault == stream::FaultCode::DeadlineMissed, "cached fault lost the exact consumed prefix");
    const auto senders = producer->stream_statuses();
    const auto unacked = std::ranges::find(senders, deadline_config.descriptor.stream_id, &transport::StreamStatus::stream_id);
    check(unacked != senders.end() && unacked->send_log_depth == 1, "prefetch acknowledged an unfinished packet");

    // A graph can fail before its first batch is sealed. The peer must see
    // the ordered terminal even if it subscribes after the graph is gone.
    transport::FrameStreamConfig interrupted;
    interrupted.descriptor.stream_id = wire::parse_stream_id("f5780575-249e-4c21-a12e-cb1240a7346d");
    interrupted.descriptor.max_frames_per_packet = 2;
    interrupted.descriptor.window_packets = 1;
    interrupted.descriptor.window_frames = 2;
    interrupted.max_batch_latency = std::chrono::hours(1);
    const auto failed = producer->open_frame_producer(interrupted);
    const float staged = 5;
    check(producer->publish_frames(failed, &staged, 1).frames == 1, "could not stage the interrupted batch");
    producer->fault_frames(failed);
    producer->close_stream(failed);
    const auto late_reader = consumer->open_frame_consumer(interrupted);
    float untouched = 42;
    const auto terminal = consumer->receive_frames(late_reader, &untouched, 1);
    check(terminal.frames == 0 && terminal.status == frames::Status::ContinuityLost && !terminal.lost_frames &&
          untouched == 42, "socket peer missed the initial terminal or received data from the unsealed batch");
    RuntimeNetContext::set_endpoint(nullptr);
}
}
int main()try {
    auto& registry=ElementRegistry::instance();register_builtin_elements(registry);register_net_elements(registry);register_net_elements(registry);
    check(registry.find("NetFrameSource")->metadata().variadic_outputs.enabled,"frame source channel metadata absent");
    ElementCatalogService catalog(registry);
    check(catalog.find_element("NetFrameSource")->output_count == 2 && catalog.find_element("NetFrameSink")->input_count == 2,
        "catalog does not show default channel counts");
    for(const auto& [name,encoding]: {std::pair{"raw",frames::Encoding::Raw},{"lz4",frames::Encoding::Lz4},{"zstd",frames::Encoding::Zstd}}) {
        if(!frames::encoding_available(encoding))continue;
        local(name); socket(name,false); socket(name,true);
        binary128_frame<SignalType::F128>(name);
        binary128_frame<SignalType::C128>(name);
    }
    interrupted_publish_batch(); buffered_return(); failure(); publish_deadlines(); expired_receive_keeps_queued_sample(); endpoint_limits_and_close();
    for(auto update : {json::object{{"channels",json::array{"x","x"}}}, json::object{{"channels",json::array{}}},
                       json::object{{"frame_rate",json::array{0,1}}},json::object{{"type","I12"}},json::object{{"encoding","lossy"}},
                       json::object{{"latency_samples",15}},json::object{{"latency_samples",-1}},
                       json::object{{"max_frames_per_packet",4294967296ULL}}}) {
        auto p=params();p["type"]="I16";for(auto& item:update)p[item.key()]=item.value();
        Schema bad{"bad"};add(bad,"rx","NetFrameSource",p);bool rejected=false;
        try {static_cast<void>(Compiler::compile(bad));}catch(const std::exception&){rejected=true;}
        check(rejected,"bad frame descriptor accepted");
    }
    std::cout<<"frame elements: typed channels, batching, raw/codecs, WebSocket/TLS, Delay and failed-step retry passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
