#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""GS-V1: known frames -> GStreamer -> saved S7 whole-frame model -> GStreamer.

Runs s7gst-video on the saved BR-V diagram (the same model the file replay
uses) and on a derived limited-range YUY2 model. Every Gray8 output byte,
including GStreamer row padding, is compared with an independent calculation.
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
import math

HOST, PLUGIN, EXAMPLES = (str(Path(a).resolve()) for a in sys.argv[1:4])
DIAGRAM = Path(EXAMPLES) / "br_v.s7diagram"
RGB = (Path(EXAMPLES) / "br_v.rgb").read_bytes()  # Five 5x3 RGB24 frames, 16-byte rows.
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
                     "discontinuities=0", "pts_first_ns=0 pts_last_ns=160000000", "output_stride=4", "status=ok"):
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
    check = rgb_args(rgb_source(work / "absent.rgb"), "videoconvert ! " + sink, extra=("--allow-conversion",))
    check[check.index("--frames"):check.index("--frames") + 2] = ["--check"]
    out, _ = run(work, check, 0)
    if "no media activated" not in out:
        fail("--check did not validate offline:\n" + out)
    print("negative: geometry, format, converter, unlisted element, missing element/input, truncated and short input")


def stalled(work):
    fifo = work / "stall.rgb"
    os.mkfifo(fifo)

    def writer():
        with open(fifo, "wb") as stream:
            stream.write(RGB[:2 * H * STRIDE])
            stream.flush()
            time.sleep(2.5)  # filesrc unblocks a FIFO read only when the writer closes.

    thread = threading.Thread(target=writer)
    thread.start()
    begin = time.monotonic()
    _, err = run(work, rgb_args(rgb_source(fifo, blocksize=H * STRIDE), f"filesink location={work}/stall.gray",
                                extra=("--timeout-ms", "400")), 1)
    thread.join()
    if "stalled: no frame within 400 ms after 2 frames" not in err or "frames_admitted=2" not in err:
        fail("stalled source not reported:\n" + err)
    if time.monotonic() - begin > 10:
        fail("stalled source was not bounded")
    print("stall: bounded worker wait reported after 2 frames")


def main():
    with tempfile.TemporaryDirectory(prefix="s7gst-v1-") as directory:
        work = Path(directory)
        rgb_cases(work)
        yuy2_case(work)
        negative(work)
        stalled(work)
    print("GS-V1 passed")


if __name__ == "__main__":
    main()
