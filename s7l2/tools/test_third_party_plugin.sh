#!/usr/bin/env bash
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# Builds s7spectral the way a third party would (against the installed SDK)
# and loads it. Usage: test_third_party_plugin.sh <s7-build-dir> <s7-source-dir> <smoke-exe> <work-dir>
# In a cross build, S7_TOOLCHAIN_FILE is the build's toolchain and S7_RUN runs
# the target's programs (Wine). S7_SANITIZE (the build's -fsanitize list) builds
# the plugins sanitized too, as a sanitized host needs.
set -euo pipefail
BUILD_DIR="$1" SOURCE_DIR="$2" SMOKE="$3" WORK_DIR="$4"
CROSS=() RUN=()
if [ -n "${S7_SANITIZE:-}" ]; then
    FLAGS="-fsanitize=$S7_SANITIZE -fno-omit-frame-pointer"
    CROSS+=(-DCMAKE_CXX_FLAGS="$FLAGS" -DCMAKE_EXE_LINKER_FLAGS="$FLAGS"
            -DCMAKE_SHARED_LINKER_FLAGS="$FLAGS" -DCMAKE_MODULE_LINKER_FLAGS="$FLAGS")
fi
[ -n "${S7_RUN:-}" ] && RUN=("$S7_RUN")
if [ -n "${S7_TOOLCHAIN_FILE:-}" ]; then
    # Packages are searched for in the sysroot only, so name the SDK's directly.
    CROSS+=(--toolchain "$S7_TOOLCHAIN_FILE" -Ds7core_DIR="$WORK_DIR/sdk/lib/cmake/s7core")
fi

if ! pkg-config --exists fftw3f; then
    echo "fftw3f not found; skipping third-party plugin test"
    exit 77
fi

rm -rf "$WORK_DIR"
for component in s7libs s7hardware s7sdk; do
    cmake --install "$BUILD_DIR" --component "$component" --prefix "$WORK_DIR/sdk" > /dev/null
done
cmake -S "$SOURCE_DIR/s7spectral" -B "$WORK_DIR/build" -DCMAKE_PREFIX_PATH="$WORK_DIR/sdk" \
    -DCMAKE_CXX_COMPILER="${CXX:-c++}" "${CROSS[@]}" > /dev/null
cmake --build "$WORK_DIR/build" > /dev/null
if [ -n "${S7_RUN:-}" ]; then
    SYSROOT="$(sed -n 's/^S7_MINGW_SYSROOT:PATH=//p' "$BUILD_DIR/CMakeCache.txt")"
    cp "$SYSROOT/bin/libfftw3f-3.dll" "$WORK_DIR/build/"
fi
for PLUGIN in "$WORK_DIR"/build/libs7spectral.{so,dll}; do [ -f "$PLUGIN" ] && break; done
"${RUN[@]}" "$SMOKE" "$PLUGIN"
"${RUN[@]}" "$SMOKE" "$PLUGIN" "$SOURCE_DIR/s7runtime/examples/schema_fourier_coefficient.json"

cmake --install "$WORK_DIR/build" --component s7sdk --prefix "$WORK_DIR/sdk" > /dev/null
cmake -S "$SOURCE_DIR/s7wavelet" -B "$WORK_DIR/wavelet" -DCMAKE_PREFIX_PATH="$WORK_DIR/sdk" \
    -Ds7spectral_DIR="$WORK_DIR/sdk/lib/cmake/s7spectral" -DCMAKE_CXX_COMPILER="${CXX:-c++}" "${CROSS[@]}" > /dev/null
cmake --build "$WORK_DIR/wavelet" > /dev/null
for WAVELET in "$WORK_DIR"/wavelet/libs7wavelet.{so,dll}; do [ -f "$WAVELET" ] && break; done
"${RUN[@]}" "$SMOKE" "$WAVELET"
"${RUN[@]}" "$SMOKE" "$WAVELET" "$SOURCE_DIR/s7runtime/examples/schema_wavelet_coefficient.json"
if [ -z "${S7_RUN:-}" ]; then
    ctest --test-dir "$WORK_DIR/build" --output-on-failure
    ctest --test-dir "$WORK_DIR/wavelet" --output-on-failure
fi
