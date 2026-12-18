// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

namespace s7 {
// Optional capability of elements with externally visible buffered output.
class BufferedOutput {
public:
    virtual ~BufferedOutput() = default;
    virtual void flush() = 0;
};
} // namespace s7
