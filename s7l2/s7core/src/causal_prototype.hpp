// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <s7/element.hpp>
#include <string>
#include <unordered_map>

namespace s7::detail {
struct PrototypeInfo {
    explicit PrototypeInfo(const Element& element)
        : input_count(element.input_count()), output_count(element.output_count()),
          has_causal_memory(element.has_causal_memory()) {}
    std::size_t input_count;
    std::size_t output_count;
    bool has_causal_memory;
};

using PrototypeMap = std::unordered_map<std::string, PrototypeInfo>;

inline bool feedthrough_edge(const PrototypeInfo& from, const PrototypeInfo& to)
{
    return !from.has_causal_memory && !to.has_causal_memory;
}
} // namespace s7::detail
