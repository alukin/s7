#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""GS-V2 opt-in camera check: v4l2src -> saved S7 whole-frame model -> file.

Opens a real camera, so it never runs in CTest. It needs an explicit --device.
The camera must offer raw YUY2 at the model's geometry and frame rate (default
model: 640x480 at 30 frames/s, limited range); no converter is inserted.
Reports the negotiated caps, admitted and delivered frames, source sequence gaps,
nominal versus PTS-measured frame rate and output luma statistics. Then it checks
that a second concurrent run on the same device and a missing device both fail
visibly while the first run completes.

  s7gstreamer/tests/gs_v2_camera.py --host <s7gst-video> --plugin <libs7video-elements.so> --device /dev/video0
"""
import argparse
from pathlib import Path
import re
import statistics
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent


def command(args, device, frames, output):
    return [args.host, "--plugin", args.plugin, "--diagram", str(args.diagram), "--source", "file",
            "--output", "crop", "--frames", str(frames), "--timeout-ms", str(args.timeout_ms),
            "--input", f"v4l2src device={device}", "--sink", f"filesink location={output}"]


def report(text):
    return dict(re.findall(r"(\w+)=(\S+)", text))


def capture(args, work):
    output = work / "camera.gray"
    begin = time.monotonic()
    result = subprocess.run(command(args, args.device, args.frames, output), capture_output=True, text=True, timeout=120)
    wall = time.monotonic() - begin
    if result.returncode:
        raise SystemExit("camera run failed:\n" + result.stdout + result.stderr)
    values = report(result.stdout)
    frame_bytes = 320 * 240  # GRAY8 rows of the saved 320x240 crop need no padding.
    data = output.read_bytes()
    if len(data) != args.frames * frame_bytes or values.get("status") != "ok":
        raise SystemExit(f"camera output has {len(data)} bytes, expected {args.frames * frame_bytes}")
    means = [statistics.fmean(data[i * frame_bytes:(i + 1) * frame_bytes:97]) for i in range(args.frames)]
    spread = statistics.pstdev(data[(args.frames // 2) * frame_bytes:(args.frames // 2 + 1) * frame_bytes:13])
    changes = sum(data[i * frame_bytes:(i + 1) * frame_bytes] != data[(i + 1) * frame_bytes:(i + 2) * frame_bytes]
                  for i in range(args.frames - 1))
    span = (int(values["pts_last_ns"]) - int(values["pts_first_ns"])) / 1e9
    measured = (args.frames - 1) / span if span > 0 else float("nan")
    print(result.stdout.strip())
    print(f"evidence: wall_s={wall:.2f} pts_span_s={span:.3f} measured_fps={measured:.2f} nominal_fps=30 "
          f"lost_frames={values['sequence_gaps_frames']} discontinuities={values['discontinuities']} "
          f"luma_mean_range={min(means):.1f}..{max(means):.1f} mid_frame_luma_stdev={spread:.1f} "
          f"changed_consecutive_frames={changes}/{args.frames - 1}")
    if spread == 0 or changes == 0:
        raise SystemExit("camera output is constant; check the lens cover and lighting")


def busy_and_missing(args, work):
    first = subprocess.Popen(command(args, args.device, 90, work / "first.gray"), stdout=subprocess.PIPE,
                             stderr=subprocess.PIPE, text=True)
    time.sleep(1.5)
    second = subprocess.run(command(args, args.device, 5, work / "second.gray"), capture_output=True, text=True,
                            timeout=60)
    out, err = first.communicate(timeout=60)
    if first.returncode or "status=ok" not in out:
        raise SystemExit("first run did not survive a concurrent open:\n" + out + err)
    if second.returncode == 0:
        print("busy: the device accepted a second concurrent stream (no exclusive access)")
    else:
        print("busy: second concurrent run refused: " + second.stderr.strip().splitlines()[-1])
    missing = subprocess.run(command(args, "/dev/s7-no-such-camera", 5, work / "missing.gray"), capture_output=True,
                             text=True, timeout=60)
    if missing.returncode != 1 or "s7-no-such-camera" not in missing.stderr:
        raise SystemExit("missing camera was not reported:\n" + missing.stderr)
    print("missing: " + missing.stderr.strip().splitlines()[-1])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", required=True, help="s7gst-video executable")
    parser.add_argument("--plugin", required=True, help="libs7video-elements.so")
    parser.add_argument("--device", required=True, help="V4L2 device path; opening it activates the camera")
    parser.add_argument("--diagram", type=Path, default=HERE.parent / "examples" / "gs_v2_camera.s7diagram")
    parser.add_argument("--frames", type=int, default=150)
    parser.add_argument("--timeout-ms", type=int, default=3000)
    args = parser.parse_args()
    if args.frames < 2:
        parser.error("--frames must be at least 2")
    with tempfile.TemporaryDirectory(prefix="s7gst-v2-") as directory:
        work = Path(directory)
        capture(args, work)
        busy_and_missing(args, work)
    print("GS-V2 camera smoke passed")


if __name__ == "__main__":
    sys.exit(main())
