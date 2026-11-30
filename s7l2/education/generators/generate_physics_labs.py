#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: CC0-1.0
"""FN07–FN10: analogy, conservation, causal memory and discretization.

Drawing helpers only; the graphs are explicit S7 blocks and no numerical
solver lives here. Each lab's equations and oracle are in its guide and in
s7tests/education_physics_reference.hpp.
"""
import json
import math
from generate_foundations import diagram_path, Drawing
from generate_linear_labs import note_height

MIT = 'https://ocw.mit.edu/courses/6-003-signals-and-systems-fall-2011/resources/mit6_003f11_lec{}/'
LABS = {
    'FN07': ('fn07_physical_analogy', 'FN07-physical-analogy', 'A circuit and a spring obey one equation', .01, 10, '04'),
    'FN08': ('fn08_energy_drift', 'FN08-energy-drift', 'Which rule keeps the energy?', .1, 20, '07'),
    'FN09': ('fn09_causal_memory', 'FN09-causal-memory', 'Where must the memory go?', 1, 12, '02'),
    'FN10': ('fn10_continuous_discrete', 'FN10-continuous-discrete', 'Same circuit, two discrete models', .01, 3, '07'),
}


class Lab(Drawing):
    def wire_from(self, source, port_out, target, port_in=0, *, observer=False, bends=()):
        """Like Drawing.wire, from any output port of the source."""
        if not observer:
            self.connections.append(dict(from_element=source, from_port=port_out, to_element=target, to_port=port_in))
        self.wires.append(dict(id=f'w{len(self.wires)}', **{'from': {'port': [source, 'out', port_out]},
                                                            'to': {'port': [target, 'in', port_in]}}, bends=list(bends)))

    def scope(self, channels, x, y, ident='scope', title='Compare the named signals'):
        """channels: (name, source, source_port, unit)."""
        self.nodes.append(dict(id=ident, position=[x, y], observer=True, type='Scope', title=title,
                               params=dict(channel_count=len(channels), channel_names=[c[0] for c in channels],
                                           channel_units=[c[3] for c in channels])))
        for port, (_, source, out, _) in enumerate(channels):
            self.wire_from(source, out, ident, port, observer=True)


def second_order(d, prefix, labels, weights, y, units):
    """Drive → weighted sum (acceleration) → two Euler integrators, as in CT02."""
    drive, rate_name, state_name = labels
    d.element(prefix + '_drive', 'Constant', dict(value=1), 3, y, drive)
    d.element(prefix + '_rate_of_change', 'Adder', dict(weights=weights), 20, y,
              f'{rate_name} = {weights[0]:g}·drive − {-weights[1]:g}·{prefix}_rate − {-weights[2]:g}·{prefix}_state')
    d.element(prefix + '_rate', 'EulerIntegrator', dict(initial_value=0), 37, y, f'{units[1]}: starts at 0')
    d.element(prefix + '_state', 'EulerIntegrator', dict(initial_value=0), 54, y, f'{units[0]}: starts at 0')
    d.wire(prefix + '_drive', prefix + '_rate_of_change', 0)
    d.wire(prefix + '_rate', prefix + '_rate_of_change', 1, bends=([48, y + 2], [48, y + 9], [18, y + 9], [18, y + 4]))
    d.wire(prefix + '_state', prefix + '_rate_of_change', 2, bends=([65, y + 2], [65, y + 11], [16, y + 11], [16, y + 6]))
    d.wire(prefix + '_rate_of_change', prefix + '_rate')
    d.wire(prefix + '_rate', prefix + '_state')


def energy(d, prefix, x_source, x_port, v_source, v_port, x, y, title):
    d.element(prefix + '_x2', 'Multiply', {}, x, y, 'x²')
    d.element(prefix + '_v2', 'Multiply', {}, x, y + 7, 'v²')
    d.element(prefix + '_energy', 'Adder', dict(weights=[.5, .5]), x + 15, y + 3, title)
    d.wire_from(x_source, x_port, prefix + '_x2', 0)
    d.wire_from(x_source, x_port, prefix + '_x2', 1)
    d.wire_from(v_source, v_port, prefix + '_v2', 0)
    d.wire_from(v_source, v_port, prefix + '_v2', 1)
    d.wire(prefix + '_x2', prefix + '_energy', 0)
    d.wire(prefix + '_v2', prefix + '_energy', 1)


