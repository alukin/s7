#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate reference fixtures for the sampling, state-space, correlation and
2D elements from independent published implementations:

  * StateSpace       scipy.signal.dlsim
  * KalmanFilter     filterpy.kalman.KalmanFilter (update with the Joseph form, then predict)
  * Quantizer        the uniform characteristic (S. Spors, DSP lecture notes) evaluated with
                     numpy, plus the uencode example published by MathWorks
  * CrossCorrelation numpy.correlate(x, y, 'full'), c[k] = sum_n x[n+k] y[n], which is
                     MATLAB's xcorr R_xy(k); scipy.signal.correlation_lags gives the lags
  * Conv2D           scipy.signal.convolve2d
  * FFT2D            numpy.fft.fft2 and numpy.fft.fftshift

The C++ tests s7core_sampling_state_space_smoke and the s7spectral plugin's
correlation_image_smoke compare the S7 elements with these fixtures. The
Python packages are needed only to regenerate the fixtures, never to run the
tests:

  python3 -m venv /tmp/ref-venv && /tmp/ref-venv/bin/pip install scipy filterpy
  /tmp/ref-venv/bin/python tools/gen_element_reference_fixtures.py          # write
  /tmp/ref-venv/bin/python tools/gen_element_reference_fixtures.py --check  # compare
