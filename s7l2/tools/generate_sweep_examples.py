#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: CC0-1.0

"""Refresh the six Studio sweep examples from the canonical teaching diagrams."""

import json
import math
from pathlib import Path

from diagram_layout import GRID_MM, GRID_PX, content_bounds, note_height_px

ROOT = Path(__file__).resolve().parents[1] / 'examples'
EXAMPLES = {
    'rc': ('linear/rc_discharge_gauss.s7diagram', 'Time traces with voltage selected.'),
    'oscillator': ('2int_osc_gauss_v2.s7diagram', 'Time traces with state_1 selected.'),
    'rlc': ('linear/rlc_step_gauss.s7diagram', 'Measure current with Signal Statistics and compare the sweep readings.'),
    'pendulum': ('pendulum/nonlinear_pendulum_trapezoid.s7diagram', 'Time traces with theta selected.'),
    'first-order-pid': ('control/first_order_pid.s7diagram',
                        '3D response of output, RMSE against reference, from 6.001 to 12 s.'),
    'dc-motor': ('control/dc_motor_pid.s7diagram',
                 '2D response of current_A, Peak magnitude, over load:final_value from 6.001 to 12 s.'),
}
PRESETS = {
    'rc': (2, [('state', 'initial_value', 'Initial capacitor voltage', 'V', [0.5, 1, 2])]),
    'oscillator': (4, [('constant_1', 'value', 'Constant input offset', '', [-0.5, 0, 0.5])]),
    'rlc': (3, [('source', 'value', 'Applied voltage', 'V', [0.25, 0.5, 1, 2])]),
    'pendulum': (6, [('theta', 'initial_value', 'Initial angle', 'rad', [0.25, 0.75, 1.5])]),
    'first-order-pid': (12, [
        ('controller', 'kp', 'Proportional gain Kp', '', [0.6, 1.2, 1.8]),
        ('controller', 'ki', 'Integral gain Ki', '', [1, 2, 3]),
    ]),
    'dc-motor': (12, [('load', 'final_value', 'Opposing load after the step', 'N·m', [0.05, 0.1, 0.15])]),
}


def generate():
    folder = ROOT / 'sweeps'
    for name, (source, instructions) in EXAMPLES.items():
        document = json.loads((ROOT / source).read_text(encoding='utf-8'))
        model_id = name.replace('-', '_') + '_sweep'
        document['id'] = model_id
        document['schema']['name'] = model_id
        seconds, parameters = PRESETS[name]
        axes = [dict(element=element, parameter=key, selection=values)
                for element, key, _, _, values in parameters]
        if name == 'rlc':
            axes[0]['selection'] = dict(start=0.25, stop=2, step=0.25)
        document['studio_run'].update(runtime_seconds=seconds, sweep=axes)
        frames = document['diagram'].setdefault('text_frames', [])
        if name == 'oscillator':
            document['probes'] = [
                {'name': 'state_1', 'element': 'eulerintegrator_1', 'port': 0, 'unit': '1'},
                {'name': 'state_2', 'element': 'eulerintegrator_2', 'port': 0, 'unit': '1'},
            ]
        if name == 'rlc':
            nodes = document['diagram']['nodes']
            nodes.append(dict(id='current_statistics', title='Current statistics', observer=True,
                              type='SignalStatistics', position=[46, 27], params={}))
            document['diagram']['wires'].append(dict(id='current_statistics_wire',
                **{'from': dict(port=['velocity', 'out', 0])},
                to=dict(port=['current_statistics', 'in', 0]), bends=[]))
        _, bottom = content_bounds(document)
        for frame in frames:
            bottom = max(bottom, frame['position'][1] + math.ceil(frame['params']['height'] / GRID_PX))
        row = bottom + 3
        count = math.prod(len(values) for _, _, _, _, values in parameters)
        labels = [f'**{label}** · {key.replace("_", " ").capitalize()} · {", ".join(map(str, values))}'
                  + (f' {unit}' if unit else '')
                  for element, key, label, unit, values in parameters]
        if name == 'rlc':
            labels = ['**Applied voltage** · Value · 0.25 to 2 V in 0.25 V steps']
            count = 8
        lines = [f'**Parameter sweep** · {count} runs · {seconds} s per run', *labels,
                 f'Click **Run Sweep** in the toolbar. {instructions}']
        note = '  \n'.join(lines)
        height = note_height_px(note, 14)
        sheet = document['sheet']
        sheet_columns = int(sheet['width_mm'] / GRID_MM)
        width = min(sheet_columns - 4, 51)
        anchor = next(node for node in document['diagram']['nodes'] if node['id'] == parameters[0][0])
        column = max(2, min(anchor['position'][0], sheet_columns - width - 2))
        frames.append({'id': 'sweep_card', 'position': [column, row], 'params': {
            'text': note, 'text_format': 'markdown', 'width': width * GRID_PX, 'height': height,
            'font_size': 14, 'fill_color': '#eaf3ff', 'line_color': '#4173aa', 'text_color': '#193b60',
        }})
        sheet['height_mm'] = max(sheet['height_mm'], math.ceil((row + height / GRID_PX + 3) * GRID_MM / 10) * 10.0)
        sheet['orientation'] = 'landscape' if sheet['width_mm'] >= sheet['height_mm'] else 'portrait'
        (folder / f'{name}.s7diagram').write_text(json.dumps(document, indent=2, ensure_ascii=False) + '\n',
                                                 encoding='utf-8')
    generate_live_ramp(folder)


