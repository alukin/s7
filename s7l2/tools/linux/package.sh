#!/usr/bin/env bash
# Collects a native Linux build into a self-contained AppDir: the programs,
# libs7core.so, project plugins, Qt and its plugins (xcb platform,
# svg icon engine, ...), and every shared library they need that isn't part
# of the base desktop stack every distro provides (glibc, X11/xcb, GL/EGL,
# D-Bus, fontconfig, ...). Built with linuxdeploy + linuxdeploy-plugin-qt,
# which maintain that base/bundle split; see NOTES.md next to this script.
#
# Usage: tools/linux/package.sh <build-dir> <output-dir>
#
# Start <output-dir>/s7studio (or s7runtime/s7ctl) from any directory.
#
# Set S7_MAX_GLIBC (e.g. 2.35) to fail the build if any bundled binary
# requires a newer glibc than your oldest supported target -- this script
# does not by itself make the package run on an older distro than the one
# it was built on; see NOTES.md.
#
# Tools are downloaded once and cached in S7_PACKAGE_CACHE
# (default: ~/.cache/s7-package).

# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail

if [ $# -ne 2 ]; then
    sed -n '2,18p' "$0" | sed 's/^# \{0,1\}//'
    exit 2
fi
BUILD="$(realpath "$1")" OUT="$(realpath -m "$2")"
# Packaging replaces OUT: never accept a source/build tree or its ancestor.
case "$BUILD/" in "$OUT/"*) echo "error: output contains the build directory" >&2; exit 2;; esac
SOURCE="$(cd "$(dirname "$0")/../.." && pwd)"
case "$SOURCE/" in "$OUT/"*) echo "error: output contains the source directory" >&2; exit 2;; esac
[ "$OUT" != "$HOME" ] || { echo "error: output cannot be the home directory" >&2; exit 2; }
CACHE="${S7_PACKAGE_CACHE:-$HOME/.cache/s7-package}"
LINUXDEPLOY_TAG="1-alpha-20251107-1"
LINUXDEPLOY_QT_TAG="1-alpha-20250213-1"
LINUXDEPLOY="$CACHE/linuxdeploy-x86_64.AppImage"
LINUXDEPLOY_QT="$CACHE/linuxdeploy-plugin-qt-x86_64.AppImage"

[ -f "$BUILD/CMakeCache.txt" ] || { echo "error: $BUILD is not a CMake build directory" >&2; exit 1; }
grep -q '^S7_MINGW_SYSROOT:PATH=.\+' "$BUILD/CMakeCache.txt" 2>/dev/null &&
    { echo "error: $BUILD is a Windows cross build; use tools/windows/package.sh" >&2; exit 1; }

mkdir -p "$CACHE"
fetch() { # fetch <url> <dest>
    [ -f "$2" ] || { echo "Fetching $(basename "$2")..."; curl -L --fail -o "$2.part" "$1"; mv "$2.part" "$2"; }
    chmod +x "$2"
}
fetch "https://github.com/linuxdeploy/linuxdeploy/releases/download/$LINUXDEPLOY_TAG/linuxdeploy-x86_64.AppImage" "$LINUXDEPLOY"
fetch "https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/$LINUXDEPLOY_QT_TAG/linuxdeploy-plugin-qt-x86_64.AppImage" "$LINUXDEPLOY_QT"
export PATH="$CACHE:$PATH" # linuxdeploy locates its plugin by searching PATH for linuxdeploy-plugin-*

rm -rf "$OUT"
mkdir -p "$OUT"

declare -a EXECUTABLES=()
for program in s7runtime/s7runtime s7runtime/s7analysis_lab s7ctl/s7ctl s7studio/s7studio s7hw; do
    [ -f "$BUILD/$program" ] && EXECUTABLES+=(--executable "$BUILD/$program")
