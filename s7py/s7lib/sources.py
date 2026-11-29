# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Signal sources: oscillator, step and PWM.

They follow their domain's rate, as s7core's sources do: physical parameters (Hz, seconds)
become increments and sample counts in adopt_rate, before every run
(doc/S7_Sample_Rate_Model.md section 8).
"""
import math

from s7core.element import Element
from s7core.errors import SchemaError
from s7core.rate import duration_samples, rate_hz
from s7core.spec import GENERIC, Param, T

from ._ports import OUT, inp, out


class AnalogOscillator(Element):
    display_name = "Analog Oscillator"
    description = "Sinusoidal source, computed in its type"
    category = "sources"
    output_ports = OUT
    type_variables = (T,)
    parameters = GENERIC + (Param("amplitude", "value", 1.0, "Signal amplitude"),
                            Param("frequency_hz", "value", 1.0, "Frequency in Hz"),
                            Param("offset", "value", 0.0, "Added to the sine"),
                            Param("phase", "value", 0.0, "Initial phase (radians)"))
    stateful = True

    def __init__(self, element_id, params):
        super().__init__(element_id, params)
        self.amplitude = self.read(params, "amplitude")
        self.frequency = self.read(params, "frequency_hz")
        self.offset = self.read(params, "offset")
        if not math.isfinite(self.offset):
            raise SchemaError("AnalogOscillator offset must be finite.")
        self.increment = math.nan   # adopted with the rate
        self.phase = self.read(params, "phase")

    def adopt_rate(self, rate):
        self.increment = 2 * math.pi * self.frequency / rate_hz(rate)

    def step(self, inputs):
        self.outputs[0] = self.offset + self.amplitude * math.sin(self.phase)
        self.phase += self.increment
        if abs(self.phase) > 2 * math.pi:
            self.phase = math.fmod(self.phase, 2 * math.pi)


class StepGenerator(Element):
    """initial_value before start_time seconds (a whole number of samples at the element's rate),
    final_value from then on."""

    description = "Sigma step: initial_value before start_time seconds, final_value from then on"
    category = "sources"
    output_ports = OUT
    type_variables = (T,)
    parameters = GENERIC + (Param("start_time", "real", 0.0, "Seconds at initial_value before the step"),
                            Param("initial_value", "value", 0.0, "Level before start_time"),
                            Param("final_value", "value", 1.0, "Level at and after start_time"))
    stateful = True

    def __init__(self, element_id, params):
        super().__init__(element_id, params)
        self.start_time = self.read(params, "start_time")
        self.remaining = 0   # adopted with the rate
        self.initial = self.read(params, "initial_value")
        self.final = self.read(params, "final_value")
        if not (math.isfinite(self.initial) and math.isfinite(self.final)):
            raise SchemaError("Source parameters must be finite.")

    def adopt_rate(self, rate):
        self.remaining = duration_samples(rate, self.start_time, "start_time")

    def step(self, inputs):
        if self.remaining:
            self.outputs[0] = self.initial
            self.remaining -= 1
        else:
            self.outputs[0] = self.final


class PWM(Element):
    """Trailing-edge PWM, gate 1.0 or 0.0: the duty input is read at each carrier boundary,
    clamped to [0, 1] and held for the carrier period (period seconds: 2..65504 whole samples
    at the element's rate)."""

    description = "Trailing-edge PWM; duty latched at each carrier boundary"
    category = "sources"
    input_ports = (inp("duty"),)
    output_ports = (out("gate"),)
    type_variables = (T,)
    parameters = GENERIC + (Param("period", "real", 0.0001, "Carrier period in seconds (2..65504 samples)"),)
    stateful = True

    def __init__(self, element_id, params):
        super().__init__(element_id, params)
        self.period_seconds = self.read(params, "period")
        self.period = 0   # samples, adopted with the rate
        self.sample = 0
        self.duty = 0.0

    def adopt_rate(self, rate):
        period = duration_samples(rate, self.period_seconds, "period")
        if not 2 <= period <= 65504:
            raise SchemaError(f"PWM period must be 2..65504 samples; it is {period}.")
        self.period = period

    def step(self, inputs):
        if self.sample == 0:
            duty = inputs[0]
            if not math.isfinite(duty):
                raise RuntimeError("PWM duty must be finite.")
            self.duty = 0.0 if duty < 0.0 else (1.0 if duty > 1.0 else duty)
        self.outputs[0] = 1.0 if self.sample / self.period < self.duty else 0.0
        self.sample = (self.sample + 1) % self.period
