// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#pragma once

#include "observation/live_acquisition.hpp"
#include <cmath>

namespace s7studio::analysis {
// Check only the samples and channels used by the transform. Earlier loss
// in the retained history must not invalidate a later contiguous interval.
inline const char* sampleProblem(const observation::LiveFrame& frame, std::size_t first,
                                 std::size_t row, double a, double b)
{
    if (row > first && (frame.steps[row] <= frame.steps[row-1] || frame.steps[row] != frame.steps[row-1]+1))
        return "Analysis requires consecutive steps. The selected interval contains a gap.";
    if (!std::isfinite(a) || !std::isfinite(b))
        return "The selected interval contains nonfinite samples.";
    return nullptr;
}
}
