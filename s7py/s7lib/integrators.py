# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Integrators: forward Euler and the trapezoidal rule (implicit or sampled)."""
import math
import sys

from s7core.element import Element
from s7core.errors import SchemaError
from s7core.rate import rate_period
from s7core.spec import GENERIC, Param, T
from s7core.trapezoid import TrapezoidIntegration

from ._ports import IN, OUT



def _step_size(dt: float) -> float:
    """detail::integrator_step_size."""
    if not (math.isfinite(dt) and dt > 0):
        raise SchemaError("Integrator dt must be finite, positive and representable.")
    return dt


def _result(value: float) -> float:
    """detail::integrator_result."""
    if not math.isfinite(value):
        raise RuntimeError("Integrator produced a non-finite value.")
    return value


def _increment(a: float, b: float, half_dt: float) -> float:
    """detail::trapezoid_increment: (a + b) * half_dt, or a * half_dt + b * half_dt where the sum
    of two same-signed endpoints would overflow."""
    if ((a > 0 and b > 0) or (a < 0 and b < 0)) and abs(a) >= _MAX - abs(b):
        return a * half_dt + b * half_dt
    return (a + b) * half_dt


_MAX = sys.float_info.max


def _initial(value: float) -> float:
    """detail::integrator_initial."""
    if not math.isfinite(value):
        raise SchemaError("Integrator initial state must be finite.")
    return value


class EulerIntegrator(Element):
    """y[n+1] = y[n] + dt * x[n]; causal memory, so it can close a loop. dt is the step of the
    element's rate, adopted before every run (doc/S7_Sample_Rate_Model.md section 8)."""

    display_name = "Forward Euler Integrator"
    description = "Integrates the input with forward Euler."
    category = "filters"
    input_ports, output_ports = IN, OUT
    type_variables = (T,)
    parameters = GENERIC + (Param("initial_value", "value", 0.0, "y[0]"),
                            Param("substeps", "int", 1, "Internal steps per outer dt; s7py supports 1 only", 1, 32))
    memory = True
    stateful = True

    def __init__(self, element_id, params):
        super().__init__(element_id, params)
        if self.read(params, "substeps") != 1:
            raise SchemaError("EulerIntegrator substeps greater than 1 are not supported by s7py")
        self.dt = math.nan   # adopted with the rate
        self.outputs[0] = _initial(self.read(params, "initial_value"))

    def adopt_rate(self, rate):
        self.dt = _step_size(rate_period(rate))

    def step(self, inputs):
        self.outputs[0] = self.outputs[0] + inputs[0] * self.dt


# Implicit trapezoid: each state converged within 8 machine epsilons
# (s7l2/docs/TRAPEZOID_INTEGRATION.md); the iteration limit belongs to the graph's coupled stage.
TRAPEZOID_TOLERANCE = math.ldexp(1.0, 4 - 53)
_DENORM_MIN = math.ldexp(1.0, -1074)


class TrapezoidIntegrator(Element, TrapezoidIntegration):
    """mode "implicit" (default): y[n+1] = y[n] + dt/2 * (f(y[n]) + f(y[n+1])), solved by
    Graph together with every other implicit state; causal memory.
    mode "sampled": y[n] = y[n-1] + dt/2 * (x[n] + x[n-1]) of supplied samples; direct feedthrough.
    """

    display_name = "Trapezoid Integrator"
    description = ("Integrates the input with the trapezoidal rule. Default implicit mode solves coupled "
                   "endpoint states together and supplies causal memory. Its bounded fixed-point solve reports "
                   "nonconvergence; reduce dt if it fails. Sampled mode instead integrates supplied samples "
                   "with direct feedthrough.")
    category = "filters"
    input_ports, output_ports = IN, OUT
    type_variables = (T,)
    parameters = GENERIC + (Param("initial_value", "value", 0.0, "y[0]"), Param(
        "mode", "enum", "implicit",
        "implicit: y[n+1]=y[n]+dt/2*(f[n]+f[n+1]), with jointly solved feedback states; only supported "
        "side-effect-free trial dependencies may vary with the endpoint. sampled: y[n]=y[n-1]+dt/2*(input[n-1]+"
        "input[n]); first call records input and leaves initial_value unchanged. Sampled mode cannot alone close "
        "a feedback loop.",
        enum_values=("implicit", "sampled")))
    stateful = True

    def __init__(self, element_id, params):
        super().__init__(element_id, params)
        self.implicit = self.read(params, "mode") == "implicit"
        self.memory = self.implicit
        self.half_dt = math.nan   # adopted with the rate
        self.outputs[0] = _initial(self.read(params, "initial_value"))
        self.previous = None
        self.base_value = self.base_input = self.candidate = 0.0

    def adopt_rate(self, rate):
        self.half_dt = _step_size(rate_period(rate) / 2)

    def step(self, inputs):
        if self.implicit:  # the graph's coupled stage steps it, as s7core's NodeRuntime does
            raise RuntimeError("an implicit TrapezoidIntegrator is stepped by the graph's coupled numerical stage")
        x = inputs[0]
        if self.previous is not None:
            self.outputs[0] = _result(self.outputs[0] + _increment(x, self.previous, self.half_dt))
        self.previous = x

    def implicit_trapezoid_enabled(self):
        return self.implicit

    def prepare_trapezoid_step(self, inputs):
        """Forward-Euler predictor from the published state and its current derivative."""
        self.base_value, self.base_input = self.outputs[0], _result(inputs[0])
        self.candidate = _result(self.base_value + self.base_input * (self.half_dt * 2))

    def correct_trapezoid_candidate(self, inputs) -> bool:
        """Trapezoidal correction from the derivative at the published candidate; True once converged
        (TrapezoidIntegratorT::correct_trapezoid_candidate: relative to the largest of the candidate,
        the published state and the step's base value)."""
        self.candidate = _result(self.base_value + _increment(self.base_input, _result(inputs[0]), self.half_dt))
        candidate, current = self.candidate, self.outputs[0]
        scale = max(abs(candidate), abs(current), abs(self.base_value))
        if scale == 0:
            return True
        if scale > 1:   # normalized first, so that the difference of opposite signs cannot overflow
            return abs(candidate / scale - current / scale) <= TRAPEZOID_TOLERANCE
        return abs(candidate - current) <= max(_DENORM_MIN, TRAPEZOID_TOLERANCE * scale)

    def publish_trapezoid_candidate(self):
        self.outputs[0] = self.candidate
