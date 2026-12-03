// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <s7/runtime.hpp>

#include <cstring>
#include <limits>
#include <stdexcept>
#include <unordered_set>

namespace s7 {

struct NodeRuntime::RoundTrip {
    DomainState send, receive;
    struct Output { void* address; std::size_t bytes; };
    std::vector<Output> outputs;
    std::vector<std::byte> history;
    std::size_t stride{}, capacity{};
    bool busy{}, faulted{};

    void copy_outputs(std::size_t frame, bool save) {
        if (outputs.empty()) return;
        auto* position = history.data() + stride * frame;
        for (const auto& output : outputs) {
            if (save) std::memcpy(position, output.address, output.bytes);
            else std::memcpy(output.address, position, output.bytes);
            position += output.bytes;
        }
    }
};

void NodeRuntime::configure_round_trip(const Element& capture, const Element& send,
                                      const Element& receive, const Element& playback, std::size_t block_frames)
{
    if (step_count_ || !block_frames || domains_.size() != 1 || domains_.front().round_trip)
        throw std::invalid_argument("Round trip requires a fresh, single-rate graph and a positive block size");
    const auto& domain = domains_.front();
    if (!domain.trapezoids.empty() || !domain.coupled_stages.empty() || !domain.array_outputs.empty())
        throw std::invalid_argument("Round trip requires scalar audio processing without coupled integration");

    std::unordered_map<const void*, const Element*> producers;
    for (const auto& [id, e] : graph_.elements) {
        if (e->has_array_ports() || e->input_count() != e->input_bindings_.size())
            throw std::invalid_argument("Cannot trace scalar round-trip inputs of " + id);
        for (const auto& port : e->output_ports()) {
            const auto [it, inserted] = producers.emplace(port.value_ptr, e.get());
            if (!inserted && it->second != e.get())
                throw std::invalid_argument("Round-trip elements share output storage: " + id);
        }
    }
    std::unordered_set<const Element*> boundaries{&capture, &send, &receive, &playback};
    if (boundaries.size() != 4) throw std::invalid_argument("Round-trip boundaries must be distinct");
    for (const auto& [id, element] : graph_.elements) boundaries.erase(element.get());
    if (!boundaries.empty()) throw std::invalid_argument("Round-trip boundary is outside the graph");
    const auto ancestors = [&](const Element& end) {
        std::unordered_set<const Element*> seen;
        std::vector<const Element*> pending{&end};
        while (!pending.empty()) {
            const auto* e = pending.back();
            pending.pop_back();
            if (!seen.insert(e).second) continue;
            for (auto* input : e->input_bindings_) {
                const auto it = producers.find(input);
                if (it == producers.end()) throw std::invalid_argument("Unresolved round-trip input");
                pending.push_back(it->second);
            }
        }
        return seen;
    };
    const auto first = ancestors(send);
    if (!first.contains(&capture) || first.contains(&receive) || first.contains(&playback) ||
        !ancestors(playback).contains(&receive))
        throw std::invalid_argument("Round trip requires capture to feed send independently of receive, and receive to feed playback");

    auto plan = std::make_shared<RoundTrip>();
    plan->send.rate = plan->receive.rate = domain.rate;
    for (auto* e : domain.causal)
        (first.contains(e) ? plan->send : plan->receive).causal.push_back(e);
    for (auto* e : domain.memory)
        (first.contains(e) ? plan->send : plan->receive).memory.push_back(e);
    // Slot zero holds the publication before the block. Later slots preserve
    // each sender sample for downstream wires, coherent probes and rollback.
    constexpr std::size_t limit = 32 * 1024 * 1024;
    for (const auto* e : first) {
        for (const auto& port : e->output_ports()) {
            const auto bytes = signal_type_info(port.type).storage_bytes;
            if (bytes > limit - plan->stride) throw std::invalid_argument("Round-trip history exceeds 32 MiB");
            plan->outputs.push_back({port.value_ptr, bytes});
            plan->stride += bytes;
        }
    }
    if (!plan->stride || block_frames >= limit / plan->stride)
        throw std::invalid_argument("Round-trip history exceeds capacity");
    plan->capacity = block_frames;
    plan->history.resize((block_frames + 1) * plan->stride);
    build_domain(plan->send);
    build_domain(plan->receive);
    domains_.front().round_trip = std::move(plan);
}

void NodeRuntime::step_block(std::size_t frames, const std::function<void(std::uint64_t)>& committed)
{
    auto* plan = domains_.size() == 1 ? domains_.front().round_trip.get() : nullptr;
    if (!plan) {
        for (std::size_t i = 0; i < frames; ++i) {
            step();
            if (committed) committed(step_count_);
        }
        return;
    }
    if (plan->busy || plan->faulted) throw std::logic_error("Round-trip run is active or faulted");
    if (frames > plan->capacity || frames > std::numeric_limits<std::size_t>::max() - step_count_)
        throw std::invalid_argument("Round-trip block exceeds capacity");
    if (model_time_rate_) static_cast<void>(model_time_rate_->step_time_ns(step_count_ + frames));
    stepping_thread_.store(std::this_thread::get_id());
    plan->busy = true;
    std::size_t published = 0;
    DomainState* evaluating = nullptr;
    plan->copy_outputs(0, true);
    try {
        for (std::size_t i = 1; i <= frames; ++i) {
            evaluating = &plan->send;
            step_domain(*evaluating);
            evaluating = nullptr;
            plan->copy_outputs(i, true);
        }
        for (std::size_t i = 1; i <= frames; ++i) {
            plan->copy_outputs(i, false);
            evaluating = &plan->receive;
            step_domain(*evaluating);
            evaluating = nullptr;
            published = i;
            ++step_count_;
            if (committed) committed(step_count_);
        }
    } catch (...) {
        // step_domain already notified the phase that threw. Notify the other
        // phase as well, including any stream that accepted future samples.
        for (auto* phase : {&plan->send, &plan->receive}) {
            if (phase == evaluating) continue;
            for (auto* e : phase->causal) e->on_step_failure();
            for (auto* e : phase->memory) e->on_step_failure();
        }
        plan->copy_outputs(published, false);
        plan->faulted = true; // An already transmitted prefix cannot be repeated.
        plan->busy = false;
        throw;
    }
    plan->busy = false;
}

} // namespace s7
