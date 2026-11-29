#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate s7core/tests/fixtures/filter_design_scipy.json from SciPy.

The fixture holds SciPy's complex frequency response for a set of
Butterworth, Chebyshev I and Bessel (norm='mag') designs, low-pass,
high-pass, band-pass and band-stop, designed digitally with the bilinear
transform at prewarped edges (scipy.signal.iirfilter with fs). The C++ test
s7core_filter_design_smoke compares AnalogPrototypeFilter's response with
it, so the C++ design is checked against an independent implementation.
SciPy is needed only to regenerate the fixture, never to run the tests.

  python3 -m venv /tmp/scipy-venv && /tmp/scipy-venv/bin/pip install scipy
  /tmp/scipy-venv/bin/python tools/gen_filter_fixtures.py            # write
  /tmp/scipy-venv/bin/python tools/gen_filter_fixtures.py --check    # compare
"""
import argparse
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "s7core" / "tests" / "fixtures" / "filter_design_scipy.json"

# (response, band, order, edges as fractions of the rate, ripple_db, rate)
CASES = [
    ("butterworth", "lowpass", 1, [0.05], None, 48000),
    ("butterworth", "lowpass", 2, [0.3], None, 1000),
    ("butterworth", "lowpass", 4, [0.05], None, 48000),
    ("butterworth", "lowpass", 7, [0.002], None, 48000),
    ("butterworth", "lowpass", 12, [0.2], None, 44100),
    ("butterworth", "highpass", 3, [0.01], None, 48000),
    ("butterworth", "highpass", 8, [0.4], None, 1000),
    ("butterworth", "bandpass", 2, [0.02, 0.04], None, 48000),
    ("butterworth", "bandpass", 5, [0.1, 0.3], None, 1000),
    ("butterworth", "bandstop", 3, [0.05, 0.08], None, 48000),
    ("chebyshev1", "lowpass", 4, [0.05], 0.5, 48000),
    ("chebyshev1", "lowpass", 9, [0.25], 1.0, 1000),
    ("chebyshev1", "highpass", 5, [0.1], 2.0, 48000),
    ("chebyshev1", "bandpass", 3, [0.1, 0.2], 1.0, 1000),
    ("chebyshev1", "bandstop", 4, [0.01, 0.02], 0.25, 48000),
    ("bessel", "lowpass", 2, [0.1], None, 1000),
    ("bessel", "lowpass", 4, [0.02], None, 48000),
    ("bessel", "lowpass", 10, [0.15], None, 48000),
    ("bessel", "highpass", 6, [0.05], None, 1000),
    ("bessel", "bandpass", 3, [0.05, 0.1], None, 48000),
    ("bessel", "bandstop", 2, [0.2, 0.3], None, 1000),
]


def generate():
    import numpy as np
    import scipy
    from scipy import signal

    cases = []
    for response, band, order, edges, ripple, rate in CASES:
        hz = [e * rate for e in edges]
        wn = hz[0] if len(hz) == 1 else hz
        kind = {"butterworth": "butter", "chebyshev1": "cheby1", "bessel": "bessel"}[response]
        options = {"rp": ripple} if response == "chebyshev1" else {}
        if response == "bessel":
            sos = signal.bessel(order, wn, btype=band, norm="mag", output="sos", fs=rate)
        else:
            sos = signal.iirfilter(order, wn, btype=band, ftype=kind, output="sos", fs=rate, **options)
        frequencies = np.concatenate([np.geomspace(1e-4 * rate, 0.499 * rate, 64), hz])
        _, h = signal.sosfreqz(sos, worN=frequencies, fs=rate)
        case = {"response": response, "band": band, "order": order, "rate_hz": rate,
                "frequencies_hz": [float(f) for f in frequencies],
                "response_re_im": [[float(v.real), float(v.imag)] for v in h]}
        if len(hz) == 1:
            case["cutoff_hz"] = hz[0]
        else:
            case["low_hz"], case["high_hz"] = hz
        if ripple is not None:
            case["ripple_db"] = ripple
        cases.append(case)
    return {"generator": "tools/gen_filter_fixtures.py",
            "reference": f"SciPy {scipy.__version__} (NumPy {np.__version__}): iirfilter/bessel(norm='mag') with fs, "
                         "output='sos', sosfreqz",
            "cases": cases}


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--check", action="store_true", help="exit 1 if the fixture differs from a fresh generation")
    args = p.parse_args()
    try:
        fixture = generate()
    except ImportError as error:
        print(f"SciPy and NumPy are needed: {error}", file=sys.stderr)
        return 2
    text = json.dumps(fixture, indent=1) + "\n"
    if args.check:
        current = json.loads(FIXTURE.read_text()) if FIXTURE.exists() else None
        if current is None or current["cases"] != fixture["cases"]:
            print(f"{FIXTURE} differs from SciPy's designs", file=sys.stderr)
            return 1
        print("fixture matches SciPy")
        return 0
    FIXTURE.parent.mkdir(parents=True, exist_ok=True)
    FIXTURE.write_text(text)
    print(f"wrote {FIXTURE} ({len(fixture['cases'])} designs)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
