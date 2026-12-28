# SPDX-License-Identifier: GPL-3.0-or-later
"""Enclose sampled accuracy and reconstructed pendulum-free phase observables."""

from fractions import Fraction

from flint import acb, arb, fmpq

from reference import ball_reference, bounds, rational


class Maximum:
    def __init__(self):
        self.lower = arb(0)
        self.upper = arb(0)
        self.count = 0

    def add(self, difference):
        magnitude = abs(difference)
        self.lower = max(self.lower, magnitude.lower())
        self.upper = max(self.upper, magnitude.upper())
        self.count += 1

    def record(self):
        return {"count": self.count,
                "interval": [str(bounds(self.lower)[0]), str(bounds(self.upper)[1])]}


def hermite_crossing(q0, v0, q1, v1, rate):
    """Enclose a downward crossing as a fraction of its sample interval."""
    if not (q0 > 0 and (q1 < 0 or q1.is_zero())):
        raise ArithmeticError("Hermite crossing lacks a certified downward sign bracket")
    h = arb(fmpq(1, rate))
    start_slope, end_slope = h * v0, h * v1
    # Derivative Bernstein coefficients bound the slope over the full interval.
    middle_slope = 3 * (q1-q0) - start_slope - end_slope
    min_speed = min(-d.upper() for d in (start_slope, middle_slope, end_slope))
    if not min_speed > 0:
        raise ArithmeticError("Hermite crossing has no certified strictly negative slope")
    if q1.is_zero():
        return arb(1)
    quadratic = 3 * (q1-q0) - 2*start_slope - end_slope
    cubic = 2 * (q0-q1) + start_slope + end_slope
    left, right = arb(0), arb(1)
    for _ in range(68):
        mid = (left + right) / 2
        q = ((cubic*mid + quadratic)*mid + start_slope)*mid + q0
        if q > 0:
            left = mid
        elif q < 0:
            right = mid
        else:
            return mid + arb(0, (q.abs_upper()/min_speed).upper())
    return (left + right) / 2 + arb(0, (right-left) / 2)


def reference_grid(model, rate, duration):
    evaluate = ball_reference(model)
    if model.case == "duffing":
        return [evaluate(arb(fmpq(n, rate))) for n in range(rate*duration+1)]
    # Compute radius directly so the radial certificate does not acquire
    # rounding uncertainty from two trigonometric projections.
    r0 = rational(model.initial[0])
    a = rational(model.parameters[0])
    k = 1/(r0*r0) - 1
    increment = -2*a/rate
    return [(1/(1+k*(increment*n).exp())).sqrt() for n in range(rate*duration+1)]


class Duffing:
    def __init__(self, model, reference, rate, stride, duration):
        self.amplitude = rational(model.initial[0])
        omega = (1+self.amplitude**2).sqrt()
        m = self.amplitude**2/(2*omega**2)
        self.period = 4*acb(m).elliptic_k().real/omega
        self.frequency = 2*arb.pi()/self.period
        count = (duration/self.period + arb(fmpq(3, 4))).floor().unique_fmpz()
        if count is None:
            raise ArithmeticError("Unresolved analytic downward crossing count")
        self.crossings = [(index+arb(fmpq(1, 4)))*self.period for index in range(int(count))]
        self.rate, self.stride, self.reference = rate, stride, reference
        self.position, self.phase, self.interpolation = Maximum(), Maximum(), Maximum()
        self.previous = None
        self.observed_count = 0
        self.issues = []
        for exact in self.crossings:
            before = (exact*rate).floor().unique_fmpz()
            if before is None:
                self.issues.append("uncertain exact crossing grid bracket")
                continue
            before = int(before)
            left = reference[before*stride]
            right = reference[(before+1)*stride]
            try:
                fraction = hermite_crossing(*left, *right, rate)
            except ArithmeticError as error:
                self.issues.append(str(error))
                continue
            self.interpolation.add(((before+fraction)/rate-exact)*self.frequency)

    def push(self, n, point):
        q, v = point
        self.position.add((q-self.reference[n*self.stride][0])/self.amplitude)
        if self.previous and self.previous[0] > 0 and (q < 0 or q.is_zero()):
            crossing_index = self.observed_count
            self.observed_count += 1
            if crossing_index < len(self.crossings):
                try:
                    fraction = hermite_crossing(*self.previous, q, v, self.rate)
                except ArithmeticError as error:
                    self.issues.append(str(error))
                else:
                    self.phase.add(((n-1+fraction)/self.rate-self.crossings[crossing_index])*self.frequency)
        self.previous = point

    def report(self):
        if self.observed_count != len(self.crossings):
            self.issues.append("downward crossing count differs from the exact trajectory")
        return {"amplitude_normalized_position": self.position.record(), "phase_rad": self.phase.record(),
                "analytic_crossing_interpolation_rad": self.interpolation.record(),
                "expected_downward_crossings": len(self.crossings), "observed_downward_crossings": self.observed_count,
                "observable_issues": self.issues}


class Stuart:
    def __init__(self, model, reference, rate, stride, late_multiplier):
        self.reference, self.stride = reference, stride
        self.increment = rational(model.parameters[1])/rate
        self.late_time = Fraction(late_multiplier)/Fraction(model.parameters[0])
        self.late_sample = self.late_time*rate
        self.allowed_increment = arb(fmpq(9, 10))*arb.pi()
        self.angle = arb(0)
        self.previous = None
        self.maxima = {name: (Maximum(), Maximum()) for name in ("overall", "transient", "late")}
        self.issues = []

    def push(self, n, point):
        x, y = point
        radius = (x*x+y*y).sqrt()
        if not radius > 0:
            self.issues.append(f"zero or unresolved radius at publication {n}")
            return
        if self.previous is not None:
            last_x, last_y = self.previous
            delta = arb.atan2(last_x*y-last_y*x, last_x*x+last_y*y)
            if not delta.abs_upper() < self.allowed_increment:
                self.issues.append(f"sampled angle increment too close to pi at publication {n}")
            self.angle += delta-self.increment
        self.previous = point
        window = "late" if n >= self.late_sample else "transient"
        for name in ("overall", window):
            radial, phase = self.maxima[name]
            radial.add(radius-self.reference[n*self.stride])
            phase.add(self.angle)

    def report(self):
        windows = {name: {"radius": radial.record(), "phase_rad": phase.record()}
                   for name, (radial, phase) in self.maxima.items()}
        return {**windows["overall"], "windows": windows, "late_start_time": str(self.late_time),
                "observable_issues": self.issues}
