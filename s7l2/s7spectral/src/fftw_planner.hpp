// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: MIT-0
#pragma once

#include <mutex>

namespace s7spectral::detail {
// FFTW shares planner state across all transforms of the same precision.
// Independent plans execute without this lock.
inline std::mutex planner_mutex;
}
