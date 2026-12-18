#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""GS-V1: known frames -> GStreamer -> saved S7 whole-frame model -> GStreamer.

Runs s7gst-video on the saved BR-V diagram (the same model the file replay
uses) and on a derived limited-range YUY2 model. Every Gray8 output byte,
including GStreamer row padding, is compared with an independent calculation.
"""
import argparse
import json
import os
import re
import shutil
import signal
from pathlib import Path
import subprocess
import tempfile
import time
import math

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("host", type=Path)
parser.add_argument("plugin", type=Path)
parser.add_argument("examples", type=Path)
parser.add_argument("recorder", type=Path, nargs="?")
parser.add_argument("--camera-diagram", type=Path,
                    default=Path(__file__).resolve().parents[1] / "examples/gs_v2_camera.s7diagram")
args = parser.parse_args()
HOST, PLUGIN = (str(value.resolve()) for value in (args.host, args.plugin))
EXAMPLES = args.examples.resolve()
RECORDER = args.recorder.resolve() if args.recorder else None
CAMERA_DIAGRAM = args.camera_diagram.resolve()
DIAGRAM = EXAMPLES / "br_v.s7diagram"
RGB = (EXAMPLES / "br_v.rgb").read_bytes()  # Five 5x3 RGB24 frames, 16-byte rows.
W, H, STRIDE, FRAMES = 5, 3, 16, 5
CROP = (1, 1, 3, 2)  # x, y, width, height of the saved PackedFrameGrayRoi.


def fail(message):
    raise SystemExit("GS-V1 failed: " + message)


def gray_rgb(r, g, b):
    return int(math.floor(0.299 * r + 0.587 * g + 0.114 * b + 0.5))


def gray_yuy2(y):
    return int(math.floor((min(max(y, 16), 235) - 16) * 255 / 219 + 0.5))


def padded(rows, stride):
    """GStreamer GRAY8 layout: rows padded to four bytes with explicit zeros."""
    return b"".join(bytes(row) + bytes(stride - len(row)) for row in rows)


def expected_rgb(frames, stride):
    x0, y0, cw, ch = CROP
    out = b""
    for n in range(frames):
        frame = RGB[n * H * STRIDE:(n + 1) * H * STRIDE]
        rows = [[gray_rgb(*frame[(y0 + y) * STRIDE + 3 * (x0 + x):(y0 + y) * STRIDE + 3 * (x0 + x) + 3])
                 for x in range(cw)] for y in range(ch)]
        out += padded(rows, stride)
    return out


def restride(data, rows, row_bytes, old, new, fill=0xA5):
    return b"".join(data[r * old:r * old + row_bytes] + bytes([fill]) * (new - row_bytes) for r in range(rows))


def run(work, args, expect):
    command = [HOST, "--plugin", PLUGIN, *args]
    result = subprocess.run(command, cwd=work, capture_output=True, text=True, timeout=30)
    if result.returncode != expect:
        fail(f"exit {result.returncode} != {expect}: {' '.join(command)}\nstdout:\n{result.stdout}\nstderr:\n{result.stderr}")
    return result.stdout, result.stderr


def rgb_args(source, sink, frames=FRAMES, diagram=DIAGRAM, extra=()):
    return ["--diagram", str(diagram), "--source", "file", "--output", "crop", "--input", source,
            "--sink", sink, "--frames", str(frames), *extra]


def rgb_source(path, stride=16, width=5, fmt="rgb", blocksize=None):
    block = f" blocksize={blocksize}" if blocksize else ""
    return (f"filesrc location={path}{block} ! rawvideoparse format={fmt} width={width} height=3 framerate=25/1 "
            f"plane-strides=<{stride}>")


def rgb_cases(work):
    for stride in (16, 17, 24):
        source = work / f"in{stride}.rgb"
        source.write_bytes(restride(RGB, FRAMES * H, 3 * W, STRIDE, stride))
        out, _ = run(work, rgb_args(rgb_source(source, stride), f"filesink location={work}/out.gray"), 0)
        if (work / "out.gray").read_bytes() != expected_rgb(FRAMES, 4):
            fail(f"RGB24 output differs for input stride {stride}")
        for line in (f"input_stride={stride} plane_offset=0", f"frames_admitted={FRAMES} graph_steps={FRAMES}",
                     "discontinuities=0", "pts_first_ns=0 pts_last_ns=160000000", "output_stride=4",
                     "source_live=false latency=not-measured", "status=ok"):
            if line not in out:
                fail(f"RGB24 report lacks {line!r}:\n{out}")
    print("rgb24: saved BR-V model exact for input strides 16, 17 (odd) and 24, padded GRAY8 output")


def yuy2_case(work):
    document = json.loads(DIAGRAM.read_text())
    schema = document["schema"]
    for element in schema["elements"]:
        params = element["params"]
        params.update({"format": "yuy2_limited", "width": 6, "height": 3, "stride": 12})
        if element["type"] == "PackedFrameGrayRoi":
            params.update({"x": 1, "y": 1, "crop_width": 4, "crop_height": 2})
    model = work / "yuy2.json"
    model.write_text(json.dumps(schema))
    frames, stride = 4, 14  # Input rows carry two bytes of padding.
    data = bytearray()
    for n in range(frames):
        for y in range(3):
            row = bytearray()
            for x in range(6):
                luma = (37 * x + 53 * y + 71 * n) % 256  # Includes codes below 16 and above 235.
                row += bytes([luma, (91 * x + 13 * n) % 256])
            data += row + bytes([0x5A, 0x5A])
    source = work / "in.yuy2"
    source.write_bytes(data)
    pipe = (f"filesrc location={source} ! rawvideoparse format=yuy2 width=6 height=3 framerate=25/1 "
            f"plane-strides=<{stride}> colorimetry=bt601")
    args = ["--diagram", str(model), "--source", "file", "--output", "crop", "--input", pipe,
            "--sink", f"filesink location={work}/out.gray", "--frames", str(frames)]
    run(work, args, 0)
    want = b""
    for n in range(frames):
        rows = [[gray_yuy2(data[n * 3 * stride + yy * stride + 2 * xx]) for xx in range(1, 5)] for yy in range(1, 3)]
        want += padded(rows, 4)
    if (work / "out.gray").read_bytes() != want:
        fail("limited-range YUY2 output differs")
    full = pipe.replace("colorimetry=bt601", "colorimetry=1:4:0:0")
    _, err = run(work, args[:7] + [full] + args[8:], 1)
    if "limited (16-235)" not in err:
        fail("full-range YUY2 not refused:\n" + err)
    print("yuy2: limited-range luma exact with padded input rows; full range refused")


def camera_geometry_recording(work):
    diagram = CAMERA_DIAGRAM
    width, height, frames = 640, 480, 4
    stride = 2 * width
    raw = bytearray()
    for n in range(frames):
        for y in range(height):
            for x in range(width):
                raw.extend(((11*x + 17*y + 53*n) % 256, (29*x + 7*y + 3*n) % 256))
    (work / "camera.yuy2").write_bytes(raw)
    source = "filesrc location=camera.yuy2 ! rawvideoparse format=yuy2 width=640 height=480 framerate=30/1 colorimetry=bt601"
    manifest = work / "camera-bound-by-host.json"  # The saved camera model's file input.
    sink = "filesink location=camera.gray"
    args = rgb_args(source, sink, frames=frames, diagram=diagram)
    run(work, args + ["--record-input", manifest.name], 0)
    record = json.loads(manifest.read_text())
    if (record["width"], record["height"], record["stride"], record["format"], record["frame_rate"],
            record["pts_ticks_per_second"], record["pts_domain"]) != (
            width, height, stride, "yuy2_limited", [30, 1], [1_000_000_000, 1], "gstreamer-buffer-pts"):
        fail(f"camera geometry or timing provenance differs: {record}")
    positions = record["frames"]
    if (len(positions) != frames or any(f["sequence"] != n or f["discontinuity_before"] or
            abs(f["pts"] - n * 1_000_000_000 // 30) > n for n, f in enumerate(positions)) or
            (work / record["payload"]).read_bytes() != raw):
        fail("camera capture changed admitted bytes, sequence or PTS")
    _, error = run(work, args + ["--record-input", manifest.name], 1)
    if "already exists" not in error:
        fail("camera capture did not refuse an existing recording")
    short = rgb_args(source, sink, frames=frames + 1, diagram=diagram)
    run(work, short + ["--record-input", "short-capture.json"], 1)
    if list(work.glob("short-capture.json*")):
        fail("short camera capture published files or left staging behind")
    run(work, args, 0)
    want = bytes(gray_yuy2(raw[(n * height + y) * stride + 2 * x])
                 for n in range(frames) for y in range(120, 360) for x in range(160, 480))
    if (work / "camera.gray").read_bytes() != want:
        fail("saved camera diagram output differs from the independent luma crop")
    if RECORDER:
        command = [str(RECORDER), PLUGIN, str(diagram), "crop", str(frames), "camera-replay.gray", "--gray8"]
        result = subprocess.run(command, cwd=work, capture_output=True, text=True, timeout=30)
        if result.returncode or (work / "camera-replay.gray").read_bytes() != want:
            fail(f"packed replay of the exact camera diagram differs:\n{result.stdout}{result.stderr}")
    print("camera geometry: raw recording preserves YUY2 and per-frame timing; exact 320x240 crop")


def negative(work):
    source = work / "in16.rgb"
    source.write_bytes(RGB)
    sink = f"filesink location={work}/neg.gray"
    cases = [
        ("geometry", rgb_args(rgb_source(source, width=6, stride=18), sink), "unsupported"),
        ("format", rgb_args(rgb_source(source, fmt="bgr"), sink), "unsupported"),
        ("converter", rgb_args(rgb_source(source), "videoconvert ! " + sink), "explicit permission"),
        ("unlisted element", rgb_args(rgb_source(source), "tee ! " + sink), "not permitted"),  # tee is in GStreamer core
        ("missing element", rgb_args(rgb_source(source), "nosuchs7videosink"), "nosuchs7videosink"),
        ("nested bin", rgb_args(rgb_source(source), f"( {sink} )"), "video fragment: bin"),
        ("too many frames", rgb_args(rgb_source(source), sink, frames=FRAMES + 1), f"ended after {FRAMES} of {FRAMES + 1}"),
        ("missing input", rgb_args(rgb_source(work / "absent.rgb"), sink), "absent.rgb"),
    ]
    truncated = work / "short.rgb"
    truncated.write_bytes(RGB[:-10])
    cases.append(("truncated", rgb_args(rgb_source(truncated), sink), f"ended after {FRAMES - 1} of {FRAMES}"))
    for name, args, text in cases:
        _, err = run(work, args, 1)
        if text not in err:
            fail(f"{name}: stderr lacks {text!r}:\n{err}")
    # Pipelines are built and linked without any state change.
    check_output = work / "offline.gray"
    check = rgb_args(rgb_source(work / "absent.rgb"), f"videoconvert ! filesink location={check_output}",
                     extra=("--allow-conversion",))
    check[check.index("--frames"):check.index("--frames") + 2] = ["--check"]
    out, _ = run(work, check, 0)
    if "no media activated" not in out or check_output.exists():
        fail("--check did not validate offline:\n" + out)
    model = json.loads(DIAGRAM.read_text())
    model["schema"].pop("dt", None)
    model["schema"]["elements"].append(dict(id="independent", type="Constant", params=dict(value=1.0)))
    document_rate = work / "document-rate.s7diagram"
    document_rate.write_text(json.dumps(model))
    check[check.index("--diagram") + 1] = str(document_rate)
    run(work, check, 0)
    model["schema"]["elements"].pop()
    model["dt"] = 0.02
    document_rate.write_text(json.dumps(model))
    _, err = run(work, check, 1)
    if "Model-time rate" not in err or check_output.exists():
        fail("the frame host accepted a conflicting document rate:\n" + err)
    print("negative: geometry, format, converter, unlisted element, nested bin, missing element/input, truncated and short input")


def live(work):
    """A live source reports frame ages from capture PTS; a file source reports none."""
    frames = 12
    source = "videotestsrc is-live=true pattern=ball ! capsfilter caps=video/x-raw,format=RGB,width=5,height=3,framerate=25/1"
    begin = time.monotonic()
    out, _ = run(work, rgb_args(source, f"filesink location={work}/live.gray", frames=frames), 0)
    wall = time.monotonic() - begin
    values = dict(item.split("=", 1) for line in out.splitlines() for item in line.split() if "=" in item)
    if values.get("source_live") != "true" or values.get("latency_admit_frames") != str(frames) \
            or values.get("latency_output_frames") != str(frames):
        fail("live source ages not reported:\n" + out)
    admit, output = float(values["latency_admit_ms_p50"]), float(values["latency_output_ms_p50"])
    # Ages are non-negative, output follows admission, and both stay far below the 480 ms run.
    if not (0 <= float(values["latency_admit_ms_min"]) <= admit <= output <= float(values["latency_output_ms_max"]) < 400):
        fail("implausible live frame ages:\n" + out)
    if (work / "live.gray").stat().st_size != frames * 2 * 4 or wall < (frames - 1) / 25:
        fail(f"live run did not pace {frames} frames at 25/s (wall {wall:.2f} s)")
    print(f"live: {frames} paced frames, age p50 admit {admit:.2f} ms, output {output:.2f} ms")


def display_sink(work):
    """glimagesink takes GRAY8 directly; it is one permitted endpoint, not a nested bin."""
    inspect = subprocess.run(["gst-inspect-1.0", "--exists", "glimagesink"], capture_output=True) \
        if shutil.which("gst-inspect-1.0") else None
    if not inspect or inspect.returncode:
        print("display: glimagesink unavailable, check skipped")
        return
    check = rgb_args(rgb_source(work / "absent.rgb"), "glimagesink sync=false")
    check[check.index("--frames"):check.index("--frames") + 2] = ["--check"]
    out, _ = run(work, check, 0)
    if "no media activated" not in out:
        fail("glimagesink fragment not accepted:\n" + out)
    print("display: glimagesink accepted as a GRAY8 sink without a converter; no window opened")


def stalled(work):
    """Two frames, then a writer that stays open and silent. filesrc stays in read()
    until the writer closes; the host leaves that stop behind after 0.5 s."""
    fifo = work / "stall.rgb"
    os.mkfifo(fifo)
    stream = os.open(fifo, os.O_RDWR)  # Linux: never blocks; see gs_a1.py stalled().
    os.write(stream, RGB[:2 * H * STRIDE])
    begin = time.monotonic()
    try:
        _, err = run(work, rgb_args(rgb_source(fifo, blocksize=H * STRIDE), f"filesink location={work}/stall.gray",
                                    extra=("--timeout-ms", "400")), 1)
    finally:
        os.close(stream)
    took = time.monotonic() - begin
    if "stalled: no frame within 400 ms after 2 frames" not in err or "frames_admitted=2" not in err:
        fail("stalled source not reported:\n" + err)
    if took > 3:
        fail(f"stalled source took {took:.1f} s with its writer still open")
    print(f"stall: bounded worker wait reported after 2 frames; exit in {took:.1f} s with the writer open")


def blocked_start(work):
    """GS-X: an input FIFO without a writer or an output FIFO without a reader blocks
    the pipeline start in open(). --timeout-ms bounds it, and SIGINT cancels it."""
    fifo = work / "no-peer.fifo"
    os.mkfifo(fifo)
    regular = work / "in16.rgb"
    regular.write_bytes(restride(RGB, FRAMES * H, 3 * W, STRIDE, 16))
    cases = (("input", rgb_source(fifo), f"filesink location={work}/blocked.gray"),
             ("output", rgb_source(regular), f"filesink location={fifo}"))
    for endpoint, source, sink in cases:
        begin = time.monotonic()
        _, err = run(work, rgb_args(source, sink, extra=("--timeout-ms", "400")), 1)
        took = time.monotonic() - begin
        if f"{endpoint} pipeline did not start before the deadline" not in err or took > 3:
            fail(f"{endpoint} start without a FIFO peer took {took:.1f} s:\n{err}")
    command = [HOST, "--plugin", PLUGIN, *rgb_args(rgb_source(fifo), f"filesink location={work}/blocked.gray",
                                                    extra=("--timeout-ms", "10000"))]
    process = subprocess.Popen(command, cwd=work, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    time.sleep(0.5)
    begin = time.monotonic()
    process.send_signal(signal.SIGINT)
    out, err = process.communicate(timeout=10)
    took = time.monotonic() - begin
    if process.returncode != 130 or "status=cancelled" not in err or took > 1.5:
        fail(f"SIGINT during a blocked start: exit {process.returncode} after {took:.2f} s:\n{out}{err}")
    fifo.unlink()
    print("start: input and output FIFOs without a peer time out at --timeout-ms; SIGINT cancels the start")


def cancelled(work):
    """SIGINT during a live run stops both pipelines promptly; written frames stay whole."""
    output = work / "cancel.gray"
    source = "videotestsrc is-live=true ! capsfilter caps=video/x-raw,format=RGB,width=5,height=3,framerate=25/1"
    command = [HOST, "--plugin", PLUGIN, *rgb_args(source, f"filesink location={output}", frames=1000)]
    process = subprocess.Popen(command, cwd=work, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    time.sleep(0.6)  # About 15 frames at 25/s; filesink buffers, so the file size is no progress signal.
    begin = time.monotonic()
    process.send_signal(signal.SIGINT)
    out, err = process.communicate(timeout=10)
    stopped = time.monotonic() - begin
    admitted = re.search(r"frames_admitted=(\d+)", err)
    if process.returncode != 130 or "status=cancelled" not in err or not admitted or "status=ok" in out:
        fail(f"SIGINT not reported as cancelled (exit {process.returncode}):\n{out}{err}")
    written = output.stat().st_size
    if stopped > 1 or written % 8 or not 5 <= written // 8 <= int(admitted.group(1)) < 1000:
        fail(f"cancel took {stopped:.2f} s or wrote {written} bytes for {admitted.group(1)} admitted frames")
    print(f"cancel: SIGINT stopped a live run in {stopped * 1000:.0f} ms after {admitted.group(1)} frames, exit 130")


def main():
    with tempfile.TemporaryDirectory(prefix="s7gst-v1-") as directory:
        work = Path(directory)
        rgb_cases(work)
        yuy2_case(work)
        camera_geometry_recording(work)
        negative(work)
        live(work)
        display_sink(work)
        stalled(work)
        blocked_start(work)
        cancelled(work)
    print("GS-V1 passed")


if __name__ == "__main__":
    main()
