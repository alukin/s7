// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "pipewire_duplex.hpp"

#include <pipewire/pipewire.h>
#include <spa/param/props.h>
#include <spa/pod/iter.h>
#include <spa/pod/parser.h>

#include <cerrno>
#include <optional>
#include <chrono>
#include <stdexcept>
#include <string>

namespace s7::audio {
void initialize_pipewire();
}
namespace s7::audio::detail {
namespace {
// Runs a PipeWire main loop until the core reports seq done, an error, or 1 s.
struct Connection {
    std::unique_ptr<pw_main_loop, decltype(&pw_main_loop_destroy)> loop{pw_main_loop_new(nullptr), pw_main_loop_destroy};
    std::unique_ptr<pw_context, decltype(&pw_context_destroy)> context{nullptr, pw_context_destroy};
    std::unique_ptr<pw_core, decltype(&pw_core_disconnect)> core{nullptr, pw_core_disconnect};
    Connection() {
        initialize_pipewire();
        if (!loop) throw std::runtime_error("PipeWire loop allocation failed");
        context.reset(pw_context_new(pw_main_loop_get_loop(loop.get()), nullptr, 0));
        if (!context) throw std::runtime_error("PipeWire context allocation failed");
        core.reset(pw_context_connect(context.get(), nullptr, 0));
        if (!core) throw std::runtime_error("PipeWire server unavailable");
    }
};
} // namespace

std::vector<std::string> pipewire_clock_names(const std::vector<std::uint32_t>& nodes) {
    Connection c;
    struct Query {
        std::vector<std::string> names;
        int sequence{-1};
        bool complete{}, failed{};
    } q;
    q.names.resize(nodes.size());
    struct Bound {
        Query* query;
        std::size_t index;
        pw_node* node;
        spa_hook hook{};
    };
    auto destroy_registry = [](pw_registry* registry) { pw_proxy_destroy(reinterpret_cast<pw_proxy*>(registry)); };
    auto registry = std::unique_ptr<pw_registry, decltype(destroy_registry)>(
        pw_core_get_registry(c.core.get(), PW_VERSION_REGISTRY, 0), destroy_registry);
    if (!registry) throw std::runtime_error("PipeWire registry unavailable");
    static const auto node_events = [] {
        pw_node_events events{};
        events.version = PW_VERSION_NODE_EVENTS;
        events.param = [](void* data, int, std::uint32_t id, std::uint32_t, std::uint32_t, const spa_pod* param) noexcept {
            auto& b = *static_cast<Bound*>(data);
            if (id != SPA_PARAM_Props || !param) return;
            const auto* prop = spa_pod_find_prop(param, nullptr, SPA_PROP_params);
            if (!prop || !spa_pod_is_struct(&prop->value)) return;
            spa_pod_parser parser;
            spa_pod_frame frame;
            spa_pod_parser_pod(&parser, &prop->value);
            if (spa_pod_parser_push_struct(&parser, &frame) < 0) return;
            for (;;) {
                const char* key{};
                if (spa_pod_parser_get_string(&parser, &key) < 0) break;
                const auto* value = spa_pod_parser_next(&parser);
                if (!value) break;
                const char* text{};
                if (key && std::string_view(key) == "clock.name" && spa_pod_get_string(value, &text) >= 0 && text) try {
                        b.query->names[b.index] = text;
                    } catch (...) {
                        b.query->failed = true;
                    }
            }
        };
        return events;
    }();
    static const auto core_events = [] {
        pw_core_events events{};
        events.version = PW_VERSION_CORE_EVENTS;
        events.done = [](void* data, std::uint32_t id, int seq) {
            auto& s = *static_cast<Query*>(data);
            if (id == PW_ID_CORE && seq == s.sequence) s.complete = true;
        };
        events.error = [](void* data, std::uint32_t id, int, int, const char*) {
            if (id == PW_ID_CORE) static_cast<Query*>(data)->failed = true;
        };
        return events;
    }();
    std::vector<std::unique_ptr<Bound>> bound;
    struct Cleanup {
        std::vector<std::unique_ptr<Bound>>& bound;
        ~Cleanup() {
            for (auto& b : bound) {
                spa_hook_remove(&b->hook);
                pw_proxy_destroy(reinterpret_cast<pw_proxy*>(b->node));
            }
        }
    } cleanup{bound};
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        auto* node = static_cast<pw_node*>(pw_registry_bind(registry.get(), nodes[i], PW_TYPE_INTERFACE_Node,
                                                            PW_VERSION_NODE, 0));
        if (!node) throw std::runtime_error("PipeWire node bind failed");
        bound.push_back(std::make_unique<Bound>(Bound{&q, i, node}));
        pw_node_add_listener(node, &bound.back()->hook, &node_events, bound.back().get());
        pw_node_enum_params(node, 0, SPA_PARAM_Props, 0, UINT32_MAX, nullptr);
    }
    spa_hook core_hook{};
    pw_core_add_listener(c.core.get(), &core_hook, &core_events, &q);
    q.sequence = pw_core_sync(c.core.get(), PW_ID_CORE, 0);
    auto* loop = pw_main_loop_get_loop(c.loop.get());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
    pw_loop_enter(loop);
    while (q.sequence >= 0 && !q.complete && !q.failed && std::chrono::steady_clock::now() < deadline) {
        const auto status = pw_loop_iterate(loop, 30);
        if (status < 0 && status != -EINTR && status != -ETIMEDOUT) break;
    }
    pw_loop_leave(loop);
    spa_hook_remove(&core_hook);
    if (q.failed) throw std::runtime_error("PipeWire node property query failed");
    if (!q.complete) throw std::runtime_error("PipeWire node property query timed out");
    return q.names;
}

