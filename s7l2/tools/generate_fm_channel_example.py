#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate examples/sdr/fm_channel_select.s7diagram (offline, no radio).

A 672 kS/s complex "capture" holds two FM stations: A at -150 kHz carrying a
1 kHz tone, B at +150 kHz carrying a 1.7 kHz tone. FrequencyShifter
(+150 kHz) moves station A to 0 Hz, a Resampler declaring 336 kHz decimates
(its anti-aliasing removes station B) and FmDemodulator recovers A's tone.
Live Spectrum shows the capture; a Scope shows the recovered audio.
s7radio_channel_select_smoke checks the same graph headlessly.

  python3 tools/generate_fm_channel_example.py           # write
  python3 tools/generate_fm_channel_example.py --check   # fail if stale
"""
import argparse
import json
from pathlib import Path
import sys

from diagram_layout import compact, fit
from example_runs import with_run

ROOT = Path(__file__).resolve().parents[1]
PATH = ROOT / "examples" / "sdr" / "fm_channel_select.s7diagram"
RATE = 672000


def document():
    elements, connections, nodes, wires, probes = [], [], [], [], []

    def element(ident, kind, params, x, y, title=None):
        elements.append({"id": ident, "type": kind, "params": params})
        nodes.append({"id": ident, "position": [x, y], "title": title or ident})

    def wire(source, target, input_=0, output=0, observer=False):
        if not observer:
            connections.append({"from_element": source, "from_port": output, "to_element": target, "to_port": input_})
        wires.append({"id": f"w{len(wires) + 1}", "from": {"port": [source, "out", output]},
                      "to": {"port": [target, "in", input_]}, "bends": []})

    for row, (name, tone, shift) in enumerate((("a", 1000, -150000), ("b", 1700, 150000))):
        y = 6 + 14 * row
        element(f"tone_{name}", "AnalogOscillator", {"type": "F64", "amplitude": 0.5, "frequency_hz": tone}, 4, y,
                f"Station {name.upper()} audio: {tone} Hz")
        element(f"fm_{name}", "FmModulator", {"deviation_hz": 75000}, 18, y, "FM, 75 kHz deviation")
        element(f"place_{name}", "FrequencyShifter", {"type": "C32", "shift_hz": float(shift)}, 32, y,
                f"Place at {shift / 1000:+.0f} kHz")
        wire(f"tone_{name}", f"fm_{name}")
        wire(f"fm_{name}", f"place_{name}")
        wire(f"place_{name}", "capture", row)
    element("capture", "Adder", {"type": "C32"}, 46, 12, "672 kS/s capture")
    element("select", "FrequencyShifter", {"type": "C32", "shift_hz": 150000.0}, 60, 12, "Select A: shift +150 kHz")
    element("channel", "Resampler", {"type": "C32", "output_rate_hz": 336000}, 74, 12, "Decimate to 336 kHz")
    element("demod", "FmDemodulator", {"deviation_hz": 75000}, 88, 12, "FM demodulator")
    wire("capture", "select")
    wire("select", "channel")
    wire("channel", "demod")
    element("iq", "ComplexToReIm", {"type": "C32"}, 60, 26, "Capture I/Q")
    wire("capture", "iq")
    nodes.append({"id": "spectrum", "position": [74, 26], "observer": True, "type": "LiveSpectrum",
                  "params": {"channel_count": 2, "channel_names": ["I", "Q"]}, "title": "Capture spectrum"})
    for channel in (0, 1):
        probes.append({"name": ["I", "Q"][channel], "element": "iq", "port": channel, "unit": ""})
        wire("iq", "spectrum", channel, channel, observer=True)
    nodes.append({"id": "audio", "position": [102, 12], "observer": True, "type": "Scope",
                  "params": {"channel_count": 1, "channel_names": ["Recovered audio"], "channel_units": [""]},
                  "title": "Recovered audio"})
    probes.append({"name": "Recovered audio", "element": "demod", "port": 0, "unit": ""})
    wire("demod", "audio", observer=True)
    note = ("FM CHANNEL SELECTION (offline, no radio)\n"
            "A 672 kS/s capture holds station A at -150 kHz (1 kHz tone) and station B at +150 kHz (1.7 kHz tone).\n"
            "FrequencyShifter +150 kHz brings A to 0 Hz; the Resampler declares 336 kHz and filters B out; the demodulator recovers 1 kHz.\n"
            "Run 1 s at 672,000 Hz. Live spectrum: both stations; Recovered audio: a 1 kHz sine of amplitude 0.5.\n"
            "Try shift_hz -150000 on 'select' to hear station B. examples/sdr/README.md")
    doc = {"id": "fm_channel_select", "dt": 1 / RATE, "document_kind": "s7.diagram",
           "description": "Offline SDR channel selection with FrequencyShifter, a declared Resampler and FmDemodulator.",
           "sheet": {"orientation": "landscape", "width_mm": 1000, "height_mm": 450},
           "schema": {"name": "fm_channel_select", "elements": elements, "connections": connections},
           "probes": probes,
           "diagram": {"grid": {"step": 20, "mm_per_step": 5.291666666666667}, "nodes": nodes, "wires": wires,
                       "text_frames": [{"id": "notes", "position": [2, 2],
                                        "params": {"text": note, "width": 2600, "height": 200, "font_size": 10}}]}}
    fit(compact(doc))
    return with_run(doc, PATH)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--check", action="store_true", help="exit 1 if the saved diagram differs from the generated one")
    args = p.parse_args()
    text = json.dumps(document(), indent=2, ensure_ascii=False) + "\n"
    if args.check:
        if not PATH.exists() or PATH.read_text() != text:
            print(f"{PATH} is missing or stale; run {Path(__file__).name}", file=sys.stderr)
            return 1
        print(f"{PATH.name} is current")
        return 0
    PATH.write_text(text)
    print(f"wrote {PATH}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