done
[ ${#EXECUTABLES[@]} -gt 0 ] || { echo "error: no programs found under $BUILD" >&2; exit 1; }

declare -a LIBRARIES=()
[ -f "$BUILD/s7noise/libs7noise.so" ] && LIBRARIES+=(--library "$BUILD/s7noise/libs7noise.so")
for module in s7audio s7sdr s7radio; do
    plugin="$BUILD/$module/lib$module-elements.so"
    [ ! -f "$plugin" ] || LIBRARIES+=(--library "$plugin")
done
for module in s7spectral s7wavelet; do
    plugin="$BUILD/analysis-plugins/install/lib/s7/plugins/lib$module.so"
    [ ! -f "$plugin" ] || LIBRARIES+=(--library "$plugin")
done

# Only s7studio is a Qt/GUI application; the Qt plugin and a desktop
# file/icon (required by linuxdeploy to pick an AppDir entry point) are
# only needed when it was built.
declare -a QT_ARGS=()
WORKDIR="$(mktemp -d)"
trap 'rm -rf "$WORKDIR"' EXIT
if [ -f "$BUILD/s7studio/s7studio" ]; then
    cat > "$WORKDIR/s7studio.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=S7 Studio
Exec=s7studio
Icon=s7studio
Categories=Development;Engineering;
EOF
    # Flat placeholder icon; replace with a real one if/when the project has one.
    base64 -d > "$WORKDIR/s7studio.png" <<'EOF'
iVBORw0KGgoAAAANSUhEUgAAADAAAAAwCAIAAADYYG7QAAAAOklEQVR42u3OQQ0AAAgEoMtlKFvZ0xbOBxsBSPW8EiEhISEhISEhISEhISEhISEhISEhISEhISGhOwsjprWm4kIWxAAAAABJRU5ErkJggg==
EOF
    QT_ARGS=(--desktop-file "$WORKDIR/s7studio.desktop" --icon-file "$WORKDIR/s7studio.png" --plugin qt)
    # linuxdeploy-plugin-qt deploys the QML modules these scenes import.
    export QML_SOURCES_PATHS="$SOURCE/s7studio/src/viewers/qml"
    qt_qml_dir=$("${QMAKE:-qmake6}" -query QT_INSTALL_QML)
    if [ -f "$qt_qml_dir/QtGraphs2D/impl/qmldir" ]; then
        # Qt 6.12 loads this implementation at runtime. The import scanner
        # only sees the public QtGraphs import in Studio's QML.
        printf 'import QtQml\nimport QtGraphs2D.impl\n\nQtObject {}\n' > "$WORKDIR/Graphs2DDependency.qml"
        export QML_SOURCES_PATHS="$QML_SOURCES_PATHS:$WORKDIR"
    fi
fi

# The AppImage's old strip does not understand current RELR sections.
# Strip with the build host's binutils after deployment.
export NO_STRIP=1
export PATCHELF="${PATCHELF:-$(command -v patchelf || true)}"
[ -n "$PATCHELF" ] || { echo "error: install host patchelf before packaging" >&2; exit 1; }
# SDK-built plugins need this build's core during dependency discovery even
# when their installed RPATH does not point back into the build tree.
LD_LIBRARY_PATH="$BUILD/s7core${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
QMAKE="${QMAKE:-qmake6}" APPIMAGE_EXTRACT_AND_RUN=1 "$LINUXDEPLOY" \
    --appdir "$OUT" \
    "${EXECUTABLES[@]}" \
    "${LIBRARIES[@]}" \
    "${QT_ARGS[@]}"

# The deploy plugin copies all children of QtQuick3D, including its optional
# XR module. Studio uses desktop 3D only; remove that module and its private
# dependency chain before creating the package.
rm -rf -- "$OUT/usr/qml/QtQuick3D/Xr"
find "$OUT/usr/lib" -maxdepth 1 \( -name 'libQt6Quick3DXr.so*' -o -name 'libopenxr_loader.so*' \) -delete

while IFS= read -r -d '' binary; do
    if readelf -h "$binary" >/dev/null 2>&1; then
        "${STRIP:-strip}" --strip-unneeded "$binary"
    fi
done < <(find "$OUT" -type f \( -name '*.so*' -o -perm -u+x \) -print0)

# Project plugins are executable-relative, separate from Qt's own plugins.
for module in s7spectral s7wavelet s7audio-elements s7sdr-elements s7radio-elements; do
    if [ -f "$OUT/usr/lib/lib$module.so" ]; then
        mkdir -p "$OUT/usr/lib/s7/plugins"
        cp "$OUT/usr/lib/lib$module.so" "$OUT/usr/lib/s7/plugins/"
        "$PATCHELF" --set-rpath '$ORIGIN/../..' "$OUT/usr/lib/s7/plugins/lib$module.so"
    fi
done
if [ -f "$OUT/usr/lib/libs7noise.so" ]; then
    mkdir -p "$OUT/usr/lib/s7/plugins"
    cp "$OUT/usr/lib/libs7noise.so" "$OUT/usr/lib/s7/plugins/libs7noise.so"
    "$PATCHELF" --set-rpath '$ORIGIN/../..' "$OUT/usr/lib/s7/plugins/libs7noise.so"
fi

for program in s7runtime s7ctl s7studio s7hw; do
    [ -f "$OUT/usr/bin/$program" ] && ln -sf "usr/bin/$program" "$OUT/$program"
done
mkdir -p "$OUT/usr/share/s7/runtime" "$OUT/usr/share/s7"
install -D -m 755 "$SOURCE/tools/analyze_sweep.py" "$OUT/usr/share/s7/tools/analyze_sweep.py"
cp -r "$SOURCE/s7runtime/examples" "$OUT/usr/share/s7/runtime/examples"
python3 -B "$SOURCE/tools/teaching_assets.py" copy "$SOURCE" "$OUT/usr/share/s7"
cp "$SOURCE/s7core/resources/schema_elements.s7library" "$OUT/usr/share/s7/"
cp "$SOURCE/docs/SPLIT_TRANSPORT.md" "$OUT/usr/share/s7/"
python3 "$SOURCE/tools/package_notices.py" "$SOURCE" "$BUILD" "$OUT"

# Base libraries every distro with a working desktop provides: these must
# come from the host (kernel/driver/X-or-Wayland-server/D-Bus version all
# have to match), so their presence here would mean linuxdeploy's bundling
# policy regressed -- not something to silently accept.
forbidden="$(find "$OUT/usr/lib" -maxdepth 1 -name '*.so*' 2>/dev/null |
    xargs -r -n1 basename |
    grep -E '^(libc|libm|libpthread|libdl)\.so(\.|$)|^ld-linux.*\.so|^libGL\.so(\.|$)|^libEGL\.so(\.|$)' || true)"
if [ -n "$forbidden" ]; then
    echo "error: base system libraries were bundled (should come from the host):" >&2
    echo "$forbidden" >&2
    exit 1
fi

# Highest glibc/libstdc++ symbol version any bundled binary needs. This is a
# property of the BUILD, not of this packaging step: it reflects the glibc
# on the machine that ran the compiler, and this script cannot lower it.
# See NOTES.md before assuming a package built here runs on an older distro.
max_ver() { # max_ver <prefix>
    find "$OUT" -name '*.so*' -o -type f -perm -u+x 2>/dev/null |
        while read -r f; do objdump -T "$f" 2>/dev/null || true; done | # scripts such as AppRun are not ELF
        grep -o "${1}_[0-9.]*" | sort -V | tail -1
}
GLIBC_MAX="$(max_ver GLIBC)"
GLIBCXX_MAX="$(max_ver GLIBCXX)"
CXXABI_MAX="$(max_ver CXXABI)"
echo "Required: ${GLIBC_MAX:-none}, ${GLIBCXX_MAX:-none}, ${CXXABI_MAX:-none}"
if [ -n "${S7_MAX_GLIBC:-}" ] && [ -n "$GLIBC_MAX" ]; then
    highest="$(printf '%s\n%s\n' "${GLIBC_MAX#GLIBC_}" "$S7_MAX_GLIBC" | sort -V | tail -1)"
    [ "$highest" = "$S7_MAX_GLIBC" ] || {
        echo "error: package needs $GLIBC_MAX, which is newer than S7_MAX_GLIBC=$S7_MAX_GLIBC" >&2
        exit 1
    }
fi

echo "Packaged $((${#EXECUTABLES[@]} / 2)) programs and $(find "$OUT/usr/lib" -name '*.so*' 2>/dev/null | wc -l) bundled libraries into $OUT ($(du -sh "$OUT" | cut -f1))"
