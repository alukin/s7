#!/usr/bin/env bash
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
# Build s7video (FFmpeg) and s7gstreamer (GStreamer) for the native packages,
# against the SDK of a configured and built S7 tree. Installs into
# BUILD_DIR/media-plugins/install (read through -DS7_NATIVE_MEDIA_PREFIX).
# Usage: build_media_plugins.sh BUILD_DIR    (S7_BUILD_JOBS defaults to 2)
set -euo pipefail
if [[ ${1:-} == -h || ${1:-} == --help ]]; then sed -n '4,7s/^# //p' "$0"; exit 0; fi
[ $# -eq 1 ] || { sed -n '7s/^# //p' "$0" >&2; exit 2; }
[ -f "$1/CMakeCache.txt" ] || { echo "$1 is not a configured S7 build directory" >&2; exit 2; }
BUILD_DIR="$(realpath "$1")"
SOURCE_DIR="$(cd "$(dirname "$0")/../.." && pwd)"
WORK_DIR="$BUILD_DIR/media-plugins"
SDK="$WORK_DIR/sdk"
PREFIX="$WORK_DIR/install"
JOBS="${S7_BUILD_JOBS:-2}"
[[ "$JOBS" =~ ^[1-9][0-9]*$ ]] || { echo "S7_BUILD_JOBS must be a positive integer" >&2; exit 2; }
for module in 'libavcodec >= 61' 'libavutil >= 59' 'libswscale >= 8' 'gstreamer-1.0 >= 1.24' \
              'gstreamer-app-1.0 >= 1.24' 'gstreamer-audio-1.0 >= 1.24' 'gstreamer-video-1.0 >= 1.24'; do
    pkg-config --exists "$module" || { echo "Missing $module development files; run the dependency installer" >&2; exit 2; }
done
# Only this script's own directories are replaced.
rm -rf "$SDK" "$PREFIX"
for component in s7libs s7hardware s7sdk; do
    cmake --install "$BUILD_DIR" --component "$component" --prefix "$SDK" >/dev/null
done
COMPILER="$(sed -n 's/^CMAKE_CXX_COMPILER:[^=]*=//p' "$BUILD_DIR/CMakeCache.txt")"
BUILD_TYPE="$(sed -n 's/^CMAKE_BUILD_TYPE:STRING=//p' "$BUILD_DIR/CMakeCache.txt")"
for module in s7video s7gstreamer; do
    # Distribution packages carry no RPATH; lib is the staging layout LinuxInstall.cmake reads.
    cmake -S "$SOURCE_DIR/$module" -B "$WORK_DIR/$module" -G Ninja \
        ${COMPILER:+-DCMAKE_CXX_COMPILER="$COMPILER"} -DCMAKE_BUILD_TYPE="${BUILD_TYPE:-Release}" \
        -DCMAKE_PREFIX_PATH="$SDK" -DBUILD_TESTING=OFF -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_SKIP_INSTALL_RPATH=ON
    cmake --build "$WORK_DIR/$module" --parallel "$JOBS"
    cmake --install "$WORK_DIR/$module" --prefix "$PREFIX"
done
printf 'Media plugin prefix: %s\n' "$PREFIX"
