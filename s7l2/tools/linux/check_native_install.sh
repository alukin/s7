#!/usr/bin/env bash
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
# Install native packages in fresh containers and run the installed checks.
# Usage: check_native_install.sh fedora:45|ubuntu:26.04|ubuntu:26.10 PACKAGE_DIR ARTIFACT_DIR
#            [--old-packages DIR] [--case fresh|minimal|upgrade]... [--studio-gstreamer] [--dry-run]
#   fresh    all packages; installed checks with Studio and the SDK consumer
#   minimal  s7 alone without recommended packages (no FFmpeg, no GStreamer)
#   upgrade  the --old-packages set (e.g. the v0.2.0 release), then the new set;
#            the replaced package names must be gone
#   --studio-gstreamer adds an Xvfb test of Studio Run to the fresh case.
# Default cases: fresh and minimal, plus upgrade with --old-packages.
# S7_CONTAINER_ENGINE selects docker (default) or podman. Only the check
# scripts, the SDK fixture and the packages are mounted, read-only.
set -euo pipefail
SOURCE="$(cd "$(dirname "$0")/../.." && pwd)"
usage() { sed -n '4,14s/^# \{0,1\}//p' "$0"; }
case "${1:-}" in
    -h|--help) usage; exit 0 ;;
    fedora:45) IMAGE=registry.fedoraproject.org/fedora:45; FAMILY=rpm ;;
    ubuntu:26.04) IMAGE=docker.io/library/ubuntu:26.04; FAMILY=deb ;;
    ubuntu:26.10) IMAGE=docker.io/library/ubuntu:26.10; FAMILY=deb ;;
    *) usage >&2; exit 2 ;;