"""
import argparse
import json
import sys
from pathlib import Path

import numpy as np
import scipy
import scipy.signal
import filterpy
from filterpy.kalman import KalmanFilter as FilterpyKalman

ROOT = Path(__file__).resolve().parents[1]
CORE_FIXTURE = ROOT / "s7core" / "tests" / "fixtures" / "sampling_state_space_reference.json"
SPECTRAL_FIXTURE = ROOT / "s7spectral" / "tests" / "fixtures" / "correlation_image_reference.json"


def rng():
    return np.random.default_rng(20261130)


def quantizer_cases():
    r = rng()
    x = np.concatenate([r.uniform(-1.4, 1.4, 64), [0.0, 0.05, -0.05, 0.15, -0.15, 1.0, -1.0, 0.999, -1.0001]])
    cases = []
    for step in (0.1, 0.25):
        cases.append({"step": step, "characteristic": "mid_tread", "input": x.tolist(),
                      "output": (step * np.floor(x / step + 0.5)).tolist()})
        cases.append({"step": step, "characteristic": "mid_rise", "input": x.tolist(),
                      "output": (step * (np.floor(x / step) + 0.5)).tolist()})
    for bits, full_scale in ((3, 1.0), (5, 2.0), (8, 1.0)):
        delta = 2 * full_scale / 2 ** bits
        lo, hi = -2 ** (bits - 1), 2 ** (bits - 1) - 1
        xs = x * full_scale
        tread = np.clip(np.floor(xs / delta + 0.5), lo, hi) * delta
        rise = (np.clip(np.floor(xs / delta), lo, hi) + 0.5) * delta
        cases.append({"bits": bits, "full_scale": full_scale, "characteristic": "mid_tread", "input": xs.tolist(), "output": tread.tolist()})
        cases.append({"bits": bits, "full_scale": full_scale, "characteristic": "mid_rise", "input": xs.tolist(), "output": rise.tolist()})
    # MathWorks uencode example (Signal Processing Toolbox reference page):
    # uencode(-2:0.5:2, 5, 2, "signed") = [-16 -12 -8 -4 0 4 8 12 15]; codes times
    # the step 2*2/2^5 are the mid-tread levels.
    codes = np.array([-16, -12, -8, -4, 0, 4, 8, 12, 15])
    cases.append({"bits": 5, "full_scale": 2.0, "characteristic": "mid_tread", "input": np.arange(-2, 2.01, 0.5).tolist(),
                  "output": (codes * (4 / 32)).tolist(), "source": "MathWorks uencode example"})
    return cases


def state_space_cases():
    r = rng()
    cases = []
    # A damped two-state oscillator with one input and two outputs, D = 0.
    a = np.array([[0.95, 0.1], [-0.2, 0.9]]); b = np.array([[0.0], [0.1]]); c = np.array([[1.0, 0.0], [0.0, 1.0]])
    d = np.zeros((2, 1)); x0 = np.array([1.0, -0.5]); u = r.standard_normal((40, 1))
    _, y, x = scipy.signal.dlsim((a, b, c, d, 1.0), u, x0=x0)
    cases.append({"name": "two-state, D = 0", "A": a.tolist(), "B": b.tolist(), "C": c.tolist(), "initial_state": x0.tolist(),
                  "input": u.tolist(), "output": y.tolist()})
    # Three states, two inputs, one output, D nonzero.
    a = np.array([[0.5, 0.1, 0.0], [0.0, 0.6, 0.2], [0.1, 0.0, 0.7]]); b = np.array([[1.0, 0.0], [0.0, 0.5], [0.2, 0.3]])
    c = np.array([[1.0, -1.0, 0.5]]); d = np.array([[0.25, -0.75]]); x0 = np.zeros(3); u = r.standard_normal((30, 2))
    _, y, _ = scipy.signal.dlsim((a, b, c, d, 1.0), u, x0=x0)
    cases.append({"name": "three-state, two inputs, D != 0", "A": a.tolist(), "B": b.tolist(), "C": c.tolist(), "D": d.tolist(),
                  "initial_state": x0.tolist(), "input": u.tolist(), "output": y.reshape(-1, 1).tolist()})
    return cases


def kalman_cases():
    r = rng()
    cases = []
    # Scalar random walk measured in noise.
    for q, rr in ((0.01, 1.0), (0.5, 0.2)):
        truth = np.cumsum(r.normal(0, np.sqrt(q), 60)); z = truth + r.normal(0, np.sqrt(rr), 60)
        kf = FilterpyKalman(dim_x=1, dim_z=1)
        kf.x = np.array([[0.0]]); kf.P = np.array([[4.0]]); kf.F = np.array([[1.0]]); kf.H = np.array([[1.0]])
        kf.Q = np.array([[q]]); kf.R = np.array([[rr]])
        est, var = [], []
        for zk in z:
            kf.update(np.array([[zk]])); est.append([float(kf.x[0, 0])]); var.append([float(kf.P[0, 0])]); kf.predict()
        cases.append({"name": f"random walk q={q} r={rr}", "A": [[1.0]], "H": [[1.0]], "Q": [[q]], "R": [[rr]],
                      "initial_state": [0.0], "initial_covariance": [[4.0]], "measurements": z.reshape(-1, 1).tolist(),
                      "estimates": est, "variances": var})
    # Constant-velocity target, position measured.
    dt = 0.1
    a = np.array([[1.0, dt], [0.0, 1.0]]); h = np.array([[1.0, 0.0]])
    qm = 0.05 * np.array([[dt ** 3 / 3, dt ** 2 / 2], [dt ** 2 / 2, dt]]); rm = np.array([[0.04]])
    x = np.array([0.0, 1.0]); z = []
    for _ in range(80):
        x = a @ x + r.multivariate_normal([0, 0], qm); z.append([float((h @ x)[0] + r.normal(0, 0.2))])
    kf = FilterpyKalman(dim_x=2, dim_z=1)
    kf.x = np.array([[0.0], [0.0]]); kf.P = np.eye(2) * 10; kf.F = a; kf.H = h; kf.Q = qm; kf.R = rm
    est, var = [], []
    for zk in z:
        kf.update(np.array([zk])); est.append(kf.x[:, 0].tolist()); var.append(np.diag(kf.P).tolist()); kf.predict()
    cases.append({"name": "constant velocity", "A": a.tolist(), "H": h.tolist(), "Q": qm.tolist(), "R": rm.tolist(),
                  "initial_state": [0.0, 0.0], "initial_covariance": (np.eye(2) * 10).tolist(), "measurements": z,
                  "estimates": est, "variances": var})
    return cases


def correlation_cases():
    r = rng()
    cases = []
    n = 200
    x = r.standard_normal(n + 20)
    y = np.concatenate([np.zeros(7), x])[: n + 20] + 0.1 * r.standard_normal(n + 20)  # y lags x by 7 samples
    for window, max_lag in ((64, 12), (128, 20)):
        xw, yw = x[-window:], y[-window:]
        full = np.correlate(xw, yw, "full")                       # c[k] = sum x[n+k] y[n]
        lags = scipy.signal.correlation_lags(window, window, "full")
        keep = np.abs(lags) <= max_lag
        raw = full[keep]; kept = lags[keep]
        scalings = {"none": raw, "biased": raw / window, "unbiased": raw / (window - np.abs(kept)),
                    "coeff": raw / np.sqrt(np.dot(xw, xw) * np.dot(yw, yw))}
        for scaling, values in scalings.items():
            cases.append({"window": window, "max_lag": max_lag, "scaling": scaling, "x": x.tolist(), "y": y.tolist(),
                          "lags": kept.tolist(), "output": values.tolist(), "peak_lag": int(kept[np.argmax(values)])})
    return cases


def conv2d_cases():
    r = rng()
    frame_u8 = r.integers(0, 256, (9, 12)).astype(np.uint8)
    frame_f32 = r.standard_normal((7, 8)).astype(np.float32)
    kernels = {"sobel_x": [[1, 0, -1], [2, 0, -2], [1, 0, -1]], "box_2x3": [[1 / 6] * 3, [1 / 6] * 3],
               "asymmetric_3x2": [[1.0, -2.0], [0.5, 3.0], [-1.0, 0.25]], "unit": [[1.0]]}
    cases = []
    for name, kernel in kernels.items():
        for frame, input_type in ((frame_u8, "U8"), (frame_f32, "F32")):
            for mode in ("full", "same", "valid"):
                for boundary in ("fill", "wrap", "symm"):
                    if mode == "valid" and boundary != "fill":
                        continue  # boundary does not apply to valid output
                    fill = 7.0 if boundary == "fill" else 0.0
                    out = scipy.signal.convolve2d(frame.astype(np.float64), np.array(kernel), mode=mode, boundary=boundary,
                                                  fillvalue=fill)
                    cases.append({"kernel_name": name, "kernel": kernel, "input_type": input_type, "mode": mode,
                                  "boundary": boundary, "fill_value": fill, "frame": frame.astype(np.float64).tolist(),
                                  "output": out.tolist()})
    return cases


def fft2d_cases():
    r = rng()
    cases = []
    for rows, cols in ((8, 8), (6, 10), (16, 12)):
        frame = r.integers(0, 256, (rows, cols)).astype(np.float64)
        for norm in ("backward", "ortho", "forward"):
            for shift in (False, True):
                spectrum = np.fft.fft2(frame, norm=norm)
                if shift:
                    spectrum = np.fft.fftshift(spectrum)
                cases.append({"rows": rows, "cols": cols, "norm": norm, "shift": shift, "frame": frame.tolist(),
                              "real": spectrum.real.tolist(), "imag": spectrum.imag.tolist()})
    return cases


def build():
    versions = {"numpy": np.__version__, "scipy": scipy.__version__, "filterpy": filterpy.__version__}
    core = {"generator": "tools/gen_element_reference_fixtures.py", "versions": versions,
            "quantizer": quantizer_cases(), "state_space": state_space_cases(), "kalman": kalman_cases()}
    spectral = {"generator": "tools/gen_element_reference_fixtures.py", "versions": versions,
                "cross_correlation": correlation_cases(), "conv2d": conv2d_cases(), "fft2d": fft2d_cases()}
    return core, spectral


def close(a, b, tol=1e-12):
    if isinstance(a, dict):
        return a.keys() == b.keys() and all(close(a[k], b[k], tol) for k in a if k != "versions")
    if isinstance(a, list):
        return len(a) == len(b) and all(close(x, y, tol) for x, y in zip(a, b))
    if isinstance(a, float) or isinstance(b, float):
        return abs(a - b) <= tol * max(1.0, abs(a), abs(b))
    return a == b


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="compare with the committed fixtures instead of writing them")
    args = parser.parse_args()
    core, spectral = build()
    if args.check:
        ok = all(close(json.loads(path.read_text()), data) for path, data in ((CORE_FIXTURE, core), (SPECTRAL_FIXTURE, spectral)))
        print("fixtures current" if ok else "fixtures differ")
        return 0 if ok else 1
    for path, data in ((CORE_FIXTURE, core), (SPECTRAL_FIXTURE, spectral)):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(data, indent=1) + "\n")
        print(f"wrote {path.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
