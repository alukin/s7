#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
if [[ ${1-} == --help || $# != 2 ]]; then
    printf 'Usage: %s S7L2-SOURCE HEADLESS-BUILD\n' "$0"
    [[ ${1-} == --help ]]
    exit
fi
source_dir=$(realpath "$1")
build_dir=$(realpath "$2")
research_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
compiler=$(sed -n 's/^CMAKE_CXX_COMPILER:FILEPATH=//p' "$build_dir/CMakeCache.txt")
if [[ -z "$compiler" ]]; then
    printf 'CMake C++ compiler was not found in %s\n' "$build_dir" >&2
    exit 2
fi
read -r -a flags <<< "$(sed -n 's/^CMAKE_CXX_FLAGS_RELEASE:STRING=//p' "$build_dir/CMakeCache.txt")"
"$compiler" -std=c++26 "${flags[@]}" -I"$source_dir/s7tests" \
    -I"$source_dir/s7core/include" -I"$source_dir/s7observe/include" \
    "$research_dir/trace.cpp" -L"$build_dir/s7observe" -L"$build_dir/s7core" \
    -Wl,-rpath,"$build_dir/s7observe:$build_dir/s7core" \
    -ls7observe -ls7core -lboost_json -o "$build_dir/s7-research-trace"
"$compiler" -std=c++26 "${flags[@]}" "$research_dir/control.cpp" -o "$build_dir/s7-research-control"
