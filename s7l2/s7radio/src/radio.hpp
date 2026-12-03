// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
namespace s7 {
class ElementRegistry;
namespace radio {
void register_mode_s_decoder(ElementRegistry& registry);
void register_elements(ElementRegistry& registry);
}
}
