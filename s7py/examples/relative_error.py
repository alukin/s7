"""Reproduce Table 1 in From Natural Numbers to Continuous Signals.

From the root of the S7 repo run
    PYTHONPATH=s7py python3 s7py/examples/relative_error.py
Uses the S7 Python element and the standard library. Source time is in
seconds and amplitudes in volts. Known one-period playback delay is removed.
"""
from fractions import Fraction
from math import isqrt, log10, sqrt

from s7lib.integrators import EulerIntegrator


def code(k, n, bits):
    """Round 2**bits times the pulse at k/n using integer operations."""
    a = 2 * (1 << bits) * k * (n - k)
    d = n * n
    j = isqrt(2 * a * a) // d
    return j + int(8 * a * a > ((2 * j + 1) * d) ** 2)


def compare(n, bits):
    levels = 1 << bits
    q = [code(k, n, bits) for k in range(n + 1)]
    assert all(0 <= v < levels for v in q)
    y = EulerIntegrator("out", {"initial_value": q[0] / levels})
    y.adopt_rate(Fraction(4 * n))
    energy = peak = 0.0
    h = 1 / n
    c = 2 * sqrt(2)
    analytic = 0.0
    for k in range(n):
        slope = n * (q[k+1] - q[k]) / levels
        t0 = k / n
        y0 = y.outputs[0]
        # Closed five-point Newton-Cotes (Boole) integrates the quartic.
        for j, weight in enumerate((7, 32, 12, 32, 7)):
            t = t0 + j / (4*n)
            error = c * t * (1-t) - y.outputs[0]
            energy += weight * error**2
            peak = max(peak, abs(error))
            if j < 4:
                y.step([slope])
        # These test cases have dyadic steps and exact binary64 updates.
        assert y.outputs[0] == q[k+1] / levels
        t = 0.5 - slope / (2*c)
        if t0 < t < t0+h:
            peak = max(peak, abs(c*t*(1-t) - y0 - slope*(t-t0)))
        # Independent integral of the squared error in local time.
        # e(t0+s) = a + b*s - c*s**2.
        a = c*t0*(1-t0) - q[k]/levels
        b = c*(1-2*t0) - slope
        analytic += (a*a*h + a*b*h**2 + (b*b-2*a*c)*h**3/3
                     - b*c*h**4/2 + c*c*h**5/5)
    rms = sqrt(energy / (90*n))
    assert abs(rms - sqrt(analytic)) < 1e-13  # volts, binary64 roundoff
    relative = rms * sqrt(15) / 2
    peak_ratio = peak * sqrt(2)
    ceiling = h*h + sqrt(15)/(4*levels)
    assert relative <= ceiling and peak_ratio <= h*h + 1/(sqrt(2)*levels)
    return ceiling, relative, peak_ratio, -20 * log10(relative)


if __name__ == "__main__":
    print(" N   b   bits    RMS bound    RMS error   peak error     dB")
    for n, bits in [(32, 11), (32, 16), (64, 10), (64, 11)]:
        bound, rms, peak, db = compare(n, bits)
        print(f"{n:2}  {bits:2}  {(n+1)*bits:5}  {bound:11.5%} "
              f"{rms:11.5%} {peak:12.5%} {db:7.3f}")
