#!/usr/bin/env bash
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
# Build and test the opt-in s7gstreamer adapters against an SDK installed from
# an S7 build tree. s7video is built first when FFmpeg is available, so the
# GS-V1 graph test can load its whole-frame elements.
#
#   tools/test_gstreamer_sdk.sh BUILD_DIR SOURCE_DIR WORK_DIR
#
# Exits 77 (skipped) when the GStreamer development packages are missing.
# Honours CXX and S7_SANITIZE like tools/test_video_sdk.sh. Opens no device.
set -euo pipefail
if [[ ${1:-} == --help || $# -ne 3 ]]; then
    sed -n '4,11p' "$0" | sed 's/^# \{0,1\}//'
    [[ ${1:-} == --help ]] && exit 0 || exit 2
fi
build=$1
source_dir=$2
work=$3
modules=(gstreamer-1.0 gstreamer-base-1.0 gstreamer-app-1.0 gstreamer-audio-1.0 gstreamer-video-1.0)
if ! pkg-config --exists "${modules[@]/%/ >= 1.24}"; then
    echo "The GStreamer SDK smoke requires GStreamer >= 1.24 development packages."
    exit 77
fi
# Only this script's own subdirectories are replaced.
rm -rf "$work/sdk" "$work/video" "$work/build" "$work/source"
for component in s7libs s7hardware s7sdk; do
    cmake --install "$build" --component "$component" --prefix "$work/sdk" >/dev/null
done
flags=()
if [[ -n ${S7_SANITIZE:-} ]]; then
    flags+=("-DCMAKE_CXX_FLAGS=-fsanitize=$S7_SANITIZE -fno-omit-frame-pointer")
fi
if pkg-config --exists 'libavcodec >= 61' 'libavutil >= 59' 'libswscale >= 8'; then
    cmake -S "$source_dir/s7video" -B "$work/video" -DCMAKE_PREFIX_PATH="$work/sdk" -DBUILD_TESTING=OFF \
          -DCMAKE_CXX_COMPILER="${CXX:-c++}" "${flags[@]}" >/dev/null
    cmake --build "$work/video" --parallel 2
    cmake --install "$work/video" --prefix "$work/sdk" >/dev/null
else
    echo "FFmpeg development packages missing: the GS-V1 graph test will not be registered."
fi
# Build the adapter sources with no sibling modules in the source tree.
cp -R "$source_dir/s7gstreamer" "$work/source"
cmake -S "$work/source" -B "$work/build" -DCMAKE_PREFIX_PATH="$work/sdk" \
    -DS7GST_TEST_PCM="$source_dir/education/mit-audio/AU02/stereo.pcm16.txt" \
    -DCMAKE_CXX_COMPILER="${CXX:-c++}" "${flags[@]}"
cmake --build "$work/build" --parallel 2
# The staged s7hw has no install RPATH when built for native packages.
libdir=$(sed -n 's/^CMAKE_INSTALL_LIBDIR:PATH=//p' "$build/CMakeCache.txt")
LD_LIBRARY_PATH="$work/sdk/$libdir${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    ctest --test-dir "$work/build" --output-on-failure
cmake --install "$work/build" --prefix "$work/sdk" >/dev/null
