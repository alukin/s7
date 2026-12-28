#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: CC0-1.0

"""Generate the Studio gallery of parameters driven by signals."""

import json
from pathlib import Path

from diagram_layout import GRID_MM, GRID_PX, fit


FOLDER = Path(__file__).resolve().parents[1] / 'examples' / 'modulation'
DT = 0.001


def save(name, seconds, description, blocks, connections, channels, scope_position):
    elements = [dict(id=key, type=kind, params=params) for key, kind, params, _, _ in blocks]
    nodes = [dict(id=key, position=position, title=title) for key, _, _, position, title in blocks]
    nodes.append(dict(id='modulation_scope', position=scope_position, observer=True, type='Scope',
                      params=dict(channel_count=len(channels),
                                  channel_names=[label for label, _, _ in channels],
                                  channel_units=[unit for _, _, unit in channels])))
    observations = [(source, 0, 'modulation_scope', i) for i, (_, source, _) in enumerate(channels)]
    wires = [{'id': f'w{i}', 'from': {'port': [source, 'out', output]},
              'to': {'port': [target, 'in', input_]}, 'bends': []}
             for i, (source, output, target, input_) in enumerate(connections + observations, 1)]
    notes = (description + '\n\n'
             f'Choose **Run** for {seconds} s at 1 kHz. Open **modulation_scope** to compare the traces.')
    document = {
        'id': name, 'dt': DT, 'document_kind': 's7.diagram',
        'studio_run': {'runtime_seconds': seconds, 'clear_scope_traces': True},
        'schema': {
            'name': name, 'dt': DT, 'elements': elements,
            'connections': [dict(from_element=source, from_port=output, to_element=target, to_port=input_)
                            for source, output, target, input_ in connections],
        },
        'probes': [dict(name=label, element=source, port=0, unit=unit) for label, source, unit in channels],
        'diagram': {
            'grid': {'step': GRID_PX, 'mm_per_step': GRID_MM},
            'nodes': nodes, 'wires': wires,
            'text_frames': [{'id': 'notes', 'position': [2, 2], 'params': {
                'text': notes, 'text_format': 'markdown',
                'fill_color': '#e8f5ed', 'line_color': '#427754', 'text_color': '#173e29',
            }}],
        },
    }
    path = FOLDER / (name.replace('_', '-') + '.s7diagram')
    path.write_text(json.dumps(fit(document), indent=2, ensure_ascii=False) + '\n', encoding='utf-8')


