// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include <s7/metadata_json.hpp>
#include <s7/element_registry.hpp>

namespace s7::io {
void register_wav_elements(ElementRegistry&, const ElementMetadataLibrary&);
}
