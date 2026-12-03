// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#pragma once
#include <s7/element_registry.hpp>

namespace s7video {
std::unique_ptr<s7::Element> make_packed_source(const s7::ElementCreationContext&);
}
