#!/usr/bin/env bash
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
build=$1
source_dir=$2
work=$3
if ! pkg-config --exists 'libavcodec >= 61' 'libavutil >= 59' 'libswscale >= 8'; then
    echo "The video SDK smoke requires FFmpeg development packages."
    exit 77
fi
for component in s7libs s7hardware s7sdk; do
    cmake --install "$build" --component "$component" --prefix "$work/sdk" >/dev/null
done
flags=()
if [[ -n ${S7_SANITIZE:-} ]]; then
    flags+=("-DCMAKE_CXX_FLAGS=-fsanitize=$S7_SANITIZE -fno-omit-frame-pointer")
fi
rm -rf "$work/source" "$work/build"
cp -R "$source_dir/s7video" "$work/source"
cmake -S "$work/source" -B "$work/build" -DCMAKE_PREFIX_PATH="$work/sdk" \
      -DCMAKE_CXX_COMPILER="${CXX:-c++}" "${flags[@]}"
cmake --build "$work/build" --parallel 2
ctest --test-dir "$work/build" --output-on-failure
cmake --install "$work/build" --prefix "$work/sdk" >/dev/null
libdir=$(sed -n 's/^CMAKE_INSTALL_LIBDIR:PATH=//p' "$work/build/CMakeCache.txt")
LD_LIBRARY_PATH="$work/sdk/$libdir${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    "${PYTHON:-python3}" "$work/source/tests/packed_replay.py" "$work/sdk/bin/s7video_record" \
    "$work/sdk/$libdir/s7/plugins/libs7video-elements.so" "$work/sdk/share/s7/examples/video"