// One bounded registry round trip.
std::vector<RegistryObject> pipewire_registry_snapshot() {
    initialize_pipewire();
    std::vector<RegistryObject> objects;
    struct Scan {
        std::vector<RegistryObject>* objects;
        int sequence{-1};
        bool complete{}, failed{};
    } scan{&objects};
    auto loop = std::unique_ptr<pw_main_loop, decltype(&pw_main_loop_destroy)>(pw_main_loop_new(nullptr),
                                                                                 pw_main_loop_destroy);
    if (!loop) throw std::runtime_error("PipeWire loop allocation failed");
    auto* driver = pw_main_loop_get_loop(loop.get());
    auto context = std::unique_ptr<pw_context, decltype(&pw_context_destroy)>(pw_context_new(driver, nullptr, 0),
                                                                               pw_context_destroy);
    if (!context) throw std::runtime_error("PipeWire context allocation failed");
    auto core = std::unique_ptr<pw_core, decltype(&pw_core_disconnect)>(pw_context_connect(context.get(), nullptr, 0),
                                                                         pw_core_disconnect);
    if (!core) throw std::runtime_error("PipeWire server unavailable");
    auto destroy_registry = [](pw_registry* registry) { pw_proxy_destroy(reinterpret_cast<pw_proxy*>(registry)); };
    auto registry = std::unique_ptr<pw_registry, decltype(destroy_registry)>(
        pw_core_get_registry(core.get(), PW_VERSION_REGISTRY, 0), destroy_registry);
    if (!registry) throw std::runtime_error("PipeWire registry unavailable");
    static const auto core_events = [] {
        pw_core_events events{};
        events.version = PW_VERSION_CORE_EVENTS;
        events.done = [](void* data, std::uint32_t id, int seq) {
            auto& s = *static_cast<Scan*>(data);
            if (id == PW_ID_CORE && seq == s.sequence) s.complete = true;
        };
        events.error = [](void* data, std::uint32_t id, int, int, const char*) {
            if (id == PW_ID_CORE) static_cast<Scan*>(data)->failed = true;
        };
        return events;
    }();
    static const auto registry_events = [] {
        pw_registry_events events{};
        events.version = PW_VERSION_REGISTRY_EVENTS;
        events.global = [](void* data, std::uint32_t id, std::uint32_t, const char* type, std::uint32_t,
                           const spa_dict* props) noexcept {
            auto& s = *static_cast<Scan*>(data);
            if (!type || !props) return;
            const bool device = std::string_view(type) == PW_TYPE_INTERFACE_Device;
            if (!device && std::string_view(type) != PW_TYPE_INTERFACE_Node) return;
            const auto property = [props](const char* key) {
                const auto* value = spa_dict_lookup(props, key);
                return std::string(value ? value : "");
            };
            try {
                s.objects->push_back({id, device, property(device ? PW_KEY_DEVICE_NAME : PW_KEY_NODE_NAME),
                                      property(PW_KEY_OBJECT_SERIAL), property(PW_KEY_MEDIA_CLASS),
                                      property(PW_KEY_DEVICE_ID)});
            } catch (...) {
                s.failed = true;
            }
        };
        return events;
    }();
    spa_hook core_hook{}, registry_hook{};
    pw_core_add_listener(core.get(), &core_hook, &core_events, &scan);
    pw_registry_add_listener(registry.get(), &registry_hook, &registry_events, &scan);
    scan.sequence = pw_core_sync(core.get(), PW_ID_CORE, 0);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
    pw_loop_enter(driver);
    while (scan.sequence >= 0 && !scan.complete && !scan.failed && std::chrono::steady_clock::now() < deadline) {
        const auto status = pw_loop_iterate(driver, 30);
        if (status < 0 && status != -EINTR && status != -ETIMEDOUT) break;
    }
    pw_loop_leave(driver);
    spa_hook_remove(&registry_hook);
    spa_hook_remove(&core_hook);
    if (scan.failed) throw std::runtime_error("PipeWire registry lookup failed");
    if (!scan.complete) throw std::runtime_error("PipeWire registry lookup timed out");
    return objects;
}

} // namespace s7::audio::detail
