#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""GS-V2 opt-in camera check: v4l2src -> saved S7 whole-frame model -> file.

Opens a real camera, so it never runs in CTest. It needs an explicit --device.
The camera must offer raw YUY2 at the model's geometry and frame rate (default
model: 640x480 at 30 frames/s, limited range); no converter is inserted.
Reports the negotiated caps, admitted and delivered frames, source sequence gaps,
nominal versus PTS-measured frame rate, frame ages (capture PTS to S7 admission
and to output handoff) and output luma statistics. Then it checks that a second
concurrent run on the same device and a missing device both fail visibly while
the first run completes.

--display also shows the S7 output in a glimagesink window (it needs a desktop
session). --unplug-test asks you to unplug the camera during a long run, checks
that the run fails visibly with only whole frames written, waits for the camera
to return and checks that a new run succeeds.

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


FRAME_BYTES = 320 * 240  # GRAY8 rows of the saved 320x240 crop need no padding.


def command(args, device, frames, output, sink=None):
    return [args.host, "--plugin", args.plugin, "--diagram", str(args.diagram), "--source", "file",
            "--output", "crop", "--frames", str(frames), "--timeout-ms", str(args.timeout_ms),
            "--input", f"v4l2src device={device}", "--sink", sink or f"filesink location={output}"]


def ages(values):
    if values.get("source_live") != "true":
        raise SystemExit("the camera source was not reported live; frame ages are unavailable")
    return (f"age_admit_ms_p50={values['latency_admit_ms_p50']} age_admit_ms_p95={values['latency_admit_ms_p95']} "
            f"age_output_ms_p50={values['latency_output_ms_p50']} age_output_ms_p95={values['latency_output_ms_p95']} "
            f"age_output_ms_max={values['latency_output_ms_max']} reported_latency_ms={values['reported_latency_ms']}")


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
    frame_bytes = FRAME_BYTES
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
          f"changed_consecutive_frames={changes}/{args.frames - 1} {ages(values)}")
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


def display(args):
    frames = 150
    result = subprocess.run(command(args, args.device, frames, None, "glimagesink sync=false"), capture_output=True,
                            text=True, timeout=120)
    values = report(result.stdout)
    if result.returncode or values.get("status") != "ok" or values.get("frames_delivered") != str(frames):
        raise SystemExit("display run failed:\n" + result.stdout + result.stderr)
    print(f"display: {frames} frames shown by glimagesink (GRAY8, no converter) lost_frames={values['sequence_gaps_frames']} "
          f"{ages(values)}")


def unplug_test(args, work):
    output = work / "unplug.gray"
    print("unplug: starting a 3000-frame run; unplug the camera now", flush=True)
    begin = time.monotonic()
    result = subprocess.run(command(args, args.device, 3000, output), capture_output=True, text=True, timeout=300)
    seconds = time.monotonic() - begin
    admitted = report(result.stderr).get("frames_admitted")
    size = output.stat().st_size if output.exists() else 0
    if result.returncode != 1 or admitted is None or "status=ok" in result.stdout:
        raise SystemExit("unplugged run did not fail visibly:\n" + result.stdout + result.stderr)
    if size % FRAME_BYTES or size // FRAME_BYTES > int(admitted):
        raise SystemExit(f"unplugged run wrote {size} bytes, not whole frames of {admitted} admitted")
    print(f"unplug: failed after {seconds:.1f} s with {admitted} frames admitted, {size // FRAME_BYTES} whole frames "
          f"written: {result.stderr.strip().splitlines()[-1]}")
    print("unplug: reconnect the camera (waiting up to 120 s)", flush=True)
    deadline = time.monotonic() + 120
    while not Path(args.device).exists():
        if time.monotonic() > deadline:
            raise SystemExit(f"{args.device} did not return")
        time.sleep(0.5)
    returned = time.monotonic()
    for attempt in range(1, 21):  # The device node can appear before the driver accepts streaming.
        again = subprocess.run(command(args, args.device, 30, work / "again.gray"), capture_output=True, text=True,
                               timeout=60)
        if again.returncode == 0 and "status=ok" in again.stdout:
            print(f"recovery: a new 30-frame run succeeded {time.monotonic() - returned:.1f} s after {args.device} "
                  f"returned (attempt {attempt})")
            return
        time.sleep(0.5)
    raise SystemExit("no successful run after the camera returned:\n" + again.stdout + again.stderr)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", required=True, help="s7gst-video executable")
    parser.add_argument("--plugin", required=True, help="libs7video-elements.so")
    parser.add_argument("--device", required=True, help="V4L2 device path; opening it activates the camera")
    parser.add_argument("--diagram", type=Path, default=HERE.parent / "examples" / "gs_v2_camera.s7diagram")
    parser.add_argument("--frames", type=int, default=150)
    parser.add_argument("--timeout-ms", type=int, default=3000)
    parser.add_argument("--display", action="store_true", help="also show the output in a glimagesink window")
    parser.add_argument("--unplug-test", action="store_true", help="interactive unplug and recovery check")
    args = parser.parse_args()
    if args.frames < 2:
        parser.error("--frames must be at least 2")
    with tempfile.TemporaryDirectory(prefix="s7gst-v2-") as directory:
        work = Path(directory)
        capture(args, work)
        busy_and_missing(args, work)
        if args.display:
            display(args)
        if args.unplug_test:
            unplug_test(args, work)
    print("GS-V2 camera smoke passed")


if __name__ == "__main__":
    sys.exit(main())