def generate():
    FOLDER.mkdir(parents=True, exist_ok=True)
    save('pid_gain_schedule', 7,
         '**PID gain schedule**  \n'
         'Step sources drive the Kp and Ki ports at 2 s and 4 s. Compare the plant output and the controller command.',
         [
             ('reference', 'Constant', {'value': 0.5}, [2, 15], 'Reference'),
             ('kp_schedule', 'StepGenerator', {'initial_value': 0.5, 'final_value': 1.5, 'start_time': 2},
              [2, 23], 'Kp schedule'),
             ('ki_schedule', 'StepGenerator', {'initial_value': 0.15, 'final_value': 0.55, 'start_time': 4},
              [2, 31], 'Ki schedule'),
             ('controller', 'PIDController', {'kd': 0}, [20, 17], 'PID controller'),
             ('rate', 'Adder', {'weights': [2, -2]}, [36, 17], '2(u − y)'),
             ('output', 'EulerIntegrator', {'initial_value': 0}, [51, 17], 'Plant output y'),
         ],
         [('reference', 0, 'controller', 0), ('output', 0, 'controller', 1),
          ('kp_schedule', 0, 'controller', 2), ('ki_schedule', 0, 'controller', 3),
          ('controller', 0, 'rate', 0), ('output', 0, 'rate', 1), ('rate', 0, 'output', 0)],
         [('Kp', 'kp_schedule', ''), ('Ki', 'ki_schedule', '1/s'), ('Command', 'controller', ''),
          ('Output', 'output', ''), ('Reference', 'reference', '')],
         [66, 24])

    save('rc_time_constant', 5,
         '**RC time constant driven by a signal**  \n'
         'τ drops from 2 s to 0.5 s at 2 s. The capacitor keeps its voltage and charges faster after the transition.',
         [
             ('supply', 'Constant', {'value': 1}, [2, 15], '1 V supply'),
             ('difference', 'Adder', {'weights': [1, -1]}, [16, 15], '1 V − voltage'),
             ('tau', 'StepGenerator', {'initial_value': 2, 'final_value': 0.5, 'start_time': 2},
              [16, 26], 'Time constant τ'),
             ('rate', 'Divider', {}, [30, 15], 'Voltage slope'),
             ('voltage', 'EulerIntegrator', {'initial_value': 0}, [44, 15], 'Capacitor voltage'),
         ],
         [('supply', 0, 'difference', 0), ('voltage', 0, 'difference', 1),
          ('difference', 0, 'rate', 0), ('tau', 0, 'rate', 1), ('rate', 0, 'voltage', 0)],
         [('Time constant', 'tau', 's'), ('Voltage', 'voltage', 'V'), ('Voltage slope', 'rate', 'V/s')],
         [60, 23])

    save('vco_frequency_control', 4,
         '**Oscillator frequency driven by a triangle**  \n'
         'The command ranges from 2 to 6 Hz. The sine cycles bunch together as frequency rises, with continuous phase.',
         [
             ('frequency', 'TriangleGenerator', {'amplitude': 2, 'offset': 4, 'frequency_hz': 0.5},
              [2, 16], 'Frequency command'),
             ('oscillator', 'ControlledOscillator', {}, [20, 16], 'Controlled oscillator'),
         ],
         [('frequency', 0, 'oscillator', 0)],
         [('Frequency command', 'frequency', 'Hz'), ('Sine output', 'oscillator', '')],
         [38, 20])

    save('pwm_duty_control', 3,
         '**PWM duty driven by a step**  \n'
         'Duty changes from 25% to 75% at 1.25 s. The 0.5 s carrier applies it at the next boundary, at 1.5 s.',
         [
             ('duty', 'StepGenerator', {'initial_value': 0.25, 'final_value': 0.75, 'start_time': 1.25},
              [2, 16], 'Duty command'),
             ('pwm', 'PWM', {'period': 0.5}, [20, 16], 'PWM gate'),
         ],
         [('duty', 0, 'pwm', 0)],
         [('Duty command', 'duty', ''), ('Gate', 'pwm', '')],
         [38, 20])

    save('speed_dependent_damping', 10,
         '**Oscillator with speed-dependent damping**  \n'
         'The velocity sets the damping coefficient c = 0.15 + 0.6|v|. Watch c rise at high speed and fall near turning points.',
         [
             ('base', 'Constant', {'value': 0.15}, [2, 14], 'Minimum damping'),
             ('speed', 'MathFunction', {'function': 'abs'}, [2, 26], 'Speed |v|'),
             ('damping', 'Adder', {'weights': [1, 0.6]}, [16, 18], 'Damping c'),
             ('loss', 'Multiply', {}, [30, 18], 'Damping term cv'),
             ('acceleration', 'Adder', {'weights': [-4, -1]}, [44, 18], 'Acceleration'),
             ('velocity', 'EulerIntegrator', {'initial_value': 0}, [58, 18], 'Velocity v'),
             ('position', 'EulerIntegrator', {'initial_value': 1}, [72, 18], 'Position x'),
         ],
         [('base', 0, 'damping', 0), ('velocity', 0, 'speed', 0), ('speed', 0, 'damping', 1),
          ('damping', 0, 'loss', 0), ('velocity', 0, 'loss', 1),
          ('position', 0, 'acceleration', 0), ('loss', 0, 'acceleration', 1),
          ('acceleration', 0, 'velocity', 0), ('velocity', 0, 'position', 0)],
         [('Damping', 'damping', '1/s'), ('Position', 'position', 'm'), ('Velocity', 'velocity', 'm/s')],
         [86, 23])


if __name__ == '__main__':
    generate()
