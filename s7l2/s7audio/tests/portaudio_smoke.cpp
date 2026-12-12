// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include <s7/audio.hpp>
#include <portaudio.h>
#include <cassert>
#include <stdexcept>
#include <cstring>
#include <iostream>
#include <array>
#include <fstream>
namespace s7::audio { std::unique_ptr<hardware::Provider> portaudio_provider(); }
namespace {
struct FakeStream {PaStreamCallback* callback;void* user;bool stopped=true;PaStreamInfo info;};
FakeStream* active=nullptr;int initialized=0,opened=0;bool wrong_rate=false; bool native_active=false;
int device_count = 1;
double requested_input_latency{}, requested_output_latency{};
FakeStream& get(PaStream* s){return *reinterpret_cast<FakeStream*>(s);}
const PaDeviceInfo device{2,"Fake audio only",0,2,2,0.001,0.001,0.01,0.01,48000};
PaHostApiInfo host{1,paInDevelopment,"Fake host",1,0,0};
template<class F>void rejects(F f){bool bad=false;try{f();}catch(const std::exception&){bad=true;}assert(bad);}
s7::hardware::Request request(s7::hardware::Direction d){s7::hardware::Request r;r.backend="portaudio";r.direction=d;r.type=s7::SignalType::I16;r.channels={"0","1"};r.block_frames=4;r.queue_frames=8;return r;}
}
// This executable compiles the production adapter against these fake API
// functions, and never links libportaudio or opens an OS audio device.
extern "C" {
PaError Pa_Initialize(){++initialized;return paNoError;}
PaError Pa_Terminate(){--initialized;return paNoError;}
const char* Pa_GetErrorText(PaError){return "fake error";}
PaDeviceIndex Pa_GetDeviceCount(){return device_count;}
PaDeviceIndex Pa_GetDefaultInputDevice(){return 0;}
PaDeviceIndex Pa_GetDefaultOutputDevice(){return 0;}
const PaDeviceInfo* Pa_GetDeviceInfo(PaDeviceIndex i){return i>=0 && i<device_count?&device:nullptr;}
const PaHostApiInfo* Pa_GetHostApiInfo(PaHostApiIndex i){return i==0?&host:nullptr;}
PaError Pa_IsFormatSupported(const PaStreamParameters* in,const PaStreamParameters* out,double rate){
    const auto* p=in?in:out;assert(p); if (in && out) assert(in->device == out->device);
    return p->sampleFormat==paInt16 && rate==48000?paFormatIsSupported:paSampleFormatNotSupported;
}
PaError Pa_OpenStream(PaStream** result,const PaStreamParameters* in,const PaStreamParameters* out,double rate,
                      unsigned long frames,PaStreamFlags flags,PaStreamCallback* callback,void* user){
    assert(in || out);
    requested_input_latency = in ? in->suggestedLatency : 0;
    requested_output_latency = out ? out->suggestedLatency : 0;
    assert(frames==4 && flags==(paClipOff|paDitherOff));
    auto* stream=new FakeStream{callback,user,true,{1,0.001,0.001,rate+(wrong_rate?1:0)}};
    *result=reinterpret_cast<PaStream*>(stream);active=stream;++opened;return paNoError;
}
PaError Pa_CloseStream(PaStream* s){if(active==&get(s))active=nullptr;delete &get(s);--opened;return paNoError;}
const PaStreamInfo* Pa_GetStreamInfo(PaStream* s){return &get(s).info;}
PaError Pa_StartStream(PaStream* s){get(s).stopped=false;native_active=true;return paNoError;}
PaError Pa_IsStreamActive(PaStream*){return native_active?1:0;}
PaError Pa_IsStreamStopped(PaStream* s){return get(s).stopped?1:0;}
PaError Pa_AbortStream(PaStream* s){get(s).stopped=true;return paNoError;}
}
int main(int argc, char** argv){
    assert(argc == 2);
    using namespace s7;using namespace s7::hardware;
    auto provider=audio::portaudio_provider();assert(initialized==0);
    const auto devices=provider->devices();assert(devices.size()==1 && devices[0].capture==Support::Supported && initialized==0);
    {
        auto r=request(Direction::Capture);auto stream=provider->prepare(r);assert(initialized==1 && active->stopped);
        assert(stream->start(Deadline::max())==Status::Ok);assert(!active->stopped);
        std::int16_t values[]={1,2,3,4,5,6};PaStreamCallbackTimeInfo time{};
        active->callback(values,nullptr,3,&time,0,active->user);Buffer b(16);
        auto result=stream->read(b.bytes(),3,Deadline::max());assert(result.frames==3 && result.status==Status::Ok && !result.time);
        assert(std::memcmp(b.bytes().data(),values,sizeof(values))==0);
        active->callback(values,nullptr,3,&time,paInputOverflow,active->user);
        result=stream->read(b.bytes(),4,Deadline::max());assert(result.frames==0 && result.status==Status::Overflow);
    }
    assert(initialized==0 && opened==0);
    {
        auto r=request(Direction::Playback);auto stream=provider->prepare(r);assert(stream->descriptor().startup_prefill_frames==8);
        std::int16_t values[]={1,2,3,4,5,6,7,8};auto b=std::as_bytes(std::span(values));assert(stream->write(b,4,Deadline::max()).frames==4);
        assert(stream->start(Deadline::max())==Status::Ok);std::int16_t output[12];PaStreamCallbackTimeInfo time{};
        active->callback(nullptr,output,6,&time,0,active->user);assert(std::memcmp(output,values,sizeof(values))==0);
        for(int i=8;i<12;++i)assert(output[i]==0);
        assert(stream->emergency_output_frames()==2);
        assert(stream->write(b,4,Deadline::max()).status==Status::Underflow);
    }
    {
        auto stream = provider->prepare(request(Direction::Playback));
        auto& playback = dynamic_cast<FinitePlayback&>(*stream);
        playback.set_frame_limit(3);
        const std::int16_t tail[] = {1,-1,2,-2,3,-3};
        assert(stream->write(std::as_bytes(std::span(tail)),3,Deadline::max()).frames == 3);
        assert(stream->start(Deadline::max())==Status::Ok);
        std::int16_t output[8];
        PaStreamCallbackTimeInfo time{};
        assert(active->callback(nullptr,output,4,&time,0,active->user) == paComplete);
        assert(std::equal(std::begin(tail),std::end(tail),output));
        assert(output[6]==0 && output[7]==0 && stream->emergency_output_frames()==0);
        assert(playback.drain_playback(std::chrono::steady_clock::now(),{}).status == Status::Timeout);
        native_active = false;
        assert(playback.drain_playback(Deadline::max(),{}).status == Status::Ok);
    }
    {
        host.type = paALSA;
        auto stream = provider->prepare(request(Direction::Playback));
        auto& playback = dynamic_cast<FinitePlayback&>(*stream);
        playback.set_frame_limit(3);
        const std::int16_t tail[] = {21,-21,22,-22,23,-23};
        assert(stream->write(std::as_bytes(std::span(tail)),3,Deadline::max()).frames == 3);
        assert(stream->start(Deadline::max())==Status::Ok);
        std::int16_t output[8];
        PaStreamCallbackTimeInfo time{0, 10, 10.02};
        assert(active->callback(nullptr,output,4,&time,0,active->user) == paContinue);
        assert(std::equal(std::begin(tail),std::end(tail),output));
        time.currentTime = time.outputBufferDacTime;
        assert(active->callback(nullptr,output,4,&time,0,active->user) == paContinue);
        assert(std::ranges::all_of(output, [](auto value) { return value == 0; }));
        assert(playback.drain_playback(std::chrono::steady_clock::now(),{}).status == Status::Timeout);
        time.currentTime += 4./48000;
        assert(active->callback(nullptr,output,4,&time,0,active->user) == paComplete);
        assert(stream->emergency_output_frames() == 0);
        native_active = false;
        assert(playback.drain_playback(Deadline::max(),{}).status == Status::Ok);
        host.type = paInDevelopment;
    }
    {
        host.type = paJACK;
        auto stream = provider->prepare(request(Direction::Playback));
        const std::int16_t samples[] = {1,-1,2,-2,3,-3,4,-4};
        auto bytes = std::as_bytes(std::span(samples));
        assert(stream->write(bytes,4,Deadline::max()).frames == 4);
        assert(stream->start(Deadline::max())==Status::Ok);
        std::int16_t output[8];
        PaStreamCallbackTimeInfo time{};
        active->callback(nullptr,output,4,&time,paOutputUnderflow,active->user);
        assert(std::equal(std::begin(samples),std::end(samples),output));
        assert(stream->write(bytes,4,Deadline::max()).status == Status::Ok);
        active->callback(nullptr,output,4,&time,paOutputUnderflow,active->user);
        assert(stream->write(bytes,4,Deadline::max()).status == Status::Underflow);
        host.type = paInDevelopment;
    }
    {
        auto r=request(Direction::Playback);
        r.options={{"underrun","rebuffer"}};
        auto stream=provider->prepare(r);
        std::int16_t values[]={1,2,3,4,5,6,7,8};
        auto b=std::as_bytes(std::span(values));
        assert(stream->write(b,4,Deadline::max()).frames==4);
        assert(stream->start(Deadline::max())==Status::Ok);
        std::int16_t output[8];
        PaStreamCallbackTimeInfo time{};
        active->callback(nullptr,output,4,&time,paOutputUnderflow,active->user);
        assert(std::memcmp(output,values,sizeof(values))==0);
        active->callback(nullptr,output,4,&time,paOutputUnderflow,active->user);
        for (const auto value:output) assert(value==0);
        assert(stream->emergency_output_frames()==4);
        assert(stream->write(b,4,Deadline::max()).status==Status::Ok);
        active->callback(nullptr,output,4,&time,0,active->user);
        assert(std::memcmp(output,values,sizeof(values))==0);
    }
    {
        auto r = request(Direction::Capture);
        r.options["latency_frames"] = "64";
        auto stream = provider->prepare(r);
        assert(requested_input_latency == 64.0 / 48000.0);
        stream.reset();
        for (const auto invalid : {"0", "-1", "64ms"}) {
            r.options["latency_frames"] = invalid;
            rejects([&]{ provider->prepare(r); });
        }
    }
    {
        auto r = request(Direction::Capture);
        r.device = "name:" + devices.front().label;
        assert(provider->prepare(r)->descriptor().actual.device == r.device);
        device_count = 2;
        rejects([&]{ provider->prepare(r); });
        device_count = 1;
        r.device = "name:Fake host: missing";
        rejects([&]{ provider->prepare(r); });
    }
    auto& duplex = dynamic_cast<DuplexProvider&>(*provider);
    {
        auto out = request(Direction::Playback);
        out.block_frames = out.queue_frames = 2;
        rejects([&]{ duplex.prepare_duplex(request(Direction::Capture), out); });
        assert(initialized == 0 && opened == 0);
    }
    {
        auto in = request(Direction::Capture);
        auto out = request(Direction::Playback);
        in.options["latency_frames"] = "32";
        out.options["latency_frames"] = "64";
        auto pair = duplex.prepare_duplex(in, out);
        assert(requested_input_latency == 32.0 / 48000.0 && requested_output_latency == 64.0 / 48000.0);
    }
    using Frame = std::array<std::int16_t, 2>;
    std::ifstream pcm(argv[1]);
    std::vector<Frame> samples;
    Frame frame{};
    while (pcm >> frame[0] >> frame[1]) samples.push_back(frame);
    assert(samples.size() == 17);
    for (const auto quantum : {2u, 3u, 4u}) {
        auto pair = duplex.prepare_duplex(request(Direction::Capture), request(Direction::Playback));
        assert(opened == 1 && pair.capture->descriptor().session_id == pair.playback->descriptor().session_id);
        duplex.set_frame_limit(samples.size());
        assert(pair.playback->start(Deadline::max())==Status::Ok);
        assert(active->stopped);
        assert(pair.capture->start(Deadline::max())==Status::Ok);
        std::vector<Frame> output;
        for (std::size_t begin = 0; ; begin += quantum) {
            std::array<Frame, 4> in{}, out{};
            const auto count = begin < samples.size() ? std::min<std::size_t>(quantum, samples.size()-begin) : 0;
            if (count) std::copy_n(samples.data()+begin, count, in.data());
            const auto result = active->callback(in.data(), out.data(), quantum, nullptr, 0, active->user);
            output.insert(output.end(), out.begin(), out.begin()+quantum);
            if (count) {
                auto bytes = std::as_writable_bytes(std::span(in));
                assert(pair.capture->read(bytes, count, Deadline::max()).frames == count);
                assert(pair.playback->write(bytes, count, Deadline::max()).frames == count);
            }
            if (result == paComplete) break;
            assert(result == paContinue && begin < 32);
        }
        assert(output.size() >= 8 + samples.size());
        for (std::size_t i=0; i<output.size(); ++i)
            assert(output[i] == (i>=8 && i<8+samples.size() ? samples[i-8] : Frame{}));
        assert(pair.playback->emergency_output_frames() == 0);
        assert(duplex.drain_playback(std::chrono::steady_clock::now(), {}).status == Status::Timeout);
        native_active = false; // The host finishes playing the final callback buffer.
        assert(duplex.drain_playback(Deadline::max(), {}).status == Status::Ok);
    }
    {
        // ALSA drops queued PCM on paComplete: the duplex session keeps the
        // stream running until the host clock passes the final frames.
        host.type = paALSA;
        auto pair = duplex.prepare_duplex(request(Direction::Capture), request(Direction::Playback));
        duplex.set_frame_limit(4);
        assert(pair.playback->start(Deadline::max())==Status::Ok);
        assert(pair.capture->start(Deadline::max())==Status::Ok);
        std::array<Frame, 4> in{}, out{};
        PaStreamCallbackTimeInfo time{0, 10, 10.02};
        std::copy_n(samples.data(), 4, in.data());
        assert(active->callback(in.data(), out.data(), 4, &time, 0, active->user) == paContinue);
        auto bytes = std::as_writable_bytes(std::span(in));
        assert(pair.capture->read(bytes, 4, Deadline::max()).frames == 4);
        assert(pair.playback->write(bytes, 4, Deadline::max()).frames == 4);
        assert(active->callback(nullptr, out.data(), 4, &time, 0, active->user) == paContinue); // Startup silence.
        // The final frames are written; DAC time 10.02 + 4/48000 is still ahead.
        assert(active->callback(nullptr, out.data(), 4, &time, 0, active->user) == paContinue);
        assert(std::equal(out.begin(), out.end(), samples.begin()));
        time.currentTime = 10.02;
        assert(active->callback(nullptr, out.data(), 4, &time, 0, active->user) == paContinue);
        assert(std::ranges::all_of(out, [](const Frame& f) { return f == Frame{}; }));
        assert(duplex.drain_playback(std::chrono::steady_clock::now(), {}).status == Status::Timeout);
        time.currentTime = 10.03;
        assert(active->callback(nullptr, out.data(), 4, &time, 0, active->user) == paComplete);
        native_active = false;
        assert(duplex.drain_playback(Deadline::max(), {}).status == Status::Ok);
        host.type = paInDevelopment;
    }
    {
        // Missing host timing at completion is a backend fault, not a guess.
        host.type = paALSA;
        auto pair = duplex.prepare_duplex(request(Direction::Capture), request(Direction::Playback));
        duplex.set_frame_limit(1);
        assert(pair.playback->start(Deadline::max())==Status::Ok);
        assert(pair.capture->start(Deadline::max())==Status::Ok);
        std::array<Frame, 4> out{};
        auto first = samples[0];
        assert(active->callback(&first, out.data(), 1, nullptr, 0, active->user) == paContinue);
        auto bytes = std::as_writable_bytes(std::span(&first, 1));
        assert(pair.capture->read(bytes, 1, Deadline::max()).frames == 1);
        assert(pair.playback->write(bytes, 1, Deadline::max()).frames == 1);
        for (int i = 0; i < 7; ++i) // The remaining startup silence.
            assert(active->callback(nullptr, out.data(), 1, nullptr, 0, active->user) == paContinue);
        assert(active->callback(nullptr, out.data(), 1, nullptr, 0, active->user) == paAbort);
        assert(duplex.drain_playback(Deadline::max(), {}).status == Status::BackendError);
        host.type = paInDevelopment;
    }
    for (const auto timed_host : {paALSA, paWASAPI}) {
        // A lasting input timestamp shift that PortAudio did not flag (a
        // dropped input period) faults on ALSA, where the check is measured.
        // Other hosts' timestamps are not qualified for it: no fault there.
        host.type = timed_host;
        auto pair = duplex.prepare_duplex(request(Direction::Capture), request(Direction::Playback));
        duplex.set_frame_limit(4 * 200);
        assert(pair.playback->start(Deadline::max())==Status::Ok);
        assert(pair.capture->start(Deadline::max())==Status::Ok);
        std::array<Frame, 4> in{}, out{};
        int result = paContinue;
        std::size_t n = 0;
        for (; n < 200; ++n) {
            const double jitter = n % 2 ? 40.0 : -40.0; // A coarse device pointer.
            const double shift = n >= 100 ? 64.0 : 0.0;
            PaStreamCallbackTimeInfo time{1.0 + (static_cast<double>(n) * 4 + jitter + shift) / 48000, 0, 0};
            in.fill(samples[n % samples.size()]);
            result = active->callback(in.data(), out.data(), 4, &time, 0, active->user);
            if (result != paContinue) break;
            auto bytes = std::as_writable_bytes(std::span(in));
            assert(pair.capture->read(bytes, 4, Deadline::max()).frames == 4);
            assert(pair.playback->write(bytes, 4, Deadline::max()).frames == 4);
        }
        if (timed_host == paALSA) {
            assert(result == paAbort && n >= 100 && n < 164);
            const auto fault = duplex.drain_playback(Deadline::max(), {});
            assert(fault.status == Status::ContinuityLost && fault.native_error == 256);
        } else {
            assert(n == 200 && duplex.drain_playback(std::chrono::steady_clock::now(), {}).status == Status::Timeout);
        }
        host.type = paInDevelopment;
    }
    for (const auto flags : {paOutputUnderflow, paOutputOverflow, paInputUnderflow, paInputOverflow}) {
        auto pair = duplex.prepare_duplex(request(Direction::Capture), request(Direction::Playback));
        duplex.set_frame_limit(12);
        assert(pair.playback->start(Deadline::max())==Status::Ok);
        assert(pair.capture->start(Deadline::max())==Status::Ok);
        Frame out{};
        assert(active->callback(samples.data(), &out, 1, nullptr, flags, active->user) == paAbort);
        const auto fault = duplex.drain_playback(Deadline::max(), {});
        const auto expected = flags == paOutputUnderflow ? Status::Underflow :
                              flags == paInputOverflow ? Status::Overflow : Status::ContinuityLost;
        assert(fault.status == expected && fault.native_error == static_cast<int>(flags));
    }
    {
        auto pair = duplex.prepare_duplex(request(Direction::Capture), request(Direction::Playback));
        duplex.set_frame_limit(1);
        assert(pair.playback->start(Deadline::max())==Status::Ok);
        assert(pair.capture->start(Deadline::max())==Status::Ok);
        Frame output[4]{};
        for (int i = 0; i < 2; ++i)
            assert(active->callback(samples.data(), output, 4, nullptr, 0, active->user) == paContinue);
        // Input is finished. The worker missed its first output deadline.
        assert(active->callback(nullptr, output, 4, nullptr, 0, active->user) == paAbort);
        assert(pair.playback->emergency_output_frames() == 1);
        assert(duplex.drain_playback(Deadline::max(), {}).status == Status::Underflow);
    }
    assert(initialized==0 && opened==0);wrong_rate=true;
    rejects([&]{duplex.prepare_duplex(request(Direction::Capture), request(Direction::Playback));});
    assert(initialized == 0 && opened == 0);
    rejects([&]{provider->prepare(request(Direction::Capture));});assert(initialized==0 && opened==0);wrong_rate=false;
    auto bad=request(Direction::Capture);bad.channels={"1","0"};rejects([&]{provider->prepare(bad);});assert(initialized==0);
    // An absent device names its direction and selector, not a bare "unavailable".
    for (const auto direction : {Direction::Capture, Direction::Playback}) {
        auto absent=request(direction);absent.device="7";std::string message;
        try{provider->prepare(absent);}catch(const std::invalid_argument& e){message=e.what();}
        const std::string expected=std::string("PortAudio ")+(direction==Direction::Capture?"input":"output")+" device unavailable: 7";
        assert(message==expected);assert(initialized==0 && opened==0);
    }
    std::cout<<"production PortAudio adapter passed fake API lifecycle, callbacks, rate readback and cleanup tests\n";
}