def generate_live_ramp(folder):
    name = 'live_gain_ramp'
    note = ('A gain driven by a signal\n'
            'The integrator starts at 0.6 and adds 0.1 per model second.\n'
            'Multiply uses this ramp as the gain on a constant input of 2.\n'
            'Choose Run, then open gain_scope for the gain and the output.')
    elements = [
        {'id': 'slope', 'type': 'Constant', 'params': {'value': 0.1}},
        {'id': 'gain', 'type': 'EulerIntegrator', 'params': {'initial_value': 0.6}},
        {'id': 'input', 'type': 'Constant', 'params': {'value': 2}},
        {'id': 'output', 'type': 'Multiply', 'params': {}},
    ]
    layout = [('slope', [2, 13]), ('gain', [16, 13]), ('input', [16, 23]), ('output', [30, 20])]
    connections = [('slope', 'gain', 0), ('input', 'output', 0), ('gain', 'output', 1)]
    document = {
        'id': name, 'dt': 0.001, 'document_kind': 's7.diagram',
        'sheet': {'orientation': 'landscape', 'width_mm': 297.0, 'height_mm': 210.0},
        'studio_run': {'runtime_seconds': 12, 'clear_scope_traces': True},
        'schema': {'name': name, 'dt': 0.001, 'elements': elements, 'connections': [
            {'from_element': source, 'from_port': 0, 'to_element': target, 'to_port': port}
            for source, target, port in connections]},
        'probes': [{'name': point, 'element': point, 'port': 0, 'unit': '1'} for point in ('gain', 'output')],
        'diagram': {'grid': {'step': GRID_PX, 'mm_per_step': GRID_MM},
            'text_frames': [{'id': 'notes', 'position': [2, 2], 'params': {
                'text': note, 'height': note_height_px(note, 14), 'width': 1000, 'font_size': 14}}],
            'nodes': [{'id': point, 'position': position} for point, position in layout] + [
                {'id': 'gain_scope', 'position': [44, 17], 'observer': True, 'type': 'Scope',
                 'params': {'channel_count': 2, 'channel_names': ['gain', 'output']}}],
            'wires': [{'id': f'w{i+1}', 'from': {'port': [source, 'out', 0]},
                       'to': {'port': [target, 'in', port]}, 'bends': []}
                      for i, (source, target, port) in enumerate(connections + [
                          ('gain', 'gain_scope', 0), ('output', 'gain_scope', 1)])]}}
    (folder / 'live-gain-ramp.s7diagram').write_text(json.dumps(document, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    generate()
