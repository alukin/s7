// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#pragma once
#include <s7/hardware.hpp>

namespace s7gst {
// Backend "gstreamer": Provider and DuplexProvider. Preparing parses and links
// the saved fragments but changes no pipeline state, so no device opens.
std::unique_ptr<s7::hardware::Provider> make_audio_provider();
}
