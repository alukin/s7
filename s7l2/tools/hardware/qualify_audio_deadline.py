# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Qualify a named stereo analog loopback with the HTTP/2 EQ peer on loopback TCP."""
import argparse
from contextlib import ExitStack
import json
import math
import os
from pathlib import Path
import socket
import subprocess
import sys
import time

import numpy as np
from scipy.signal import correlate, lfilter

ROOT = Path(__file__).resolve().parents[2]
RATE = 48000
RESERVE = 8192
BLOCK = 256


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


def verify_pcm(folder):
    capture = np.fromfile(folder / "capture.i16", dtype=np.int16).reshape(-1, 2)
    output = np.fromfile(folder / "output.i16", dtype=np.int16)
    marker = np.fromfile(folder / "marker.i16", dtype=np.int16).astype(float)
    check(len(output) > RATE * 2 and len(capture) >= len(output), "incomplete capture")
    signal = capture[:len(output) - RESERVE, 0].astype(float)
    for hz, gain_db, kind in [(100, 6, "low"), (1600, -9, "peak"), (12000, 3, "high")]:
        w = 2 * math.pi * hz / RATE
        a = math.sin(w) / 2 if kind == "peak" else math.tan(w / 2)
        den = np.array([1 + a, -2 * math.cos(w), 1 - a] if kind == "peak" else [1 + a, a - 1])
        gain = 10 ** (gain_db / 20)
        mix = (gain - 1) / 2 if kind == "low" else (1 - gain) / 2
        signal = lfilter((1 + gain) / 2 * den + mix * den[::-1], den, signal)
    check(not np.any(output[:RESERVE]) and np.array_equal(output[RESERVE:], np.rint(signal / 4)),
          "submitted PCM differs from independent EQ")
    delays = []
    for start in range(RATE, len(output) - RATE // 2 - RESERVE, RATE):
        offsets = []
        for ch in (0, 1):
            at = start + ch * RESERVE
            window = capture[at:at + RATE // 2, ch].astype(float)
            scores = correlate(window, marker, mode="valid", method="fft")
            peak = int(abs(scores).argmax())
            energy = np.linalg.norm(window[peak:peak + len(marker)]) * np.linalg.norm(marker)
            check(energy > 0 and abs(scores[peak]) > 0.75 * energy, "missing analog loopback marker")
            offsets.append(peak + ch * RESERVE)
        delays.append(offsets[1] - offsets[0])
    check(len(delays) >= 2 and max(delays) - min(delays) <= 1, "analog delay changed by more than one sample")
    service_ms = np.fromfile(folder / "service.ns", dtype=np.int64) / 1e6
    check(len(service_ms) == len(output) // BLOCK, "incomplete block timing record")
    p999_ms = float(np.percentile(service_ms, 99.9))
    check(p999_ms < (BLOCK / RATE * 1000) / 2, "p99.9 exceeds half the block period")
    return dict(service_ms_p999=p999_ms, output_frames=len(output), pcm_mismatches=0, markers=len(delays),
                marker_delay_frames=[min(delays), max(delays)])


def run_trial(args, folder, hold, expect_fault):
    folder.mkdir()
    diagram = json.loads((ROOT / "s7net/tests/fixtures/lan_audio_loop.s7diagram").read_text())
    for element in diagram["schema"]["elements"]:
        if element["id"] == "return_receive":
            element["params"]["latency_samples"] = RESERVE
    schema = folder / "test.s7diagram"
    schema.write_text(json.dumps(diagram))
    command = [str(args.executable.resolve()), str(schema), "--strict", "256", "256", "--batch", "--trace"]
    certs = str(ROOT / "s7runtime/examples/certs")
    env = dict(os.environ, S7_TEST_AUDIO_DEVICE=args.device, S7_TEST_AUDIO_OUTPUT_DIR=str(folder),
               S7_TEST_AUDIO_LATENCY_FRAMES="1024")
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = str(sock.getsockname()[1])
    with ExitStack() as stack:
        def start(cmd, **kwargs):
            proc = subprocess.Popen(cmd, **kwargs)
            stack.callback(proc.wait)
            stack.callback(proc.kill)
            return proc

        def log(name):
            return stack.enter_context((folder / name).open("w"))

        host = start(command + ["--physical", "--host", "127.0.0.1", port, certs],
                     env=env, stdout=log("host.log"), stderr=subprocess.STDOUT)
        until = time.monotonic() + 10
        while "waiting for benchmark peer" not in (folder / "host.log").read_text():
            check(host.poll() is None and time.monotonic() < until, "host failed to listen")
            time.sleep(0.02)
        os.sched_setscheduler(host.pid, os.SCHED_RR, os.sched_param(1))
        proxy = start([sys.executable, str(Path(__file__).with_name("audio_delay_proxy.py")),
                       port, "--hold-ms", str(hold)], stdout=log("proxy.log"))
        until = time.monotonic() + 5
        while not (lines := (folder / "proxy.log").read_text().splitlines()):
            check(proxy.poll() is None and time.monotonic() < until, "relay failed to listen")
            time.sleep(0.02)
        peer = start(command + ["--peer", "127.0.0.1", lines[0], certs], stdout=log("peer.log"), stderr=subprocess.STDOUT)
        status = host.wait(timeout=40)
        peer_status = peer.wait(timeout=10)
        # The strict host can finish before the relay's hold timer expires.
        time.sleep(hold / 1000)
    result = verify_pcm(folder)
    holds = [json.loads(line) for line in (folder / "proxy.log").read_text().splitlines()[1:]]
    observed = [event["held_ms"] for event in holds if "held_ms" in event]
    check(observed and (max(observed) > RESERVE / RATE * 1000) == expect_fault, "unexpected imposed delay")
    log_text = (folder / "host.log").read_text()
    check("emergency_output_frames=0" in log_text, "emergency playback")
    if expect_fault:
        check(status == 1 and peer_status == 1 and "DEADLINE_MISSED" in log_text, "expected explicit deadline fault")
        trace = json.loads((folder / "transport.json").read_text())
        events = trace["events"]
        wait = next(e for e in reversed(events) if e["kind"] == "receive_wait")
        deadline = trace["origin_monotonic_ns"] + wait["deadline_ns"]
        check(any(e["hold_started_ns"] <= deadline < e["release_ns"] for e in holds if "release_ns" in e),
              "deadline fell outside injected hold")
        check(wait["end_ns"] >= wait["deadline_ns"], "premature stop")
        check(wait["first_frame"] + RESERVE == result["output_frames"], "incorrect stop position")
        result["first_missing_frame"] = wait["first_frame"]
    else:
        check(status == peer_status == 0 and result["output_frames"] == (4096 + 128) * BLOCK,
              "failed to play complete segment")
    result.update(requested_hold_ms=hold, observed_hold_ms=max(observed), expected_fault=expect_fault)
    (folder / "result.json").write_text(json.dumps(result, indent=2) + "\n")
    print(folder.name, json.dumps(result), flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("output_dir", type=Path)
    parser.add_argument("--device", required=True, help="exact PortAudio duplex device selector")
    args = parser.parse_args()
    args.output_dir.mkdir(parents=True, exist_ok=False)
    for repeat in (1, 2):
        for hold, fault in [(50, False), (300, True)]:
            run_trial(args, args.output_dir / f"repeat-{repeat}-hold-{hold}", hold, fault)
