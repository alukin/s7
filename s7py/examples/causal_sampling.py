# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Reproduce the Scientific Foundation article. Run from s7py with
PYTHONPATH=. python3 examples/causal_sampling.py
"""
from fractions import Fraction
from math import cos, isclose, log10, pi, sin, sqrt

from s7lib.integrators import EulerIntegrator


def measure(signal, fs, intervals, subdivisions=1024):
    """Replay completed intervals. The observer alone reads between knots."""
    integrator = EulerIntegrator("reconstruction", {"initial_value": signal(0)})
    integrator.adopt_rate(Fraction(fs * subdivisions))
    energy = 0.0
    previous = signal(0)
    for k in range(intervals):
        current = signal((k + 1) / fs)
        slope = (current - previous) * fs
        for j in range(subdivisions):
            reference = signal((k + j / subdivisions) / fs)
            energy += (reference - integrator.outputs[0]) ** 2
            integrator.step([slope])
        if abs(integrator.outputs[0] - current) > 1e-10:
            raise ArithmeticError("Reconstruction missed a knot")
        previous = current
    return sqrt(energy / (intervals * subdivisions))


def main():
    omega = 2 * pi * 1000
    reference = 1 / sqrt(2)  # 1 V peak sine, one complete cycle
    print("kHz     RMS (%)   analytic (%)    ceiling (%)    Q (dB)")
    for n in (8, 16, 32, 64):
        fs = n * 1000
        rms = measure(lambda t: sin(omega * t), fs, n)
        # Integrate x^2, chord^2 and -2*x*chord over a complete cycle.
        a = omega / fs
        exact = sqrt(0.5 + (2 + cos(a)) / 6 - (sin(a / 2) / (a / 2)) ** 2)
        bound = a ** 2 / (sqrt(2) * pi ** 2)
        # Allow for quadrature, roundoff and cancellation in the closed form.
        if not isclose(rms, exact, abs_tol=1e-10, rel_tol=0) or rms > bound:
            raise ArithmeticError((fs, rms, exact, bound))
        relative = rms / reference
        quality = -20 * log10(relative)
        print(f"{n:3} {100*relative:11.5f} {100*exact/reference:13.5f}"
              f" {100*bound/reference:13.8f} {quality:10.3f}")

    # At the Nyquist boundary every knot is zero in exact arithmetic.
    hidden = measure(lambda t: sin(8000 * pi * t), 8000, 8)
    if abs(hidden - 1 / sqrt(2)) > 1e-10:
        raise ArithmeticError(hidden)
    print(f"Hidden 4 kHz sine at 8 kHz sampling: {hidden/reference:.2%} RMS error")


if __name__ == "__main__":
    main()
