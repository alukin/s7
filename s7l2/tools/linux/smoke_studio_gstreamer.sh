#!/usr/bin/env bash
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
if [ "${1:-}" = --help ] || [ "$#" -ne 2 ]; then
    echo 'Usage: xvfb-run -a smoke_studio_gstreamer.sh STUDIO PROVIDER'
    echo 'Runs the installed GS-A1 diagram in an isolated X display.'
    [ "${1:-}" = --help ] && exit 0
    exit 2
fi
studio="$(realpath "$1")"
provider="$(realpath "$2")"
diagram=/usr/share/s7/examples/gstreamer/gs_a1_identity.s7diagram
work="$(mktemp -d)"
pid=
cleanup() {
    if [ -n "$pid" ]; then
        kill "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    fi
    rm -rf -- "$work"
}
trap cleanup EXIT
cd "$work"
mkdir -m 700 home runtime
unset LD_LIBRARY_PATH S7_PLUGIN_PATH QT_PLUGIN_PATH QML_IMPORT_PATH QML2_IMPORT_PATH
export HOME="$work/home" XDG_RUNTIME_DIR="$work/runtime" XDG_CONFIG_HOME="$work/config" XDG_CACHE_HOME="$work/cache"
export LC_ALL=C.UTF-8 QT_QPA_PLATFORM=xcb S7_HARDWARE_PROVIDER_PATH="$provider"
python3 -B - "$diagram" <<'PY'
import json
from pathlib import Path
import sys

model = json.loads(Path(sys.argv[1]).read_text())
model['studio_run'] = {'runtime_seconds': 0.01}
Path('gs-a1.s7diagram').write_text(json.dumps(model))
Path('gs_a1_input.s16').write_bytes(bytes.fromhex('0080ff7f0100feff') * 240)
PY
"$studio" "$work/gs-a1.s7diagram" > studio.log 2>&1 &
pid=$!
window() {
    timeout 20 xdotool search --sync --onlyvisible --all --limit 1 --pid "$pid" --name "$1"
}
# Older xdotool versions can send Alt+F5 for the bare F5 keysym.
run_keys=(F5)
if [[ $(xdotool version) == 'xdotool version 3.'* ]]; then
    run_keys=(Alt+r Down Return)
fi
# The main window is visible before the command-line diagram has loaded.
if main=$(window '^s7studio - gs_a1_identity$') && [ ! -e gs_a1_output.s16 ]; then
    echo 'Studio opened the GS-A1 diagram.'
    xdotool windowfocus --sync "$main" key "${run_keys[@]}"
    if dialog=$(window '^Run Configuration$'); then
        echo 'Studio opened Run Configuration.'
        xdotool windowfocus --sync "$dialog" key Return
        for ((i=0; i<100; ++i)); do
            if cmp -s gs_a1_input.s16 gs_a1_output.s16; then
                echo 'Installed Studio Run matched all 480 stereo PCM frames.'
                sha256sum gs_a1_input.s16 gs_a1_output.s16
                exit 0
            fi
            sleep 0.1
        done
    fi
fi
cat studio.log >&2
while read -r id; do
    xdotool getwindowname "$id" >&2 || true
done < <(xdotool search --onlyvisible --all --pid "$pid" --name '.*')
if [ -f gs_a1_output.s16 ]; then
    wc -c gs_a1_input.s16 gs_a1_output.s16 >&2
fi
echo 'Installed Studio did not produce the expected GS-A1 output.' >&2
exit 1
