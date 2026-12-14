#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure analog input-to-output latency of the saved AU02 identity diagram.

Wiring: physical output 0 -> input 0 and output 1 -> input 1 of one interface.
The opt-in ``s7audio_loopback_marker`` provider wraps the selected duplex
backend. Output 0 plays a reference chirp each second and output 1 plays
the selected graph output. Per marker j (written at frame m):

  out-to-in  = L - m   capture-0 position after the written reference;
  in-to-out  = R - L   capture-1 position minus capture-0 position, i.e. the
                       analog input -> S7 identity -> analog output latency.

Both are on one hardware clock. Each run checks the graph output against
an independent reference and records block service time. NumPy is optional.
"""
import argparse
from array import array
from itertools import accumulate
import json
import math
from operator import mul
import os
from pathlib import Path
import re
import resource
import shutil
import statistics
import subprocess
import sys
import threading
import time

try:
    import numpy
except ImportError:
    numpy = None

ROOT = Path(__file__).resolve().parents[2]
LABS = ROOT / "education/mit-audio"
DIAGRAM = LABS / "AU02/identity.s7diagram"
OVERDRIVE = LABS / "AU06/overdrive.s7diagram"
PEDALBOARD = LABS / "AU12/pedalboard.s7diagram"
CLIP_DRIVE, CLIP_LEVEL = 128, 0.02
PEDALBOARD_PROFILES = ("bypass", "drive", "tone", "echo", "combined")
CLIP_PROFILES = ("hard-clip", "soft-clip")
LAB_EFFECTS = CLIP_PROFILES + tuple(f"pedalboard-{p}" for p in PEDALBOARD_PROFILES)
sys.path.insert(0, str(LABS))
RATE = 48000
MARKER = 4800
SEARCH = 40000  # frames after the expected position; delays must be shorter


class Failure(RuntimeError):
    pass


def check(condition, message):
    if not condition:
        raise Failure(message)


def profile(text):
    parts = text.split(":")
    if len(parts) not in (2, 3) or not all(p.isdigit() and int(p) > 0 for p in parts):
        raise argparse.ArgumentTypeError("profile must be block:queue[:latency_frames], e.g. 128:512:256")
    block, queue = int(parts[0]), int(parts[1])
    latency = int(parts[2]) if len(parts) == 3 else None
    if queue < block:
        raise argparse.ArgumentTypeError("queue_frames must hold at least one block")
    return block, queue, latency


def source_diagram(effect):
    if effect in CLIP_PROFILES:
        return OVERDRIVE
    if effect in LAB_EFFECTS:
        return PEDALBOARD
    return DIAGRAM


def lab_effect_diagram(effect, block, queue):
    from duplex_reference import device_diagram

    if effect in CLIP_PROFILES:
        playback = "playback"
        # Drive the clipper from the attenuated analog chirp and keep the
        # returned signal below the level of the reference output.
        controls = {"drive": {"factor": CLIP_DRIVE}, "level": {"value": CLIP_LEVEL}}
    else:
        from AU12.check_pedalboard import PROFILES

        playback = "sink"
        values = PROFILES[effect.removeprefix("pedalboard-")]
        controls = {name: {"value": value} for name, value in zip(
            ("drive_mix", "tone_mix", "echo_mix", "out_mix"), values[:4], strict=True)}
    model = device_diagram(json.loads(source_diagram(effect).read_text()), RATE, "loopback-marker", "unbound", block, queue)
    for element in model["schema"]["elements"]:
        element["params"].update(controls.get(element["id"], {}))
    # The marker provider sends graph output 0 to physical output 1. Route
    # the wet (or soft-clip) output there, keeping the saved DSP graph intact.
    if effect != "hard-clip":
        for connection in model["schema"]["connections"]:
            if connection["to_element"] == playback:
                connection["to_port"] = 1 - connection["to_port"]
        for wire in model["diagram"]["wires"]:
            port = wire["to"]["port"]
            if port[0] == playback:
                port[2] = 1 - port[2]
    return model


def write_diagram(path, backend, devices, block, queue, latency, extra=None, effect="none"):
    """devices maps the AudioSource/AudioSink element types to their selectors;
    extra maps them to further backend options (GStreamer pipeline, xrun)."""
    diagram = lab_effect_diagram(effect, block, queue) if effect in LAB_EFFECTS else json.loads(DIAGRAM.read_text())
    if effect == "delay":
        schema = diagram["schema"]
        for ch in (0, 1):
            schema["elements"].append({"id": f"delay{ch}", "type": "Delay", "params": {"type": "I16", "initial_value": 0}})
        schema["connections"] = [
            link for ch in (0, 1) for link in (
                {"from_element": "capture", "from_port": ch, "to_element": f"delay{ch}", "to_port": 0},
                {"from_element": f"delay{ch}", "from_port": 0, "to_element": "playback", "to_port": ch})]
        # Keep the Studio layout consistent with the schema.
        layout = diagram["diagram"]
        layout["nodes"] += [{"id": f"delay{ch}", "position": [19, 10 + 8 * ch], "title": f"Delay {ch}"} for ch in (0, 1)]
        layout["wires"] = [
            {"id": f"w{2 * ch + k}", "from": {"port": src}, "to": {"port": dst}, "bends": []}
            for ch in (0, 1) for k, (src, dst) in enumerate((
                (["capture", "out", ch], [f"delay{ch}", "in", 0]), ([f"delay{ch}", "out", 0], ["playback", "in", ch])))]
    for element in diagram["schema"]["elements"]:
        if element["type"] not in devices:
            continue
        options = {"backend": backend}
        if latency is not None:
            options["latency_frames"] = str(latency)
        options.update((extra or {}).get(element["type"], {}))
        params = element["params"]
        params.update(backend="loopback-marker", device=devices[element["type"]], block_frames=block,
                      queue_frames=queue, options=json.dumps(options))
    path.write_text(json.dumps(diagram, indent=1))


def gstreamer_options(args):
    if args.backend != "gstreamer":
        return None
    common = {"xrun": args.xrun} if args.xrun else {}
    return {"AudioSource": {"gstreamer_module": str(args.gstreamer_module.resolve()),
                            "pipeline": args.capture_pipeline, **common},
            "AudioSink": {"pipeline": args.playback_pipeline, **common}}


def percentile(sorted_values, q):
    if not sorted_values:
        return None
    k = (len(sorted_values) - 1) * q
    lo, hi = math.floor(k), math.ceil(k)
    return sorted_values[lo] + (sorted_values[hi] - sorted_values[lo]) * (k - lo)


def locate(signal, start, marker, marker_energy, expect=None):
    """Return (lag, fractional lag, normalized score) of marker in signal[start:start+SEARCH].

    The fine search covers +-512 frames around a coarse position: the
    previous marker's lag (expect) when given and the marker correlates
    there, otherwise the loudest MARKER-long segment. A weak returned marker
    must not lose to a louder click elsewhere in the window.
    """
    end = min(len(signal), start + SEARCH + MARKER)
    check(end - start >= MARKER, "capture ends before the marker search window")
    window = signal[start:end]
    energy = list(accumulate((x * x for x in window), initial=0))
    # Signed 16-bit samples and a 4,800-frame marker fit in an int64 dot
    # product. Keep the exact standard library calculation as a fallback.
    if numpy is not None:
        pcm = numpy.asarray(window, dtype=numpy.int64)
        ref = numpy.asarray(marker, dtype=numpy.int64)

    def corr(i):
        return sum(map(mul, window[i:i + MARKER], marker)) if 0 <= i <= len(window) - MARKER else float("-inf")

    def around(coarse):
        lo, hi = max(0, coarse - 512), min(len(window) - MARKER, coarse + 512)
        if numpy is not None:
            scores = numpy.correlate(pcm[lo:hi + MARKER], ref, mode="valid")
            index = int(numpy.argmax(numpy.abs(scores)))
            best, peak = lo + index, int(scores[index])
        else:
            best, peak = max(((i, corr(i)) for i in range(lo, hi + 1)), key=lambda point: abs(point[1]))
        seg = energy[best + MARKER] - energy[best]
        return best, peak, peak / math.sqrt(seg * marker_energy) if seg > 0 else 0.0

    found = around(expect) if expect is not None and 0 <= expect <= len(window) - MARKER else None
    if found is None or abs(found[2]) <= 0.75:
        found = around(max(range(len(window) - MARKER + 1), key=lambda i: energy[i + MARKER] - energy[i]))
    best, _, score = found
    scores = {best: found[1]}
    a, b, c = corr(best - 1), scores[best], corr(best + 1)
    frac = 0.0
    if math.isfinite(a) and math.isfinite(c) and (a - 2 * b + c) != 0:
        frac = 0.5 * (a - c) / (a - 2 * b + c)
    return start + best, start + best + frac, score


def check_lab_output(effect, captured, output):
    if effect in CLIP_PROFILES:
        from AU06.check_overdrive import expected_code, hard

        shape = hard if effect == "hard-clip" else math.tanh
        expected = (expected_code(sample, CLIP_DRIVE, 0, CLIP_LEVEL, shape) for sample in captured)
    else:
        from AU12.check_pedalboard import PROFILES, reference

        profile = effect.removeprefix("pedalboard-")
        expected = reference(captured, PROFILES[profile], moving=False)
    for n, (actual, want) in enumerate(zip(output, expected, strict=True)):
        check(abs(actual - want) <= 0.500001, f"{effect} output differs from the reference at frame {n}")


def analyse(folder, log_text, block, effect=None):
    stats = {k: re.search(rf"{k}=(\S+)", log_text) for k in
             ("status", "graph_frames", "playback_frames", "emergency_output_frames", "startup_silence_frames",
              "reported_input_latency_s", "reported_output_latency_s", "selected_device_name")}
    stats = {k: v.group(1) for k, v in stats.items() if v}
    deadlines = {m.group(1): {"timeouts": int(m.group(2)), "late_returns": int(m.group(3)),
                              "max_lateness_ms": int(m.group(4)) / 1e6}
                 for m in re.finditer(r"operation=(\w+) calls=\d+ timeouts=(\d+) late_returns=(\d+) "
                                      r"max_lateness_ns=(\d+)", log_text)}
    status = re.search(r"status=(.*?) graph_frames", log_text)
    check(status and status.group(1) == "ok",
          f"s7hw status {status.group(1) if status else 'missing'}; {stats.get('graph_frames', '?')} graph frames")
    capture = array("h", (folder / "capture.i16").read_bytes())
    output = array("h", (folder / "output.i16").read_bytes())
    marker = list(array("h", (folder / "marker.i16").read_bytes()))
    check(len(marker) == MARKER, "unexpected marker length")
    cap0, cap1, out0, out1 = capture[0::2], capture[1::2], output[0::2], output[1::2]
    n = int(stats["graph_frames"])
    check(len(capture) == len(output) == 2 * n and stats.get("playback_frames") == str(n),
          "PCM record does not cover every graph frame")
    check(n > 2 * RATE, "run too short to contain two markers")
    # Exact oracle: graph output 0 (physical output 1) equals captured input 0,
    # one sample later (initial value 0) when the diagram carries the delay effect.
    diagram = folder / "identity.s7diagram"
    if effect is None:  # Historical captures predate the recorded effect field.
        delay = diagram.exists() and any(e["type"] == "Delay" for e in json.loads(diagram.read_text())["schema"]["elements"])
        effect = "delay" if delay else "none"
    if effect in LAB_EFFECTS:
        check_lab_output(effect, cap0[:n], out1[:n])
    else:
        expected = (array("h", [0]) + cap0[:n - 1]) if effect == "delay" else cap0[:n]
        if out1[:n] != expected:
            first = next(i for i in range(n) if out1[i] != expected[i])
            delay = "delayed " if effect == "delay" else ""
            raise Failure(f"graph output differs from the {delay}captured input at frame {first}")
    marker_energy = sum(x * x for x in marker)
    out_to_in, in_to_out, in_to_out_frac, scores, peaks = [], [], [], [], []
    for m in range(RATE, len(out0), RATE):
        if m + MARKER + SEARCH > len(cap1):
            break
        check(list(out0[m:m + MARKER]) == marker, f"reference marker at {m} was not written")
        left, left_f, s0 = locate(cap0, m, marker, marker_energy, out_to_in[-1] if out_to_in else None)
        # Compare the analog return of an effect against its rendered marker
        # after checking the render independently. This measures the physical
        # path delay without counting the filter's own phase or echo delay.
        reference = out1 if effect in LAB_EFFECTS else cap0
        returned = list(reference[left:left + MARKER])
        # Both legs use the same interface and stream. The reference leg
        # gives the first return search a better starting point than a
        # louder echo tail or click elsewhere in the capture window.
        expected_return = in_to_out[-1] if in_to_out else left - m
        right, right_f, s1 = locate(cap1, left, returned, sum(x * x for x in returned),
                                    expected_return)
        check(min(abs(s0), abs(s1)) > 0.75, f"marker {m // RATE} not found (normalized correlation {s0:.3f}, {s1:.3f})")
        out_to_in.append(left - m)
        in_to_out.append(right - left)
        in_to_out_frac.append(right_f - left_f)
        scores.append((s0, s1))
        peaks.append([max(map(abs, cap0[left:left + MARKER])), max(map(abs, cap1[right:right + MARKER]))])
    check(len(in_to_out) >= 2, "fewer than two complete markers")
    service = sorted(x / 1e6 for x in array("q", (folder / "service.ns").read_bytes()))
    period_ms = block / RATE * 1000
    silence = int(stats["startup_silence_frames"]) if "startup_silence_frames" in stats else None
    path_frames = statistics.median(in_to_out) - silence if silence is not None else None
    playback_warning = re.search(r"s7gstreamer warning: (?:possible live playback gap|live playback buffer late): "
                                 r"(\d+) events, (\d+) frames in this run", log_text)
    capture_warning = re.search(r"s7gstreamer warning: live capture continuity lost: (\d+) events", log_text)
    sorted_lags = sorted(in_to_out)
    result = dict(
        s7hw=stats, deadlines=deadlines, effect=effect, processing_frames_checked=n,
        markers=len(in_to_out),
        in_to_out_frames=[min(in_to_out), statistics.median(in_to_out), max(in_to_out)],
        in_to_out_ms=[round(x / RATE * 1000, 4) for x in (min(in_to_out), statistics.median(in_to_out), max(in_to_out))],
        in_to_out_percentiles_ms={f"p{p}": round(percentile(sorted_lags, p / 100) / RATE * 1000, 4)
                                  for p in (50, 95, 99)},
        in_to_out_fractional_frames=[round(min(in_to_out_frac), 3), round(max(in_to_out_frac), 3)],
        out_to_in_frames=[min(out_to_in), max(out_to_in)],
        interface_path_frames=path_frames,
        interface_path_ms=round(path_frames / RATE * 1000, 4) if path_frames is not None else None,
        min_abs_marker_correlation=round(min(min(abs(a), abs(b)) for a, b in scores), 4),
        polarity=["inverted" if a < 0 else "preserved" for a in (scores[0][0], scores[0][1])], marker_peaks_lsb=[min(p[0] for p in peaks), min(p[1] for p in peaks)],
        service_ms={"blocks": len(service), "p50": percentile(service, .5), "p95": percentile(service, .95),
                    "p99": percentile(service, .99), "p999": percentile(service, .999),
                    "max": service[-1] if service else None, "block_period_ms": period_ms},
    )
    if effect not in LAB_EFFECTS:
        result.update(identity_frames_checked=n, identity_mismatches=0)
    if effect in CLIP_PROFILES:
        result["input_frames_above_clip_knee"] = sum(abs(sample) * CLIP_DRIVE >= 32768 for sample in cap0[:n])
        check(result["input_frames_above_clip_knee"] > 0, "analog input did not reach the clip knee")
    if playback_warning:
        result["possible_playback_gaps"] = int(playback_warning[1])
    check(all((a < 0) == (scores[0][0] < 0) and (b < 0) == (scores[0][1] < 0) for a, b in scores),
          "marker polarity changed within the run")
    steps = [f"marker {j + 1}: {d}" for j, d in enumerate(in_to_out) if j == 0 or abs(d - in_to_out[j - 1]) > 1]
    check(max(in_to_out) - min(in_to_out) <= 1,
          "analog discontinuity: in-to-out delay (frames) changed within the run; " + ", ".join(steps))
    check(max(out_to_in) - min(out_to_in) <= 1, "out-to-in delay changed by more than one sample within the run")
    check(not capture_warning, "GStreamer reported lost capture continuity")
    check(stats.get("emergency_output_frames") == "0", "emergency output frames")
    return result


class Stress:
    """CPU (and optionally memory-copy) load at normal priority, for the run's duration."""

    def __init__(self, workers, niceness=0):
        self.procs = []
        for i in range(workers):
            code = ("b=bytearray(64<<20)\nwhile True: b[:]=bytes(len(b))" if i % 4 == 3
                    else "x=0\nwhile True: x=(x*1103515245+12345)&0xffffffff")
            self.procs.append(subprocess.Popen([sys.executable, "-I", "-c", code],
                                               preexec_fn=(lambda: os.nice(niceness)) if niceness else None))

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        for p in self.procs:
            p.kill()
        for p in self.procs:
            p.wait()


