#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""GS-A1: known PCM -> GStreamer -> saved S7 graph -> GStreamer, through s7hw.

Runs the saved gs_a1_* diagrams with the production hardware runner and the
external GStreamer provider module, and compares every output sample with an
independent calculation. Negative cases cover caps/rate, channel order, short
input, refused elements, a stalled source, a source that never starts, and
cancellation.
"""
import copy
import fcntl
import json
import os
from pathlib import Path
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import termios
import threading
import time

S7HW, PROVIDER, EXAMPLES, PCM = (str(Path(a).resolve()) for a in sys.argv[1:5])
FRAMES = [tuple(map(int, line.split())) for line in Path(PCM).read_text().splitlines()]
N = len(FRAMES)


def fail(message):
    raise SystemExit("GS-A1 failed: " + message)


def load(name):
    return json.loads((Path(EXAMPLES) / name).read_text())


def endpoints(diagram):
    elements = {e["id"]: e for e in diagram["schema"]["elements"]}
    return elements["capture"]["params"], elements["playback"]["params"]


def pipeline(params, value=None):
    options = json.loads(params["options"])
    if value is not None:
        options["pipeline"] = value
        params["options"] = json.dumps(options)
    return options["pipeline"]


def run(work, diagram, frames, *, expect, stdin_fifo=None, interrupt_after=None):
    path = work / "case.s7diagram"
    path.write_text(json.dumps(diagram))
    command = [S7HW, "--run", str(path), "--frames", str(frames), "--provider-library", PROVIDER]
    process = subprocess.Popen(command, cwd=work, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if interrupt_after is not None:
        time.sleep(interrupt_after)
        process.send_signal(signal.SIGINT)
    try:
        out, err = process.communicate(timeout=30)
    except subprocess.TimeoutExpired:
        process.kill()
        fail("s7hw did not finish: " + " ".join(command))
    if process.returncode != expect:
        fail(f"exit {process.returncode} != {expect}\nstdout:\n{out}\nstderr:\n{err}")
    return out, err


def pack_i16(frames):
    return b"".join(struct.pack("<" + "h" * len(f), *f) for f in frames)


def identity(work):
    for block, chunk in ((7, 28), (1, 4), (16, 124), (7, None)):
        diagram = load("gs_a1_identity.s7diagram")
        capture, playback = endpoints(diagram)
        capture["block_frames"] = playback["block_frames"] = block
        if chunk:  # Push mode delivers buffers of `chunk` bytes.
            pipeline(capture, pipeline(capture).replace(" ! rawaudioparse", f" blocksize={chunk} ! queue ! rawaudioparse"))
        (work / "gs_a1_input.s16").write_bytes(pack_i16(FRAMES))
        out, _ = run(work, diagram, N, expect=0)
        expected_line = f"status=ok graph_frames={N} transferred_frames={N} playback_frames={N}"
        if expected_line not in out or "prepared backend=gstreamer" not in out:
            fail(f"identity report differs (block {block}, chunk {chunk}):\n{out}")
        if (work / "gs_a1_output.s16").read_bytes() != pack_i16(FRAMES):
            fail(f"identity output differs (block {block}, chunk {chunk})")
    print(f"identity: {N} stereo frames exact for graph blocks 1/7/16 and source chunks 1/7/31 frames")


def mono(work):
    diagram = load("gs_a1_identity.s7diagram")
    capture, playback = endpoints(diagram)
    capture["channels"] = playback["channels"] = ["0"]
    pipeline(capture, pipeline(capture).replace("num-channels=2", "num-channels=1"))
    schema = diagram["schema"]
    schema["connections"] = [c for c in schema["connections"] if c["from_port"] == 0]
    left = [(f[0],) for f in FRAMES]
    (work / "gs_a1_input.s16").write_bytes(pack_i16(left))
    run(work, diagram, N, expect=0)
    if (work / "gs_a1_output.s16").read_bytes() != pack_i16(left):
        fail("mono output differs")
    print("mono: exact")


def gain(work):
    diagram = load("gs_a1_gain.s7diagram")
    floats = [(a / 32768.0, b / 32768.0) for a, b in FRAMES]
    (work / "gs_a1_input.f32").write_bytes(b"".join(struct.pack("<ff", *f) for f in floats))
    run(work, diagram, N, expect=0)
    got = struct.unpack("<" + "f" * 2 * N, (work / "gs_a1_output.f32").read_bytes())
    want = [struct.unpack("<f", struct.pack("<f", v))[0] * 0.5 for f in floats for v in f]
    if list(got) != want:  # Halving an F32 value is exact.
        fail("gain output differs from x * 0.5")
    print("gain: F32 x0.5 exact")


def delay(work):
    for block in (7, 1, 16):
        diagram = load("gs_a1_delay.s7diagram")
        capture, playback = endpoints(diagram)
        capture["block_frames"] = playback["block_frames"] = block
        (work / "gs_a1_input.s16").write_bytes(pack_i16(FRAMES))
        run(work, diagram, N, expect=0)
        expected = [(0, 0)] + FRAMES[:-1]  # One sample of causal memory per channel.
        if (work / "gs_a1_output.s16").read_bytes() != pack_i16(expected):
            fail(f"delay output differs at graph block {block}")
    print("delay: one-sample state preserved across graph blocks 1/7/16")


def negative(work):
    (work / "gs_a1_input.s16").write_bytes(pack_i16(FRAMES))

    def variant(capture_pipe=None, playback_pipe=None, channels=None):
        diagram = load("gs_a1_identity.s7diagram")
        capture, playback = endpoints(diagram)
        if capture_pipe:
            pipeline(capture, capture_pipe(pipeline(capture)))
        if playback_pipe:
            pipeline(playback, playback_pipe)
        if channels:
            capture["channels"] = playback["channels"] = channels
        return diagram

    cases = [
        ("rate mismatch", variant(lambda p: p.replace("sample-rate=48000", "sample-rate=44100")), "unsupported"),
        ("format mismatch", variant(lambda p: p.replace("pcm-format=s16le", "pcm-format=s32le")), "unsupported"),
        ("channel order", variant(channels=["1", "0"]), "interleaved order"),
        ("converter", variant(playback_pipe="audioconvert ! filesink location=x.s16"), "explicit permission"),
        ("missing element", variant(playback_pipe="nosuchs7sink"), "nosuchs7sink"),
        ("missing input", variant(lambda p: p.replace("gs_a1_input.s16", "absent.s16")), "absent.s16"),
        ("live duplex", variant(lambda p: "audiotestsrc is-live=true"), "exactly one pipewiresrc"),
    ]
    for name, diagram, text in cases:
        _, err = run(work, diagram, N, expect=1)
        if text not in err:
            fail(f"{name}: stderr lacks {text!r}:\n{err}")
    out, _ = run(work, load("gs_a1_identity.s7diagram"), N + 3, expect=2)
    if f"status=disconnected graph_frames={N} transferred_frames={N}" not in out:
        fail("short input is not reported as a disconnected source:\n" + out)

    # Validation never loads the provider or opens media.
    (work / "gs_a1_input.s16").unlink()
    check = subprocess.run([S7HW, "--check", str(Path(EXAMPLES) / "gs_a1_identity.s7diagram")], cwd=work,
                           capture_output=True, text=True, timeout=30)
    if check.returncode or "no hardware activated" not in check.stdout:
        fail("offline check failed:\n" + check.stdout + check.stderr)
    print("negative: rate, format, channel order, converter, missing element/input, live duplex, short input")


def stalled(work, interrupt):
    """A source that delivers 7 frames and then stalls. filesrc unblocks a FIFO
    read only when the last writer closes, so the test closes 2.5 s after
    filesrc has taken the frames.

    A host file scanner may open a recently written file by name: here the
    earlier cases' gs_a1_input.s16. The FIFO therefore has its own name, and the
    test opens it read-write (Linux: never blocks, keeps the pipe open), so such
    a reader can neither release a blocked writer early (EPIPE) nor leave
    filesrc waiting in open() for a writer that has gone."""
    fifo = work / "gs_a1_stall.s16"
    if fifo.exists():
        fifo.unlink()
    os.mkfifo(fifo)
    stream = os.open(fifo, os.O_RDWR)
    os.write(stream, pack_i16(FRAMES[:7]))

    def close_after_stall():
        queued = lambda: struct.unpack("i", fcntl.ioctl(stream, termios.FIONREAD, b"\0" * 4))[0]
        give_up = time.monotonic() + 10  # A run cancelled before it reads.
        while queued() and time.monotonic() < give_up:
            time.sleep(0.01)
        time.sleep(2.5)
        os.close(stream)

    thread = threading.Thread(target=close_after_stall)
    thread.start()
    diagram = load("gs_a1_identity.s7diagram")
    capture, _ = endpoints(diagram)
    # filesrc fills whole blocks: one block of exactly the 7 written frames.
    pipeline(capture, pipeline(capture).replace("gs_a1_input.s16", fifo.name)
             .replace(" ! rawaudioparse", " blocksize=28 ! queue ! rawaudioparse"))
    out, _ = run(work, diagram, N, expect=2, interrupt_after=0.5 if interrupt else None)
    thread.join()
    want = "status=cancelled" if interrupt else "status=timeout graph_frames=7"
    if want not in out:
        fail(f"stalled source ({'interrupt' if interrupt else 'deadline'}) report lacks {want!r}:\n{out}")
    fifo.unlink()


def no_writer(work, interrupt):
    """GS-X: filesrc opening a FIFO without a writer blocks in open(). The start
    deadline (1 s in s7hw) or SIGINT ends it promptly. s7gst_audio_provider checks
    that the source is released."""
    fifo = work / "gs_a1_no_writer.s16"  # A fresh name: see stalled().
    os.mkfifo(fifo)
    diagram = load("gs_a1_identity.s7diagram")
    capture, _ = endpoints(diagram)
    pipeline(capture, pipeline(capture).replace("gs_a1_input.s16", fifo.name))
    began = time.monotonic()
    out, err = run(work, diagram, N, expect=2, interrupt_after=0.5 if interrupt else None)
    took = time.monotonic() - began
    case = "interrupt" if interrupt else "deadline"
    want = "status=cancelled graph_frames=0" if interrupt else "status=timeout graph_frames=0"
    if want not in out or "start_interruptible=supported" not in out or "backend_returned=false" in out:
        fail(f"source without a writer ({case}) report lacks {want!r}:\n{out}\n{err}")
    if not interrupt and not re.search(r"operation=start calls=\d+ timeouts=1 ", out):
        fail(f"start timeout not counted:\n{out}")
    if took > (2.0 if interrupt else 3.0):
        fail(f"source without a writer ({case}) took {took:.1f} s")
    fifo.unlink()


def main():
    with tempfile.TemporaryDirectory(prefix="s7gst-a1-") as directory:
        work = Path(directory)
        identity(work)
        mono(work)
        gain(work)
        delay(work)
        negative(work)
        stalled(work, interrupt=False)
        stalled(work, interrupt=True)
        print("stall: deadline and cancellation reported")
        no_writer(work, interrupt=False)
        no_writer(work, interrupt=True)
        print("start: a source without a writer times out and cancels")
    print("GS-A1 passed")


if __name__ == "__main__":
    main()