esac
[ $# -ge 3 ] || { usage >&2; exit 2; }
TARGET="$1"
PACKAGES="$(realpath "$2")"
ARTIFACTS="$(realpath -m "$3")"
shift 3
OLD=""
CASES=()
DRY_RUN=0
STUDIO_GSTREAMER=0
while (($#)); do
    case "$1" in
        --old-packages) [ $# -ge 2 ] || { echo "Missing directory for $1" >&2; exit 2; }; OLD="$(realpath "$2")"; shift 2 ;;
        --case)
            [ $# -ge 2 ] && [[ "$2" =~ ^(fresh|minimal|upgrade)$ ]] || { echo "--case needs fresh, minimal or upgrade" >&2; exit 2; }
            CASES+=("$2"); shift 2 ;;
        --dry-run) DRY_RUN=1; shift ;;
        --studio-gstreamer) STUDIO_GSTREAMER=1; shift ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
done
if [ "$FAMILY" = rpm ]; then PATTERN='*.rpm'; else PATTERN='*.deb'; fi
compgen -G "$PACKAGES/$PATTERN" >/dev/null || { echo "No $PATTERN packages in $PACKAGES" >&2; exit 2; }
if ((${#CASES[@]} == 0)); then CASES=(fresh minimal); [ -z "$OLD" ] || CASES+=(upgrade); fi
if ((STUDIO_GSTREAMER)) && [[ " ${CASES[*]} " != *" fresh "* ]]; then
    echo "--studio-gstreamer requires the fresh case" >&2
    exit 2
fi
for case in "${CASES[@]}"; do
    if [ "$case" = upgrade ] && [ -z "$OLD" ]; then echo "The upgrade case needs --old-packages" >&2; exit 2; fi
done
if [ -n "$OLD" ]; then
    compgen -G "$OLD/$PATTERN" >/dev/null || { echo "No $PATTERN packages in $OLD" >&2; exit 2; }
fi
ENGINE="${S7_CONTAINER_ENGINE:-docker}"

# Runs inside the container as root: $1 family, $2 case. The results are given
# to the owner of /artifacts as the container sees it, which is right for both
# rootful and rootless engines.
INNER='
set -euo pipefail
family=$1 case=$2 studio_gstreamer=$3
out=/artifacts/$case
mkdir -p "$out"
trap "chown -R $(stat -c %u:%g /artifacts) /artifacts" EXIT
smoke=(python3 -B /check/tools/linux/smoke_native_package.py "$out/checks")
replaced=(s7-libs s7-runtime s7-hardware s7-analysis)
if [ "$family" = rpm ]; then
    install() { dnf install -y "$@" >>"$out/install.log" 2>&1; }
    new_all=(/packages/*.rpm) new_s7=(/packages/s7-[0-9]*.rpm) old_all=(/old/*.rpm)
    minimal=(--setopt=install_weak_deps=False)
    gui_tools=(xorg-x11-server-Xvfb xorg-x11-xauth xdotool)
    libdir=/usr/lib64
    installed() { rpm -q "$1" >/dev/null 2>&1; }
    listing() { rpm -qa --qf "%{NAME} %{VERSION}-%{RELEASE}\n" | sort; }
else
    apt-get update >"$out/install.log" 2>&1
    install() { DEBIAN_FRONTEND=noninteractive apt-get install -y "$@" >>"$out/install.log" 2>&1; }
    new_all=(/packages/*.deb) new_s7=(/packages/s7_*.deb) old_all=(/old/*.deb)
    minimal=(--no-install-recommends)
    gui_tools=(xvfb xauth xdotool)
    libdir=/usr/lib/x86_64-linux-gnu
    installed() { [ "$(dpkg-query -W -f="\${db:Status-Abbrev}" "$1" 2>/dev/null)" = "ii " ]; }
    listing() { dpkg-query -W -f="\${Package} \${Version} \${db:Status-Abbrev}\n" | sort; }
fi
case "$case" in
    fresh)
        install python3 "${new_all[@]}"
        "${smoke[@]}" --studio --sdk-source /check/s7hardware/tests/sdk
        if ((studio_gstreamer)); then
            install "${gui_tools[@]}"
            xvfb-run -a timeout 60 bash /check/tools/linux/smoke_studio_gstreamer.sh /usr/bin/s7studio \
                "$libdir/s7/providers/libs7gstreamer-provider.so" >"$out/studio-gstreamer.log" 2>&1
        fi ;;
    minimal)
        install "${minimal[@]}" python3 "${new_s7[@]}"
        "${smoke[@]}" --without-recommends ;;
    upgrade)
        install python3 "${old_all[@]}"
        listing >"$out/before.txt"
        install "${new_all[@]}"
        listing >"$out/after.txt"
        for name in "${replaced[@]}"; do
            if installed "$name"; then echo "$name is still installed after the upgrade" >&2; exit 1; fi
        done
        "${smoke[@]}" --studio ;;
esac
'

CHECK="$(mktemp -d)"
trap 'rm -rf "$CHECK"' EXIT
for file in tools/linux/smoke_native_package.py tools/teaching_assets.py s7video/tests/packed_replay.py \
    s7gstreamer/tests/gs_a1.py s7gstreamer/tests/gs_v1.py s7hardware/tests/sdk tools/linux/smoke_studio_gstreamer.sh; do
    mkdir -p "$CHECK/$(dirname "$file")"
    cp -r "$SOURCE/$file" "$CHECK/$file"
done
((DRY_RUN)) || mkdir -p "$ARTIFACTS"
status=0
for case in "${CASES[@]}"; do
    command=("$ENGINE" run --rm --security-opt label=disable
        --volume "$CHECK:/check:ro" --volume "$PACKAGES:/packages:ro" --volume "$ARTIFACTS:/artifacts:rw")
    [ -z "$OLD" ] || command+=(--volume "$OLD:/old:ro")
    if ((DRY_RUN)); then
        printf '%q ' "${command[@]}"; printf '%s bash -c <installed-checks> check %s %s %s\n' "$IMAGE" "$FAMILY" "$case" "$STUDIO_GSTREAMER"
        continue
    fi
    command+=("$IMAGE" bash -c "$INNER" check "$FAMILY" "$case" "$STUDIO_GSTREAMER")
    echo "== $TARGET: $case"
    if "${command[@]}"; then echo "$case: passed"; else echo "$case: FAILED (see $ARTIFACTS/$case)" >&2; status=1; fi
done
exit "$status"