RUN_KEYS = ("run", "block_frames", "queue_frames", "latency_frames", "load", "stress_workers", "stress_nice", "frames",
            "wall_s", "cpu_s", "exit_code", "rtkit_priority", "rtkit_threads", "effect")


def evaluate(folder, record):
    """Analyse one run folder; returns the updated record and writes analysis.json."""
    record = {k: record[k] for k in RUN_KEYS if k in record}
    log_text = (folder / "s7hw.log").read_text()
    try:
        record.update(analyse(folder, log_text, record["block_frames"], record.get("effect")), passed=True)
    except Failure as error:
        record.update(passed=False, failure=str(error))
    except FileNotFoundError as error:
        last = log_text.strip().splitlines()[-1] if log_text.strip() else "no s7hw output"
        record.update(passed=False, failure=f"missing record {Path(error.filename).name}; s7hw: {last}")
    (folder / "analysis.json").write_text(json.dumps(record, indent=1) + "\n")
    return record


def write_summary(work, runs, **meta):
    (work / "summary.json").write_text(json.dumps(dict(meta, runs=runs), indent=1) + "\n")
    failures = sum(not r["passed"] for r in runs)
    print(f"{len(runs) - failures}/{len(runs)} runs passed; summary: {work / 'summary.json'}")
    return 1 if failures else 0


