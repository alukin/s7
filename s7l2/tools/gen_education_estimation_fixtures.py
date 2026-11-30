#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write the library cross-check fixture for the IN06–IN08 and SP16 teaching
labs (s7tests/fixtures/education_estimation_reference.json):

  * IN06  FIR Wiener taps from scipy.linalg.solve_toeplitz (Levinson-Durbin)
          and the resulting mean-square errors
  * IN07  posterior variances of filterpy.kalman.KalmanFilter (update with the
          Joseph form, then predict)
  * IN08  Monte Carlo correct-lag rates of the saved graph's structure with
          numpy noise (the C++ test compares S7's multi-seed rate with them)
  * SP16  scipy.signal.convolve2d and numpy.fft.fft2/fftshift of frame 1

s7tests_education_estimation compares its own independent C++ references
with these values. The packages are needed only to regenerate the fixture:

  python3 -m venv /tmp/ref-venv && /tmp/ref-venv/bin/pip install scipy filterpy
  /tmp/ref-venv/bin/python tools/gen_education_estimation_fixtures.py          # write
  /tmp/ref-venv/bin/python tools/gen_education_estimation_fixtures.py --check  # compare
"""
import argparse
import json
import platform
import sys
from pathlib import Path

import numpy as np
import scipy
import scipy.linalg
import scipy.signal
import filterpy
from filterpy.kalman import KalmanFilter

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "s7tests" / "fixtures" / "education_estimation_reference.json"

# The parameters of the saved diagrams (education/generators/generate_estimation_image_labs.py).
AR_POLE, DRIVE_STD, TAPS = 0.8, 0.75, 8
Q, R = 0.125 ** 2, 0.5 ** 2
WINDOW, MAX_LAG, HOP, DELAY_A, DELAY_B, SAMPLES = 256, 16, 32, 20, 27, 2000
SIDE = 32


def wiener(sensor_std):
    var_s = DRIVE_STD ** 2 / (1 - AR_POLE ** 2)
    r = var_s * AR_POLE ** np.arange(TAPS)
    c = r.copy()
    c[0] += sensor_std ** 2
    taps = scipy.linalg.solve_toeplitz(c, r)
    big_r = scipy.linalg.toeplitz(var_s * AR_POLE ** np.arange(TAPS)) + sensor_std ** 2 * np.eye(TAPS)
    mse = lambda h: float(var_s - 2 * h @ r + h @ big_r @ h)
    return taps, mse, big_r


def in06():
    taps1, mse1, _ = wiener(1.0)
    taps2, mse2, _ = wiener(2.0)
    return {"signal_variance": DRIVE_STD ** 2 / (1 - AR_POLE ** 2), "taps": taps1.tolist(), "mse": mse1(taps1),
            "moving_average_mse": mse1(np.full(TAPS, 1 / TAPS)), "taps_sensor_2": taps2.tolist(),
            "mismatched_mse_sensor_2": mse2(taps1), "redesigned_mse_sensor_2": mse2(taps2)}


def in07():
    kf = KalmanFilter(dim_x=1, dim_z=1)
    kf.F[:] = 1
    kf.H[:] = 1
    kf.Q[:] = Q
    kf.R[:] = R
    kf.P[:] = Q
    kf.x[:] = 0
    variances = []
    for _ in range(80):
        kf.update(np.array([[0.0]]))  # P does not depend on the measurement
        variances.append(float(kf.P[0, 0]))
        kf.predict()
    return {"Q": Q, "R": R, "variances": variances}


def prbs15(count):
    state, out = 1, []
    for _ in range(count):
        out.append(1.0 if state >> 14 & 1 else -1.0)
        state = ((state << 1) | (((state >> 14) ^ (state >> 13)) & 1)) & 0x7FFF
    return np.array(out)


def lag_estimates(a, b):
    lags = []
    for end in range(WINDOW - 1, SAMPLES, HOP):
        x, y = b[end - WINDOW + 1:end + 1], a[end - WINDOW + 1:end + 1]
        full = np.correlate(x, y, "full")[WINDOW - 1 - MAX_LAG:WINDOW + MAX_LAG] / np.sqrt((x @ x) * (y @ y))
        lags.append(int(np.argmax(full)) - MAX_LAG)
    return lags


def in08():
    source = prbs15(SAMPLES)
    delayed = lambda d: np.concatenate([np.zeros(d), source[:-d]])
    rng = np.random.default_rng(20261130)
    cases = {}
    for name, noise_b, seeds in (("snr_0_db", 1.0, 200), ("noise_b_8", 8.0, 400)):
        rates = []
        for _ in range(seeds):
            a = delayed(DELAY_A) + rng.normal(0, 1, SAMPLES)
            b = delayed(DELAY_B) + rng.normal(0, noise_b, SAMPLES)
            lags = lag_estimates(a, b)
            rates.append(sum(lag == DELAY_B - DELAY_A for lag in lags) / len(lags))
        rates = np.array(rates)
        cases[name] = {"noise_b": noise_b, "seed_pairs": seeds, "windows": len(lags), "correct_rate": float(rates.mean()),
                       "rate_sd": float(rates.std(ddof=1)), "standard_error": float(rates.std(ddof=1) / np.sqrt(seeds))}
    return cases


def in08_noiseless_peak():
    source = prbs15(SAMPLES)
    delayed = lambda d: np.concatenate([np.zeros(d), source[:-d]])
    return sorted(set(lag_estimates(delayed(DELAY_A), delayed(DELAY_B))))


def sp16():
    f = np.array([[208.0 if (r // 2 + c // 2) % 2 else 32.0 for c in range(SIDE)] for r in range(SIDE)])
    f[:, 0] = 255  # frame 1: the bar is in column 0
    low = np.array([[1, 2, 1], [2, 4, 2], [1, 2, 1]]) / 16
    edge = np.array([[0, -1, 0], [-1, 4, -1], [0, -1, 0]])
    return {"frame": 1,
            "blur_fill_0": scipy.signal.convolve2d(f, low, mode="same", boundary="fill", fillvalue=0).tolist(),
            "blur_fill_120": scipy.signal.convolve2d(f, low, mode="same", boundary="fill", fillvalue=120).tolist(),
            "edges_symm": scipy.signal.convolve2d(f, edge, mode="same", boundary="symm").tolist(),
            "magnitude_shifted": np.abs(np.fft.fftshift(np.fft.fft2(f))).tolist()}


def build():
    lab08 = in08()
    lab08["noiseless_lags"] = in08_noiseless_peak()
    return {"generator": "tools/gen_education_estimation_fixtures.py",
            "versions": {"python": platform.python_version(), "numpy": np.__version__, "scipy": scipy.__version__,
                         "filterpy": filterpy.__version__},
            "IN06": in06(), "IN07": in07(), "IN08": lab08, "SP16": sp16()}


def close(a, b, path=""):
    if isinstance(a, dict):
        return all(close(a[k], b.get(k), f"{path}.{k}") for k in a if k != "versions")
    if isinstance(a, list):
        return len(a) == len(b) and all(close(x, y, path) for x, y in zip(a, b))
    if isinstance(a, float):
        ok = abs(a - b) <= 1e-12 * max(1, abs(a))
        if not ok:
            print(f"differs at {path}: {a} vs {b}")
        return ok
    return a == b


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="compare with the committed fixture instead of writing it")
    args = parser.parse_args()
    data = build()
    if args.check:
        if not FIXTURE.is_file():
            print(f"missing {FIXTURE}")
            return 1
        same = close(data, json.loads(FIXTURE.read_text()))
        print("fixture is current" if same else "fixture differs")
        return 0 if same else 1
    FIXTURE.parent.mkdir(parents=True, exist_ok=True)
    FIXTURE.write_text(json.dumps(data, indent=1) + "\n")
    print(f"wrote {FIXTURE.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
