// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/io.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool ok,const char* message) {if(!ok) throw std::runtime_error(message);}
template <typename F> void rejects(F f) {
    bool caught=false;
    try {f();} catch(const std::exception&) {caught=true;}
    require(caught,"Invalid recording/configuration must be rejected");
}
struct Temp {
    std::filesystem::path dir=std::filesystem::temp_directory_path()/
        ("s7-replay-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temp() {std::filesystem::create_directory(dir);}
    ~Temp() {std::error_code ec;std::filesystem::remove_all(dir,ec);}
};
template <typename T> T sample(s7::io::RecordedSource<T>& source) {
    source.step();return source.output_ports()[0].template as<T>();
}
template <typename T>
bool same_sample(T actual, T expected) {
    if constexpr (std::is_same_v<T, s7::float128_t>)
        return std::bit_cast<s7::uint128_t>(actual) == std::bit_cast<s7::uint128_t>(expected);
    else if constexpr (std::is_same_v<T, std::complex<s7::float128_t>>)
        return same_sample(actual.real(), expected.real()) && same_sample(actual.imag(), expected.imag());
    else return actual == expected;
}
template <typename T> void playback(const std::filesystem::path& path, s7::io::RecordingFormat kind, T a, T b) {
    using namespace s7::io;
    const bool binary = kind == RecordingFormat::CompactBinary;
    const std::string description="Output \"voltage\"\nΔV [V]";
    {
        RecordingSink<T> sink(path,8,kind,description);
        require(!std::filesystem::exists(path),"Sink construction must not create a file");
        const s7::InputBinding first[]={&a},second[]={&b};
        sink.bind_inputs(first);sink.step();
        sink.bind_inputs(second);sink.step();sink.flush();
    }
    if(binary) require(std::filesystem::file_size(path)==40+description.size()+2*sizeof(T),"Packed binary file size without per-sample indices");
    for(auto behavior : {ReplayEnd::Error,ReplayEnd::Hold,ReplayEnd::Repeat}) {
        RecordedSource<T> source(path,0,kind,behavior);
        require(source.description()==description,"UTF-8 description round trip");
        require(source.has_state(),"Replay has state");
        require(source.declared_rate()==s7::Rate::from_hz(8),"Replay pins its model rate");
        require(same_sample(sample(source), a) && same_sample(sample(source), b), "Replay first and last sample");
        source.on_step_repeats();
        require(same_sample(sample(source), b), "Retry lost the last sample");
        if(behavior==ReplayEnd::Error) rejects([&] {source.step();});
        else for(int n=0;n<10;++n) {
            const auto expected = behavior==ReplayEnd::Hold || n%2 ? b : a;
            require(same_sample(sample(source), expected), "Hold/repeat boundary behavior");
            source.on_step_repeats();
            require(same_sample(sample(source), expected), "Retry changed the held or repeated sample");
        }
    }
    // Registration is idempotent and the actual factory works through the compiler.
    auto& registry=s7::ElementRegistry::instance();
    s7::register_io_elements(registry);s7::register_io_elements(registry);
    s7::Schema schema("recording");
    constexpr auto type=s7::io::detail::SignalTraits<T>::type;
    const auto output_path = path.string() + ".copy";
    const auto encoding = make_recording_format<T>(kind)->name();
    schema.add_element(s7::make_element_spec("replay",*registry.find("RecordedSource"),
        {{"file_path",path.string()},{"type",std::string(s7::signal_type_name(type))},
         {"sample_rate_hz",8},{"format",encoding},{"end_behavior","repeat"}}));
    schema.add_element(s7::make_element_spec("sink", *registry.find("RecordingSink"),
        {{"file_path",output_path},{"sample_rate_hz",8},{"format",encoding}}));
    schema.connect("replay", 0, "sink", 0);
    require(s7::Validator::validate(schema).ok(),"Replay registry schema validates");
    {
        s7::NodeRuntime runtime(s7::Compiler::compile(schema));
        for (int n = 0; n < 6; ++n) {
            runtime.step();
            require(same_sample(runtime.output_of<type>("replay"), n%2 ? b : a), "Replay runtime samples");
        }
    }
    RecordedSource<T> copy(output_path, 8, kind);
    for (int n = 0; n < 6; ++n)
        require(same_sample(sample(copy), n%2 ? b : a), "Inferred sink records every runtime sample");
    if(binary) {
        std::ofstream file(path,std::ios::binary|std::ios::app);file.put('x');file.close();
        rejects([&] {RecordedSource<T> source(path,8,kind);});
    }
}
template <typename T> void text_line_endings(const std::filesystem::path& path) {
    using namespace s7::io;
    constexpr bool real=std::is_same_v<T,s7::RealValue>;
    for(const std::string ending : {"\n","\r\n"}) {
        std::ofstream file(path,std::ios::binary|std::ios::trunc);
        for(const std::string line : {"# s7 gnuplot sample file","# format=gnuplot-text","# version=1",
                                     real ? "# signal=F64" : "# signal=C64", "# rate=8/1",
                                     "# description=\"First\\r\\nSecond\"",
                                     real ? "# columns=sample_index value" : "# columns=sample_index real imag",
                                     real ? "0 1.25" : "0 1.25 -2.5", real ? "1 -3.5" : "1 -3.5 4.75"})
            file<<line<<ending;
        file.close();
        RecordedSource<T> source(path,0,RecordingFormat::Gnuplot,ReplayEnd::Repeat);
        require(source.description()=="First\r\nSecond","Line delimiters must not change escaped description content");
        require(source.declared_rate()==s7::Rate::from_hz(8),"Text newline fixture rate");
        for(int n=0;n<4;++n) {
            if constexpr(real) require(sample(source)==(n%2 ? -3.5 : 1.25),"LF/CRLF real playback");
            else require(sample(source)==(n%2 ? s7::ComplexValue(-3.5,4.75) : s7::ComplexValue(1.25,-2.5)),"LF/CRLF complex playback");
        }
    }
}

void registered_sink(const std::filesystem::path& path) {
    auto& registry=s7::ElementRegistry::instance();
    s7::register_builtin_elements(registry);s7::register_io_elements(registry);
    for (const bool csv : {false, true}) for(const char* type : {"F64","C64"}) {
        {std::ofstream file(path);file<<"keep this during validation";}
        const auto contents=[&] {std::ifstream file(path,std::ios::binary);return std::string(std::istreambuf_iterator<char>(file),{});};
        s7::Schema schema("recording_sink");
        schema.add_element(s7::make_element_spec("value",*registry.find("Constant"),{{"type",type},{"value",2}}));
        boost::json::object settings{{"file_path",path.string()},{"sample_rate_hz",8},{"description","Recorded fixture"}};
        if (csv) settings["format"] = "csv";
        schema.add_element(s7::make_element_spec("sink",*registry.find("RecordingSink"), settings));
        schema.connect("value",0,"sink",0);
        require(s7::Validator::validate(schema).ok(),"Recording sink validates and infers its input type");
        require(contents()=="keep this during validation","Validation must not truncate an existing recording");
        {
            s7::NodeRuntime runtime(s7::Compiler::compile(schema));
            require(contents()=="keep this during validation","Compilation must not truncate an existing recording");
            runtime.step();runtime.step();
        }
        const auto encoding = csv ? s7::io::RecordingFormat::Csv : s7::io::RecordingFormat::CompactBinary;
        if(std::string(type)=="F64") {
            s7::io::RealRecordedSource source(path, 0, encoding);
            require(source.declared_rate()==s7::Rate::from_hz(8),"Replay reads header rate");
            require(sample(source)==2&&sample(source)==2,"Registered real sink round trip");
            if (csv) require(contents().contains("sample_index,value\n0,2\n1,2\n"), "CSV real rows");
        } else {
            s7::io::ComplexRecordedSource source(path, 0, encoding);
            require(sample(source)==s7::ComplexValue(2,0)&&sample(source)==s7::ComplexValue(2,0),"Registered complex sink round trip");
            if (csv) require(contents().contains("sample_index,real,imag\n0,2,0\n1,2,0\n"), "CSV complex rows");
        }
    }
}

class RejectOnce final : public s7::Element {
public:
    RejectOnce() : Element("RejectOnce", true) {
        register_input(0, "in", s7::SignalType::F64, nullptr);
    }
    void step() override {
        if (reject_) {
            reject_ = false;
            throw std::runtime_error("injected downstream failure");
        }
    }
private:
    bool reject_{true};
};

void retry_recording(const std::filesystem::path& path) {
    using namespace s7::io;
    {
        RealRecordingSink sink(path, 8);
        double value = 1;
        const s7::InputBinding binding = &value;
        sink.bind_inputs(std::span(&binding, 1));
        sink.step();
        value = 2;
        sink.step();
        sink.on_step_repeats();
        rejects([&] { sink.step(); });
    }
    for (bool preloaded : {false, true}) {
        s7::Schema schema("replay retry");
        schema.add_element("source", [=]() -> std::unique_ptr<s7::Element> {
            if (preloaded) return std::make_unique<RealRecordedSource>(path);
            return std::make_unique<RealCompactBinaryFileSource>(path);
        });
        schema.add_element("reject", [] { return std::make_unique<RejectOnce>(); });
        schema.connect("source", 0, "reject", 0);
        s7::NodeRuntime runtime(s7::Compiler::compile(schema));
        rejects([&] { runtime.step(); });
        require(runtime.step_count() == 0, "Failed step advanced model time");
        for (const double expected : {1., 2.}) {
            runtime.step();
            require(runtime.real_output_of("source") == expected, "Retry skipped a recording sample");
        }
        rejects([&] { runtime.step(); }); // The sink wrote exactly two samples.
    }
}

void binary_header(const std::filesystem::path& path) {
    using namespace s7::io;
    // Independent on-disk fixture: v3, F64, header size 41, rate 8/1,
    // description "V", one IEEE-754 little-endian sample 1.25.
    const std::vector<unsigned char> golden={
        'S','7','B','1',3,0,0x0f,0,
        41,0,0,0,0,0,0,0, 8,0,0,0,0,0,0,0,
        1,0,0,0,0,0,0,0, 1,0,0,0,0,0,0,0,
        'V', 0,0,0,0,0,0,0xf4,0x3f};
    {
        RealRecordingSink sink(path,8,RecordingFormat::CompactBinary,"V");
        const double value=1.25;const s7::InputBinding binding[]={&value};
        sink.bind_inputs(binding);sink.step();sink.flush();
    }
    {std::ifstream file(path,std::ios::binary);const std::vector<unsigned char> actual{std::istreambuf_iterator<char>(file),{}};
        require(actual==golden,"Binary writer matches independently specified header and sample bytes");}
    const auto write=[&](const std::vector<unsigned char>& bytes) {
        std::ofstream file(path,std::ios::binary|std::ios::trunc);
        file.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    };
    write(golden);
    {RealRecordedSource source(path);require(sample(source)==1.25&&source.description()=="V","Independent binary fixture decodes");}
    for(std::size_t size=0;size<golden.size();++size) {
        write({golden.begin(),golden.begin()+size});
        rejects([&] {RealRecordedSource source(path);});
    }
    for(std::size_t offset : {0u,4u,5u,6u,8u,16u,24u,32u,40u}) {
        auto bad=golden;bad[offset]=offset==40 ? 0xff : (offset==16||offset==24 ? 0 : 0xff);write(bad);
        rejects([&] {RealRecordedSource source(path);});
    }
    rejects([&] {RealRecordingSink sink(path,8,RecordingFormat::CompactBinary,std::string(1025,'x'));});
}

void binary128_header(const std::filesystem::path& path) {
    using namespace s7;
    using namespace s7::io;
    using Complex = std::complex<float128_t>;
    // 1 + 2^-80 and -0, expressed as independent little-endian binary128 bytes.
    const std::vector<unsigned char> golden{
        'S','7','B','1',3,0,4,1,
        40,0,0,0,0,0,0,0, 8,0,0,0,0,0,0,0,
        1,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,
        0,0,0,0,1,0,0,0, 0,0,0,0,0,0,0xff,0x3f,
        0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0x80
    };
    const Complex expected{1 + math::ldexp(float128_t{1}, -80), -float128_t{}};
    {
        RecordingSink<Complex> sink(path, 8);
        const InputBinding binding[] = {&expected};
        sink.bind_inputs(binding);
        sink.step();
        sink.flush();
    }
    std::ifstream file(path, std::ios::binary);
    const std::vector<unsigned char> actual{std::istreambuf_iterator<char>(file), {}};
    require(actual == golden, "Binary128 recording matches independent wire bytes");
    RecordedSource<Complex> source(path);
    require(same_sample(sample(source), expected), "Binary128 payload decodes the fixture values");
    rejects([&] { RecordedSource<float128_t> mismatched(path); });
}

void invalid(const std::filesystem::path& path) {
    using namespace s7::io;
    rejects([&] {RealRecordedSource missing(path);});
    auto format=make_gnuplot_format<s7::RealValue>(s7::Rate::from_hz(8));
    for(const std::string data : {"", "1 2\n", "0 2\n2 3\n", "0 2 garbage\n", "0 bad\n"}) {
        {std::ofstream file(path);format->write_header(file);file<<data;}
        rejects([&] {RealRecordedSource source(path,0,RecordingFormat::Gnuplot);});
    }
    {std::ofstream file(path);format->write_header(file);format->write_sample(file,0,1);}
    rejects([&] {RealRecordedSource source(path,9,RecordingFormat::Gnuplot);});
    rejects([&] {ComplexRecordedSource source(path,0,RecordingFormat::Gnuplot);});
    RealRecordedSource single(path,8,RecordingFormat::Gnuplot,ReplayEnd::Repeat);
    for(int n=0;n<5;++n) require(sample(single)==1,"Single-sample recording repeats");
}
}
int main() {
    try {
        Temp temp;
        using s7::float128_t;
        using s7::io::RecordingFormat;
        const auto precise = 1 + s7::math::ldexp(float128_t{1}, -80);
        const auto huge = s7::math::ldexp(float128_t{1}, 4096);
        const auto tiny = std::numeric_limits<float128_t>::denorm_min();
        for (const auto kind : {RecordingFormat::CompactBinary, RecordingFormat::Gnuplot, RecordingFormat::Csv}) {
            const auto suffix = std::to_string(static_cast<int>(kind));
            playback<double>(temp.dir/("real" + suffix), kind, 1.25, -3.5);
            playback<s7::ComplexValue>(temp.dir/("complex" + suffix), kind, {1,2}, {-3,4});
            playback<float128_t>(temp.dir/("f128" + suffix), kind, precise, huge);
            playback<std::complex<float128_t>>(temp.dir/("c128" + suffix), kind, {precise, -float128_t{}}, {-huge, tiny});
        }
        registered_sink(temp.dir/"registered.s7bin");
        text_line_endings<s7::RealValue>(temp.dir/"newlines-real.dat");
        text_line_endings<s7::ComplexValue>(temp.dir/"newlines-complex.dat");
        retry_recording(temp.dir/"retry.s7bin");
        binary_header(temp.dir/"header.s7bin");
        binary128_header(temp.dir/"wide-header.s7bin");
        invalid(temp.dir/"invalid.dat");
        std::cout<<"Recording replay: real/complex formats, EOF modes, registry and malformed data passed\n";
    } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