def reanalyse(work):
    check(work.is_dir(), f"no work directory {work}")
    meta = json.loads((work / "summary.json").read_text()) if (work / "summary.json").exists() else {}
    meta.pop("runs", None)
    runs = []
    for analysis in sorted(work.glob("*/analysis.json")):
        record = evaluate(analysis.parent, json.loads(analysis.read_text()))
        runs.append(record)
        print(f"{record['run']}: {'pass' if record['passed'] else 'FAIL'} "
              f"{record.get('in_to_out_ms', record.get('failure'))}")
    check(runs, f"no recorded runs in {work}")
    return write_summary(work, runs, **meta)


def rtkit_promote(proc, priority, results, seconds=3.0):
    """Ask RealtimeKit (no root) for SCHED_RR on every thread proc creates in its first seconds."""
    try:
        resource.prlimit(proc.pid, resource.RLIMIT_RTTIME, (200000, 200000))  # rtkit requires a limit
    except OSError as error:
        results.append(f"RLIMIT_RTTIME: {error}")
        return
    done, end = set(), time.monotonic() + seconds
    while proc.poll() is None and time.monotonic() < end:
        try:
            tids = [int(t) for t in os.listdir(f"/proc/{proc.pid}/task")]
        except FileNotFoundError:
            return
        for tid in sorted(set(tids) - done):
            done.add(tid)
            r = subprocess.run(["busctl", "call", "org.freedesktop.RealtimeKit1", "/org/freedesktop/RealtimeKit1",
                                "org.freedesktop.RealtimeKit1", "MakeThreadRealtimeWithPID", "ttu",
                                str(proc.pid), str(tid), str(priority)], capture_output=True, text=True)
            results.append(f"{tid}:{'rr' if r.returncode == 0 else 'refused ' + r.stderr.strip()}")
        time.sleep(0.002)


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--analyse-only":
        return reanalyse(Path(sys.argv[2]))
    parser = argparse.ArgumentParser(
        description=__doc__ + "\nRe-analyse recorded runs without devices: %(prog)s --analyse-only <work>",
        formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("s7hw", type=Path, help="built s7hw executable")
    parser.add_argument("provider", type=Path, help="built libs7audio_loopback_marker module")
    parser.add_argument("work", type=Path, help="new or empty output directory")
    parser.add_argument("--backend", choices=("portaudio", "pipewire", "gstreamer"), default="portaudio",
                        help="duplex backend under test (default portaudio)")
    parser.add_argument("--gstreamer-module", type=Path,
                        help="gstreamer backend: built libs7gstreamer-provider module")
    parser.add_argument("--capture-pipeline", help="gstreamer backend: capture pipeline (e.g. pipewiresrc target-object=...)")
    parser.add_argument("--playback-pipeline", help="gstreamer backend: playback pipeline (e.g. pipewiresink target-object=...)")
    parser.add_argument("--effect", choices=("none", "delay") + LAB_EFFECTS, default="none",
                        help="identity, one-sample delay, or a saved AU06/AU12 processing profile")
    parser.add_argument("--xrun", choices=("warn", "fault"), help="gstreamer backend: live continuity policy (default warn)")
    parser.add_argument("--device", required=True,
                        help="capture selector (and playback, unless --playback-device): PortAudio 'name:...', "
                             "or a PipeWire node.name/object.serial")
    parser.add_argument("--playback-device", help="playback selector when it differs (PipeWire sink node)")
    parser.add_argument("--profile", type=profile, action="append", required=True,
                        help="block:queue:latency_frames; repeat for several profiles")
    parser.add_argument("--seconds", type=int, default=20, help="audio seconds per run (default 20)")
    parser.add_argument("--trials", type=int, default=3, help="independent runs per profile and load (default 3)")
    parser.add_argument("--stress", type=int, default=0,
                        help="also repeat every trial with this many busy worker processes (0: normal load only)")
    parser.add_argument("--stress-nice", type=int, default=0,
                        help="niceness of the stress workers, 0-19 (default 0: same priority as s7hw)")
    parser.add_argument("--rr-priority", type=int, default=0,
                        help="run s7hw under SCHED_RR with this priority (needs permission; default off)")
    parser.add_argument("--rtkit-priority", type=int, default=0,
                        help="ask RealtimeKit for SCHED_RR at this priority for s7hw's threads (no root; default off)")
    parser.add_argument("--dry-run", action="store_true", help="write diagrams and print commands without running")
    args = parser.parse_args()
    check(args.seconds >= 3 and args.trials >= 1 and args.stress >= 0 and 0 <= args.rr_priority <= 99
          and 0 <= args.stress_nice <= 19
          and 0 <= args.rtkit_priority <= 99 and not (args.rtkit_priority and args.rr_priority), "invalid --seconds/--trials/--stress/--stress-nice/--rr-priority/--rtkit-priority")
    gst = (args.gstreamer_module, args.capture_pipeline, args.playback_pipeline)
    if args.backend != "portaudio":
        check(not any(latency for _, _, latency in args.profile), f"the {args.backend} backend takes no latency_frames")
    if args.backend == "gstreamer":
        check(all(gst), "the gstreamer backend needs --gstreamer-module, --capture-pipeline and --playback-pipeline")
    else:
        check(not any(gst) and not args.xrun, "--gstreamer-module, pipelines and --xrun need --backend gstreamer")
    if not args.dry_run:
        check(args.s7hw.is_file() and os.access(args.s7hw, os.X_OK), f"s7hw not executable: {args.s7hw}")
        check(args.provider.is_file(), f"provider module missing: {args.provider}")
    check(not args.work.exists() or not any(args.work.iterdir()), "work directory must be new or empty")
    args.work.mkdir(parents=True, exist_ok=True)
    loads = ["normal"] + (["stress"] if args.stress else [])
    runs = []
    for block, queue, latency in args.profile:
        for trial in range(1, args.trials + 1):
            for load in loads:
                name = f"{args.backend}-b{block}-q{queue}" + (f"-l{latency}" if latency else "") + f"-{load}-{trial}"
                folder = args.work / name
                folder.mkdir()
                write_diagram(folder / "identity.s7diagram", args.backend,
                              {"AudioSource": args.device, "AudioSink": args.playback_device or args.device},
                              block, queue, latency, gstreamer_options(args), args.effect)
                frames = (args.seconds * RATE) // block * block
                command = [str(args.s7hw.resolve()), "--run", str(folder / "identity.s7diagram"),
                           "--frames", str(frames), "--provider-library", str(args.provider.resolve())]
                if args.rr_priority:
                    command = [shutil.which("chrt") or "chrt", "-r", str(args.rr_priority)] + command
                if args.dry_run:
                    print(" ".join(command))
                    continue
                env = dict(os.environ, S7_LOOPBACK_BENCH_DIR=str(folder))
                record = dict(run=name, block_frames=block, queue_frames=queue, latency_frames=latency, load=load, effect=args.effect,
                              stress_workers=args.stress if load == "stress" else 0,
                              stress_nice=args.stress_nice if load == "stress" else None, frames=frames,
                              rtkit_priority=args.rtkit_priority or None)
                with Stress(args.stress if load == "stress" else 0, args.stress_nice):
                    if load == "stress":
                        time.sleep(1)
                    started = time.monotonic()
                    usage = resource.getrusage(resource.RUSAGE_CHILDREN)
                    proc = subprocess.Popen(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                            text=True)
                    promoted = []
                    if args.rtkit_priority:
                        helper = threading.Thread(target=rtkit_promote, args=(proc, args.rtkit_priority, promoted))
                        helper.start()
                    try:
                        output, _ = proc.communicate(timeout=args.seconds * 3 + 30)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        output, _ = proc.communicate()
                    if args.rtkit_priority:
                        helper.join()
                        record["rtkit_threads"] = promoted
                    record["wall_s"] = round(time.monotonic() - started, 3)
                    # s7hw alone: the stress workers are reaped after this.
                    after = resource.getrusage(resource.RUSAGE_CHILDREN)
                    record["cpu_s"] = round(after.ru_utime + after.ru_stime - usage.ru_utime - usage.ru_stime, 3)
                (folder / "s7hw.log").write_text(output)
                record["exit_code"] = proc.returncode
                record = evaluate(folder, record)
                runs.append(record)
                brief = record.get("in_to_out_ms", record.get("failure"))
                print(f"{name}: {'pass' if record['passed'] else 'FAIL'} {brief}", flush=True)
    if args.dry_run:
        return 0
    return write_summary(args.work, runs, diagram=str(source_diagram(args.effect).relative_to(ROOT)), device=args.device,
                         seconds=args.seconds, rr_priority=args.rr_priority, rtkit_priority=args.rtkit_priority,
                         stress_workers=args.stress,
                         stress_nice=args.stress_nice)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Failure as error:
        print(f"measure_analog_loopback: {error}", file=sys.stderr)
        sys.exit(2)
