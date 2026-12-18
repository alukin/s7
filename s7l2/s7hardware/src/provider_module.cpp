// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <s7/hardware_plugin.hpp>
#include <s7/platform.hpp>
#include <cstdlib>
namespace s7::hardware {
struct ProviderModule::Impl {
    void* library{};
    ProviderFactoryV2 factory{};
    ~Impl() { if (library) platform::close_library(library); }
};
namespace {
class ModuleStream : public Stream {
public:
    ModuleStream(std::shared_ptr<void> code,std::unique_ptr<Stream> s)
        : Stream(s->descriptor()),code_(std::move(code)),stream_(std::move(s)) {}
    ~ModuleStream() override { stop(); }
    void cancel() noexcept override { Stream::cancel(); stream_->cancel(); }
    std::uint64_t emergency_output_frames() const noexcept override { return stream_->emergency_output_frames(); }
protected:
    Status do_start(Deadline d, std::stop_token st) override { return stream_->start(d, st); }
    void do_stop() noexcept override { stream_->stop(); }
    Transfer do_read(std::span<std::byte> b,std::size_t n,Deadline d,std::stop_token st) override {
        return stream_->read(b,n,d,st);
    }
    Transfer do_write(std::span<const std::byte> b,std::size_t n,Deadline d,std::stop_token st) override { return stream_->write(b,n,d,st); }
private:
    std::shared_ptr<void> code_; // Destroy stream before unloading its code.
    std::unique_ptr<Stream> stream_;
};
class ModulePlaybackStream final : public ModuleStream, public FinitePlayback {
public:
    ModulePlaybackStream(std::shared_ptr<void> code, std::unique_ptr<Stream> stream, FinitePlayback& playback)
        : ModuleStream(std::move(code), std::move(stream)), playback_(playback) {}
    void set_frame_limit(std::uint64_t frames) override { playback_.set_frame_limit(frames); }
    DrainResult drain_playback(Deadline deadline, std::stop_token stop) override {
        return playback_.drain_playback(deadline, stop);
    }
private:
    FinitePlayback& playback_;
};
class ModuleProvider : public Provider {
public:
    ModuleProvider(std::shared_ptr<void> code,std::unique_ptr<Provider> p) : code_(std::move(code)),provider_(std::move(p)) {}
    std::string_view id() const noexcept override { return provider_->id(); }
    std::vector<DeviceInfo> devices() override { return provider_->devices(); }
    std::unique_ptr<Stream> prepare(const Request& r) override {
        auto stream=provider_->prepare(r);
        if (!stream) throw std::runtime_error("external provider returned no stream");
        if (auto* playback = dynamic_cast<FinitePlayback*>(stream.get()))
            return std::make_unique<ModulePlaybackStream>(code_, std::move(stream), *playback);
        return std::make_unique<ModuleStream>(code_,std::move(stream));
    }
protected:
    std::shared_ptr<void> code_;
    std::unique_ptr<Provider> provider_;
};
class ModuleDuplexProvider final : public ModuleProvider, public DuplexProvider {
public:
    using ModuleProvider::ModuleProvider;
    DuplexStreams prepare_duplex(const Request& capture, const Request& playback) override {
        auto pair = dynamic_cast<DuplexProvider&>(*provider_).prepare_duplex(capture, playback);
        if (!pair.capture || !pair.playback) throw std::runtime_error("external duplex provider returned incomplete endpoints");
        return {std::make_unique<ModuleStream>(code_, std::move(pair.capture)),
                std::make_unique<ModuleStream>(code_, std::move(pair.playback))};
    }
    void set_frame_limit(std::uint64_t frames) override {
        dynamic_cast<DuplexProvider&>(*provider_).set_frame_limit(frames);
    }
    DrainResult drain_playback(Deadline deadline, std::stop_token stop) override {
        return dynamic_cast<DuplexProvider&>(*provider_).drain_playback(deadline, stop);
    }
};
}
ProviderModule::ProviderModule(const std::filesystem::path& path) : impl_(std::make_shared<Impl>()) {
    std::string error; impl_->library=platform::open_library(path,error);
    if (!impl_->library) throw std::runtime_error("hardware provider load failed: "+error);
    impl_->factory=reinterpret_cast<ProviderFactoryV2>(platform::library_symbol(impl_->library,"s7_hardware_provider_v2"));
    if (!impl_->factory && platform::library_symbol(impl_->library,"s7_hardware_provider_v1"))
        throw std::invalid_argument("hardware provider exports only ABI v1; rebuild it against this S7 SDK");
    if (!impl_->factory) throw std::invalid_argument("hardware provider does not export ABI v2 factory");
}
std::unique_ptr<Provider> ProviderModule::create(std::string_view backend) const {
    auto p=std::unique_ptr<Provider>(impl_->factory(std::string(backend).c_str()));
    if (!p) return {};
    if (dynamic_cast<DuplexProvider*>(p.get())) return std::make_unique<ModuleDuplexProvider>(impl_,std::move(p));
    return std::make_unique<ModuleProvider>(impl_,std::move(p));
}

ProviderModules::ProviderModules(std::span<const std::filesystem::path> paths)
    : paths_(paths.begin(), paths.end()) {}

std::unique_ptr<Provider> ProviderModules::create(std::string_view backend) {
    for (const auto& module : modules_) {
        if (auto provider = module.create(backend)) return provider;
    }
    // Discover libraries in precedence order. A matching provider does not
    // depend on any fallback library later in the search path.
    for (auto index = modules_.size(); index < paths_.size(); ++index) {
        auto& module = modules_.emplace_back(paths_[index]);
        if (auto provider = module.create(backend)) return provider;
    }
    return nullptr;
}

std::vector<std::filesystem::path> provider_library_paths(std::vector<std::filesystem::path> paths) {
    const auto* env = std::getenv("S7_HARDWARE_PROVIDER_PATH");
    if (!env) return paths;
#if defined(_WIN32)
    constexpr char separator = ';';
#else
    constexpr char separator = ':';
#endif
    std::string_view remaining(env);
    while (!remaining.empty()) {
        const auto end = remaining.find(separator);
        const auto path = remaining.substr(0, end);
        if (!path.empty()) paths.emplace_back(path);
        if (end == std::string_view::npos) break;
        remaining.remove_prefix(end + 1);
    }
    return paths;
}
} // namespace s7::hardware
