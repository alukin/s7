#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate the designed-filter examples in examples/filters/.

Each diagram feeds a one-sample pulse of area 1 into one Biquad or
AnalogPrototypeFilter and observes it with the Frequency Response viewer and
two scopes, like the examples in examples/frequency_response/. Runs are 2 s
at 1 kHz. The expected values are in examples/filters/README.md.

  python3 tools/generate_filter_examples.py           # write the diagrams
  python3 tools/generate_filter_examples.py --check   # fail if any is stale
"""
import argparse
import json
from pathlib import Path
import sys

from example_runs import with_run

ROOT = Path(__file__).resolve().parents[1]
FOLDER = ROOT / "examples" / "filters"
RATE = 1000

EXAMPLES = {
    "butterworth_lowpass": ("AnalogPrototypeFilter",
                            {"response": "butterworth", "band": "lowpass", "order": 4, "cutoff_hz": 100},
                            "Butterworth low-pass, order 4, 100 Hz",
                            ["Maximally flat passband; -3.01 dB at 100 Hz, -28.0 dB at 200 Hz, -78.1 dB at 400 Hz.",
                             "Phase falls to -360° at Nyquist; the group delay peaks near the cutoff."]),
    "bessel_lowpass": ("AnalogPrototypeFilter",
                       {"response": "bessel", "band": "lowpass", "order": 4, "cutoff_hz": 100},
                       "Bessel low-pass, order 4, 100 Hz",
                       ["-3.01 dB at 100 Hz like the Butterworth, but a gentler roll-off.",
                        "Nearly linear phase in the passband: compare the step-like pulse response with the Butterworth's ringing."]),
    "chebyshev_bandpass": ("AnalogPrototypeFilter",
                           {"response": "chebyshev1", "band": "bandpass", "order": 3, "low_hz": 100, "high_hz": 200,
                            "ripple_db": 1},
                           "Chebyshev I band-pass, order 3, 100-200 Hz, 1 dB ripple",
                           ["Passband ripple between 0 and -1 dB; exactly -1 dB at 100 and 200 Hz.",
                            "Steep skirts: -36.8 dB at 50 Hz and -34.1 dB at 300 Hz."]),
    "biquad_notch": ("Biquad", {"kind": "notch", "frequency_hz": 50, "q": 5},
                     "Biquad notch, 50 Hz, Q 5 (mains hum)",
                     ["Gain is exactly zero at 50 Hz and about -3 dB at 45 and 55 Hz (bandwidth f/Q = 10 Hz).",
                      "Away from the notch the gain is close to 0 dB: -0.07 dB at 25 and 100 Hz."]),
}


def document(name):
    kind, params, title, lessons = EXAMPLES[name]
    elements = [{"id": "excitation", "type": "ImpulseGenerator", "params": {"area": 1, "start_time": 0.05}},
                {"id": "filter", "type": kind, "params": params}]
    connections = [{"from_element": "excitation", "from_port": 0, "to_element": "filter", "to_port": 0}]

    def wire(ident, source, target, port):
        return {"id": ident, "from": {"port": [source, "out", 0]}, "to": {"port": [target, "in", port]}, "bends": []}

    nodes = [
        {"id": "excitation", "position": [3, 22], "title": "One-sample pulse"},
        {"id": "filter", "position": [23, 22], "title": title.split(",")[0]},
        {"id": "response", "position": [43, 22], "observer": True, "type": "FrequencyResponse", "params": {},
         "title": "Frequency response"},
        {"id": "input_scope", "position": [3, 36], "observer": True, "type": "Scope",
         "params": {"channel_count": 1, "channel_names": ["Input Scope"]}, "title": "Excitation vs time"},
        {"id": "output_scope", "position": [43, 36], "observer": True, "type": "Scope",
         "params": {"channel_count": 1, "channel_names": ["Output Scope"]}, "title": "Response vs time"},
    ]
    wires = [wire("w0", "excitation", "filter", 0), wire("w1", "excitation", "response", 0),
             wire("w2", "filter", "response", 1), wire("observe_input_scope", "excitation", "input_scope", 0),
             wire("observe_output_scope", "filter", "output_scope", 0)]
    notes = [title, f"Run 2 s at {RATE} Hz; open the time scopes, then Frequency response → Analyze captured impulse.",
             *lessons, "Change the filter's parameters in its Properties; the coefficients follow the run's rate."]
    doc = {"id": name, "dt": 1 / RATE, "document_kind": "s7.diagram",
           "sheet": {"orientation": "landscape", "width_mm": 300, "height_mm": 250},
           "schema": {"name": name, "elements": elements, "connections": connections}, "probes": [],
           "diagram": {"grid": {"step": 20, "mm_per_step": 5.291666666666667}, "nodes": nodes, "wires": wires,
                       "text_frames": [{"id": "notes", "position": [2, 2],
                                        "params": {"text": "\n".join(notes), "width": 1040, "height": 160, "font_size": 12}}]}}
    return with_run(doc, FOLDER / f"{name}.s7diagram")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--check", action="store_true", help="exit 1 if a saved diagram differs from the generated one")
    args = p.parse_args()
    stale = []
    FOLDER.mkdir(parents=True, exist_ok=True)
    for name in EXAMPLES:
        path = FOLDER / f"{name}.s7diagram"
        text = json.dumps(document(name), indent=2, ensure_ascii=False) + "\n"
        if args.check:
            if not path.exists() or path.read_text() != text:
                stale.append(path.name)
        else:
            path.write_text(text)
    if args.check:
        if stale:
            print("stale: " + ", ".join(stale) + f"; run {Path(__file__).name}", file=sys.stderr)
            return 1
        print(f"{len(EXAMPLES)} filter examples are current")
        return 0
    print(f"wrote {len(EXAMPLES)} diagrams in {FOLDER}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