def make(lab):
    ident, slug, title, h, duration, lecture = LABS[lab]
    d = Lab()
    if lab == 'FN07':
        # L=1 H, R=0.5 Ω, C=0.25 F, V=1 V  ↔  m=1 kg, b=0.5 N·s/m, k=4 N/m, F=1 N.
        second_order(d, 'circuit', ('Source: 1 V', 'di/dt (A/s)', 'q'), [1, -.5, -4], 20, ('Charge q (C)', 'Current i (A)'))
        second_order(d, 'spring', ('Force: 1 N', 'dv/dt (m/s²)', 'x'), [1, -.5, -4], 36, ('Displacement x (m)', 'Velocity v (m/s)'))
        d.scope([('charge', 'circuit_state', 0, 'C'), ('current', 'circuit_rate', 0, 'A')], 72, 18, 'circuit_scope', 'Circuit: q (C), i (A)')
        d.scope([('displacement', 'spring_state', 0, 'm'), ('velocity', 'spring_rate', 0, 'm/s')], 72, 34, 'spring_scope',
                'Spring: x (m), v (m/s)')
        question = 'Why do a circuit and a spring draw the same curve?'
        prediction = 'Both settle at 0.25 (C or m) with ζ = 0.125 and ω₀ = 2 rad/s. The two Scopes show identical numbers in different units.'
        experiment = 'Change circuit_rate_of_change weights to [1, −2, −4] (R = 2 Ω). Which spring weight must change to match it again?'
        sheet = (430, 330)
    elif lab == 'FN08':
        # x' = v, v' = −x (ω = 1 rad/s), x(0) = 1, v(0) = 0.
        d.element('euler_x', 'EulerIntegrator', dict(initial_value=1), 6, 18, 'Euler x: starts at 1')
        d.element('euler_v', 'EulerIntegrator', dict(initial_value=0), 22, 18, 'Euler v: starts at 0')
        d.element('euler_minus', 'Gain', dict(factor=-1), 14, 26, 'Acceleration = −x')
        d.wire('euler_v', 'euler_x'); d.wire('euler_x', 'euler_minus'); d.wire('euler_minus', 'euler_v')
        d.element('symplectic', 'SymplecticIntegrator', dict(initial_position=1, initial_velocity=0), 14, 36,
                  'Symplectic Euler: v first, then x')
        d.element('symplectic_minus', 'Gain', dict(factor=-1), 14, 45, 'Acceleration = −x')
        d.wire_from('symplectic', 0, 'symplectic_minus'); d.wire('symplectic_minus', 'symplectic')
        d.element('trapezoid_x', 'TrapezoidIntegrator', dict(initial_value=1), 6, 54, 'Trapezoid x: starts at 1')
        d.element('trapezoid_v', 'TrapezoidIntegrator', dict(initial_value=0), 22, 54, 'Trapezoid v: starts at 0')
        d.element('trapezoid_minus', 'Gain', dict(factor=-1), 14, 62, 'Acceleration = −x')
        d.wire('trapezoid_v', 'trapezoid_x'); d.wire('trapezoid_x', 'trapezoid_minus'); d.wire('trapezoid_minus', 'trapezoid_v')
        energy(d, 'euler', 'euler_x', 0, 'euler_v', 0, 40, 18, 'Euler energy (J)')
        energy(d, 'symplectic', 'symplectic', 0, 'symplectic', 1, 40, 36, 'Symplectic energy (J)')
        energy(d, 'trapezoid', 'trapezoid_x', 0, 'trapezoid_v', 0, 40, 54, 'Trapezoid energy (J)')
        d.scope([('euler', 'euler_energy', 0, 'J'), ('symplectic', 'symplectic_energy', 0, 'J'),
                 ('trapezoid', 'trapezoid_energy', 0, 'J')], 64, 36, 'energy_scope', 'Energy of each rule (J)')
        question = 'A frictionless spring keeps its energy. Do the numerical rules?'
        prediction = 'Exact energy 0.5 J. Euler grows by (1+h²) per step: 0.5·1.01¹⁹⁹ ≈ 3.62 J at the last sample. Trapezoid stays 0.5 J; symplectic oscillates near it.'
        experiment = 'Set Run frequency 5 Hz (h = 0.2 s), 20 s. Predict Euler: 0.5·1.04⁹⁹ ≈ 24 J at the last sample. Does the symplectic band widen?'
        sheet = (420, 370)
    elif lab == 'FN09':
        # Two first-order loops with a = 0.5 and u = 1 V from n = 0.
        d.element('input', 'Constant', dict(value=1), 3, 22, 'Input u = 1 V')
        d.element('sum_a', 'Adder', dict(weights=[1, 1]), 20, 18, 'y = u + a·(previous y)')
        d.element('memory_a', 'Delay', dict(initial_value=0), 36, 18, 'Previous y: starts at 0 V')
        d.element('gain_a', 'Gain', dict(factor=.5), 28, 26, 'a = 0.5')
        d.wire('input', 'sum_a', 0); d.wire('sum_a', 'memory_a'); d.wire('memory_a', 'gain_a'); d.wire('gain_a', 'sum_a', 1)
        d.element('delayed_input', 'Delay', dict(initial_value=0), 12, 36, 'Previous u: starts at 0 V')
        d.element('sum_b', 'Adder', dict(weights=[1, 1]), 28, 36, 'w = previous u + a·(previous w)')
        d.element('memory_b', 'Delay', dict(initial_value=0), 44, 36, 'Previous w: starts at 0 V')
        d.element('gain_b', 'Gain', dict(factor=.5), 36, 44, 'a = 0.5')
        d.wire('input', 'delayed_input'); d.wire('delayed_input', 'sum_b', 0); d.wire('sum_b', 'memory_b')
        d.wire('memory_b', 'gain_b'); d.wire('gain_b', 'sum_b', 1)
        d.scope([('feedback_delay', 'sum_a', 0, 'V'), ('input_delay', 'sum_b', 0, 'V')], 58, 26)
        question = 'A loop needs memory. Does it matter where it sits?'
        prediction = 'y: 1, 1.5, 1.75, 1.875 V. w: 0, 1, 1.5, 1.75 V — the same sequence one sample later.'
        experiment = 'Delete memory_a and wire sum_a straight into gain_a. Run: Studio refuses the loop. Why is y = u + 0.5 y not a step rule?'
        sheet = (380, 300)
    else:
        # RC low-pass τ = 0.1 s driven by a 2 Hz, 1 V sine.
        tau = .1
        p = math.exp(-h / tau)
        d.element('source', 'AnalogOscillator', dict(amplitude=1, frequency_hz=2), 3, 28, 'Input: 1 V sine at 2 Hz')
        d.element('zoh_in', 'Gain', dict(factor=1 - p), 20, 22, f'Input weight 1 − e^(−h/τ) = {1 - p:.6g}')
        d.element('zoh_sum', 'Adder', dict(weights=[1, 1]), 36, 22, 'Zero-order-hold RC model')
        d.element('zoh_memory', 'Delay', dict(initial_value=0), 52, 22, 'Previous output: 0 V')
        d.element('zoh_pole', 'Gain', dict(factor=p), 44, 30, f'Pole e^(−h/τ) = {p:.6g}')
        d.wire('source', 'zoh_in'); d.wire('zoh_in', 'zoh_sum', 0); d.wire('zoh_sum', 'zoh_memory')
        d.wire('zoh_memory', 'zoh_pole'); d.wire('zoh_pole', 'zoh_sum', 1)
        d.element('euler_error', 'Adder', dict(weights=[10, -10]), 20, 40, '(u − v)/τ with τ = 0.1 s (V/s)')
        d.element('euler_state', 'EulerIntegrator', dict(initial_value=0), 36, 40, 'Forward-Euler capacitor v: 0 V')
        d.wire('source', 'euler_error', 0); d.wire('euler_state', 'euler_error', 1); d.wire('euler_error', 'euler_state')
        # Gain and phase are read from the Scope at steady state: the Frequency
        # response viewer needs a single input pulse and refuses a sine.
        d.scope([('input', 'source', 0, 'V'), ('zoh', 'zoh_memory', 0, 'V'), ('euler', 'euler_state', 0, 'V')], 64, 32)
        question = 'Does a discrete model reproduce the circuit, or only approximate it?'
        prediction = 'Circuit at 2 Hz: gain 0.623, phase −51.5°. Poles at h = 0.01 s: circuit and ZOH model e^(−h/τ) = 0.9048, Euler 1 − h/τ = 0.9.'
        experiment = 'Set Run frequency 20 Hz and update zoh_pole and zoh_in for h = 0.05 s (guide table). The ZOH model keeps the circuit pole; which model is closer to the circuit?'
        sheet = (400, 320)

    frame_width = int(sheet[0] * 96 / 25.4) - 100
    notes = (f'**{lab} — {title}**  \n'
             f'**{question}** Run **{duration:g} s at {1 / h:g} Hz**, then open the Scopes.  \n'
             f'{prediction}  \n{experiment}  \n'
             f'[Open {lab} student lab](qrc:/s7studio/help/education/labs/{slug}/README.md)'
             f' · [MIT teaching materials]({MIT.format(lecture)}) · [S7 integrator rules](qrc:/s7studio/help/docs/INTEGRATORS.md)')
    return dict(id=ident, dt=h, description=f'Original S7 lesson {lab}; see its linked student guide.',
                document_kind='s7.diagram',
                studio_run=dict(runtime_seconds=duration, clear_scope_traces=True),
                sheet=dict(orientation='landscape', width_mm=sheet[0], height_mm=sheet[1]),
                schema=dict(name=f'{lab} — {title}', dt=h, elements=d.elements, connections=d.connections),
                probes=[], diagram=dict(grid=dict(step=20, mm_per_step=5.291666666666667),
                                        nodes=d.nodes, wires=d.wires, text_frames=[dict(id='notes', position=[2, 1],
                                        params=dict(text=notes, text_format='markdown', width=frame_width,
                                                    height=max(260, note_height(notes, 18, frame_width)), font_size=18))]))


if __name__ == '__main__':
    for lab, (ident, *_) in LABS.items():
        diagram_path(ident + '.s7diagram').write_text(json.dumps(make(lab), indent=2) + '\n')
