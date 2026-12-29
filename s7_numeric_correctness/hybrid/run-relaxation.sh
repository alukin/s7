#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

usage() { printf 'Usage: bash %s RELEASE-BUILD NEW-EVIDENCE-DIRECTORY\n' "$0"; }
if [[ ${1-} == --help ]]; then
    usage
    exit 0
fi
if [[ $# != 2 ]]; then
    usage >&2
    exit 2
fi

study_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo=$(realpath "$study_dir/../..")
build=$(realpath -e "$1")
output=$(realpath -m "$2")
cache="$build/CMakeCache.txt"
if [[ ! -f "$cache" || "$output" == "$repo" || "$output" == "$repo/"* ]]; then
    printf 'Use a configured build and an evidence directory outside the repository.\n' >&2
    exit 2
fi
if ! rg -qx 'CMAKE_BUILD_TYPE:STRING=Release' "$cache"; then
    printf 'Use a Release build.\n' >&2
    exit 2
fi
compiler=$(sed -n 's/^CMAKE_CXX_COMPILER:FILEPATH=//p' "$cache")
read -r -a flags <<< "$(sed -n 's/^CMAKE_CXX_FLAGS_RELEASE:STRING=//p' "$cache")"
mkdir -- "$output"
cp -- "$study_dir/relaxation.json" "$output/manifest.json"
sha256sum "$study_dir/relaxation.cpp" "$output/manifest.json" > "$output/inputs.sha256"
python3 -B "$repo/tools/ai/env_probe.py" > "$output/environment.json"
cmake --build "$build" --target s7core --parallel 4 2>&1 | tee "$output/build.log"
"$compiler" -std=c++26 "${flags[@]}" -I"$repo/s7l2/s7core/include" \
    "$study_dir/relaxation.cpp" -L"$build/s7core" -Wl,-rpath,"$build/s7core" \
    -ls7core -lboost_json -o "$output/relaxation" 2>&1 | tee "$output/compile.log"
if ! "$output/relaxation" "$output/manifest.json" > "$output/summary.jsonl" 2> "$output/failure.log"; then
    cat "$output/failure.log" >&2
    exit 1
fi
printf '%s\n' "$output/summary.jsonl"
