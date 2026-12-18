// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include <s7/hardware.hpp>
#include <filesystem>
namespace s7::hardware {
// Provider ABI v2 uses the installed C++ SDK/compiler ABI. It is independent
// of the element-plugin ABI. Export a factory returning an uninitialized
// Provider, or nullptr for an unrecognized backend. Exceptions may propagate.
// v2 gives Stream::do_start a deadline and a stop token; v1 modules are refused.
using ProviderFactoryV2 = Provider* (*)(const char* backend);
class ProviderModule {
public:
    explicit ProviderModule(const std::filesystem::path&);
    std::unique_ptr<Provider> create(std::string_view backend) const;
private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

class ProviderModules {
public:
    explicit ProviderModules(std::span<const std::filesystem::path> paths);
    std::unique_ptr<Provider> create(std::string_view backend);
private:
    std::vector<std::filesystem::path> paths_;
    std::vector<ProviderModule> modules_;
};

// Explicit libraries come first, followed by S7_HARDWARE_PROVIDER_PATH
// (colon-separated on Unix, semicolon-separated on Windows).
std::vector<std::filesystem::path> provider_library_paths(std::vector<std::filesystem::path> explicit_paths = {});
} // namespace s7::hardware
// Export from an external module:
// extern "C" s7::hardware::Provider* s7_hardware_provider_v2(const char* backend);
