#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Live check of examples/sdr/fm_receiver.s7diagram without playing audio.

Derives a recording variant of the receiver: the stereo decoder, audio
resamplers and AudioSink are replaced by a RecordingSink of the demodulated
FM multiplex (336 kHz). It runs it on the radio with s7hw for a few seconds,
receive only, twice:

  offset:     the example as saved (tuned station + offset, FrequencyShifter
              moves the station to 0 Hz, away from the receiver's DC offset)
  on-station: tuned exactly onto the station, no shift (the old setup)

and reports, for each, the 19 kHz stereo pilot level against the empty
16-18 kHz guard band of the multiplex. The radio's tuning changes persist
after the run, as with s7hw --run.

  python3 tools/check_fm_receiver_live.py --s7hw build/s7hw --output /tmp/fm-live
  python3 tools/check_fm_receiver_live.py --dry-run     # print the variants
"""
import argparse
import copy
import json
import math
from pathlib import Path
import subprocess
import sys

from g2_audio import read_recording

ROOT = Path(__file__).resolve().parents[1]
EXAMPLE = ROOT / "examples" / "sdr" / "fm_receiver.s7diagram"
MPX_RATE = 336000


def variant(offset, device=None):
    """The receiver recording its multiplex; offset=False tunes onto the station."""
    doc = json.loads(EXAMPLE.read_text())
    schema = doc["schema"]
    keep = {"receiver", "tune", "channel", "demod"}
    schema["elements"] = [e for e in schema["elements"] if e["id"] in keep]
    schema["connections"] = [c for c in schema["connections"] if c["from_element"] in keep and c["to_element"] in keep]
    schema["elements"].append({"id": "record", "type": "RecordingSink",
                               "params": {"type": "F64", "file_path": "mpx.s7b", "sample_rate_hz": MPX_RATE,
                                          "format": "compact-binary", "description": "FM multiplex"}})
    schema["connections"].append({"from_element": "demod", "from_port": 0, "to_element": "record", "to_port": 0})
    receiver = next(e for e in schema["elements"] if e["id"] == "receiver")
    if device:
        receiver["params"]["device"] = device
    tune = next(e for e in schema["elements"] if e["id"] == "tune")
    options = json.loads(receiver["params"]["options"])
    if not offset:
        # The shift brings the station to 0 Hz, so it arrives at -shift: station = LO - shift.
        station = float(options["frequency_hz"]) - float(tune["params"]["shift_hz"])
        options["frequency_hz"] = str(int(round(station)))
        tune["params"]["shift_hz"] = 0.0
    receiver["params"]["options"] = json.dumps(options, separators=(",", ":"))
    doc.pop("diagram", None)  # layout is not needed by s7hw
    return doc, float(options["frequency_hz"])


def level(samples, frequency, rate):
    s = c = 0.0
    w = 2 * math.pi * frequency / rate
    for n, v in enumerate(samples):
        s += v * math.sin(w * n)
        c += v * math.cos(w * n)
    return 2 * math.hypot(s, c) / len(samples)


def analyse(path):
    x = read_recording(path)[0]
    x = x[len(x) // 4:][:MPX_RATE]  # one second after the start-up transients
    pilot = level(x, 19000, MPX_RATE)
    guard = [level(x, f, MPX_RATE) for f in range(16000, 18001, 100)]
    floor = math.sqrt(sum(g * g for g in guard) / len(guard))
    audio = math.sqrt(sum(v * v for v in x) / len(x))
    ratio = 20 * math.log10(pilot / floor) if pilot > 0 and floor > 0 else None  # degenerate (silent or constant) capture
    return {"samples": len(x), "pilot": pilot, "guard_band_rms_line": floor, "pilot_to_guard_db": ratio,
            "multiplex_rms": audio}


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--s7hw", type=Path, default=ROOT / "build" / "s7hw", help="s7hw executable")
    p.add_argument("--seconds", type=float, default=4.0, help="capture length per run")
    p.add_argument("--device", help="SoapySDR device string replacing the example's (e.g. driver=plutosdr,uri=ip:host)")
    p.add_argument("--output", type=Path, help="directory for the variants, recordings and report (must not exist)")
    p.add_argument("--dry-run", action="store_true", help="print both variants and exit (no radio)")
    args = p.parse_args()
    variants = {"offset": variant(True, args.device), "on_station": variant(False, args.device)}
    if args.dry_run:
        for name, (doc, lo) in variants.items():
            print(f"== {name}: LO {lo / 1e6:.3f} MHz")
            print(json.dumps(doc["schema"], indent=1)[:2000])
        return 0
    if args.output is None:
        p.error("--output is required unless --dry-run")
    if args.output.exists():
        p.error(f"{args.output} exists")
    if not args.s7hw.is_file():
        p.error(f"{args.s7hw} not found")
    if not 1 <= args.seconds <= 60:
        p.error("--seconds must be 1..60")
    args.output.mkdir(parents=True)
    report = {}
    for name, (doc, lo) in variants.items():
        work = args.output / name
        work.mkdir()
        (work / "receiver.json").write_text(json.dumps(doc))
        frames = int(args.seconds * 672000)
        result = subprocess.run([str(args.s7hw.resolve()), "--run", "receiver.json", "--frames", str(frames)], cwd=work,
                                capture_output=True, text=True, timeout=120 + 4 * args.seconds)
        (work / "s7hw.log").write_text(result.stdout + result.stderr)
        if result.returncode != 0:
            print(f"{name}: s7hw failed ({result.returncode}); see {work / 's7hw.log'}", file=sys.stderr)
            report[name] = {"error": result.stderr[-1000:]}
            continue
        report[name] = {"lo_hz": lo, **analyse(work / "mpx.s7b")}
        r = report[name]
        print(f"{name}: LO {lo / 1e6:.3f} MHz, pilot {r['pilot']:.4f}, guard band {r['guard_band_rms_line']:.2e}, "
              f"pilot/guard {'n/a' if r['pilot_to_guard_db'] is None else format(r['pilot_to_guard_db'], '.1f')} dB, "
              f"multiplex RMS {r['multiplex_rms']:.3f}")
    (args.output / "report.json").write_text(json.dumps(report, indent=1))
    return 0 if all("error" not in r for r in report.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
