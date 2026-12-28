#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: LGPL-3.0-or-later

import csv
import io
import json
import math
from pathlib import Path
import subprocess
import struct
import sys
import tempfile


def run_tests(command, directory):
    path = directory / 'decay.s7diagram'
    model = {
        'document_kind': 's7.diagram', 'dt': .125,
        'schema': {
            'name': 'decay',
            'elements': [
                {'id': 'x', 'type': 'EulerIntegrator', 'params': {'initial_value': 1}},
                {'id': 'f', 'type': 'Gain', 'params': {'factor': -1}},
                {'id': 'pair', 'type': 'Constant', 'params': {'type': 'C64', 'value': [1.25, -2.5]}},
                {'id': 'integer', 'type': 'Constant', 'params': {'type': 'U128', 'value': '340282366920938463463374607431768211455'}},
            ],
            'connections': [
                {'from_element': 'x', 'from_port': 0, 'to_element': 'f', 'to_port': 0},
                {'from_element': 'f', 'from_port': 0, 'to_element': 'x', 'to_port': 0},
            ],
        },
        'probes': [{'name': 'state,"x"', 'element': 'x', 'port': 0}],
    }
    path.write_text(json.dumps(model), encoding='utf-8')
    base = [*command, 'simulate', '--schema', str(path), '--steps', '3']

    def invoke(*args, error=None):
        result = subprocess.run([*base, *args], cwd=directory, text=True, capture_output=True, timeout=20)
        if error is None:
            assert result.returncode == 0, result.stderr
            return list(csv.DictReader(io.StringIO(result.stdout)))
        assert result.returncode != 0 and error in result.stderr, result
        return result

    rows = invoke('--sweep', 'x:initial_value=[2,3]', '--sweep', 'f:factor=[-1,-2]')
    assert len(rows) == 12
    for run, (initial, factor) in enumerate(((2, -1), (2, -2), (3, -1), (3, -2)), 1):
        for step, row in enumerate(rows[3*(run-1):3*run], 1):
            assert row == {
                'run': str(run), 'step': str(step), 'time_s': str(step / 8),
                'param:x:initial_value': str(initial), 'param:f:factor': str(factor),
                'state,"x"': str(initial * (1 + factor / 8)**(step-1)).removesuffix('.0'),
            }, row

    model['studio_run'] = {'sweep': [
        {'element': 'x', 'parameter': 'initial_value', 'selection': {'start': .1, 'stop': .3, 'step': .1}},
        {'element': 'f', 'parameter': 'factor', 'selection': [-1, -2]},
    ]}
    path.write_text(json.dumps(model), encoding='utf-8')
    rows = invoke('--diagram-sweep')
    assert [(float(row['param:x:initial_value']), int(row['param:f:factor']))
            for row in rows[::3]] == [(.1, -1), (.1, -2), (.2, -1), (.2, -2), (.3, -1), (.3, -2)]
    model['studio_run']['sweep'][0]['selection']['step'] = 0
    path.write_text(json.dumps(model), encoding='utf-8')
    invoke('--diagram-sweep', error='positive step')

    rows = invoke('--set', 'pair:value=[4,5]', '--probe', 'pair:0', '--probe', 'integer:0')
    assert rows[0] == {'run': '1', 'step': '1', 'time_s': '0.125', 'param:pair:value': '[4,5]',
                       'pair:0.real': '4', 'pair:0.imag': '5',
                       'integer:0': '340282366920938463463374607431768211455'}, rows[0]
    assert not invoke('--sweep', 'f:factor=[]', error='nonempty JSON array').stdout
    assert not invoke('--set', 'f:typo=2', error="unknown parameter 'typo'").stdout
    assert not invoke('--probe', 'x:99', error='port').stdout
    assert not invoke('--dt', 'nan', error='finite').stdout
    result = invoke('--sweep', 'f:factor=[-2,"oops"]', error='run 2')
    assert len(list(csv.DictReader(io.StringIO(result.stdout)))) == 3

    sweep = directory / 'decay.s7sweep'
    invoke('--sweep', 'x:initial_value=[2,3]', '--probe', 'x:0', '--probe', 'pair:0', '--sweep-file', str(sweep))
    recording = sweep.read_bytes()
    compact = io.BytesIO(recording)
    assert compact.read(8) == b'S7SWP01\n'

    def metadata():
        size, = struct.unpack('<I', compact.read(4))
        return json.loads(compact.read(size))

    header = metadata()
    assert (header['steps'], header['runs'], header['parameters']) == (3, 2, ['x:initial_value'])
    assert [probe['type'] for probe in header['probes']] == ['F64', 'C64']
    for initial in (2, 3):
        assert metadata() == {'rate_num': 8, 'rate_den': 1, 'settings': [initial]}
        for step in range(3):
            assert struct.unpack('<ddd', compact.read(24)) == (initial * .875**step, 1.25, -2.5)
    assert compact.read() == b''
    live = subprocess.run([*base, '--sweep', 'x:initial_value=[2,3]', '--probe', 'x:0', '--probe', 'pair:0',
                           '--sweep-file', '-'], cwd=directory, capture_output=True, timeout=20)
    assert live.returncode == 0 and live.stdout == recording, live.stderr

    instrument_recording = directory / 'measurements.s7sweep'
    model['diagram'] = {
        'nodes': [{'id': 'meter', 'type': 'SignalStatistics', 'title': 'State statistics',
                   'params': {'start_seconds': .25, 'stop_seconds': .375}}],
        'wires': [
            {'id': 'w1', 'from': {'port': ['x', 'out', 0]}, 'to': {'port': ['f', 'in', 0]}},
            {'id': 'w2', 'from': {'wire': 'w1', 'at': [1, 2]}, 'to': {'port': ['meter', 'in', 0]}},
        ],
    }
    model['probes'][0]['unit'] = 'V'
    path.write_text(json.dumps(model), encoding='utf-8')
    invoke('--sweep', 'x:initial_value=[2,3]', '--sweep-file', str(instrument_recording))
    compact = io.BytesIO(instrument_recording.read_bytes())
    assert compact.read(8) == b'S7SWP01\n'
    header = metadata()
    assert header['signal_statistics'] == [
        {'id': 'meter', 'label': 'State statistics', 'unit': 'V', 'probe': 0,
         'window': {'start_seconds': .25, 'stop_seconds': .375}}]
    for initial in (2, 3):
        assert metadata()['settings'] == [initial]
        samples = struct.unpack('<ddd', compact.read(24))
        reading, = metadata()['readings']
        assert reading['samples'] == 2 and reading['status'] == ''
        assert reading['peak'] == samples[1] and reading['latest'] == samples[2]
        assert math.isclose(reading['rms'], math.hypot(*samples[1:]) / math.sqrt(2))
    assert compact.read() == b''
    del model['diagram']

    # Euler's published initial condition is the first sample. A rejected
    # trapezoid step must contribute no row, even if an earlier run completed.
    model['schema']['elements'][0]['type'] = 'TrapezoidIntegrator'
    path.write_text(json.dumps(model), encoding='utf-8')
    result = invoke('--sweep', 'f:factor=[-2,-20]', error='run 2: step 1')
    assert 'TrapezoidIntegrator did not converge' in result.stderr, result.stderr
    assert len(list(csv.DictReader(io.StringIO(result.stdout)))) == 3
    invoke('--sweep', 'f:factor=[-2,-20]', '--sweep-file', str(sweep), error='run 2: step 1')
    assert sweep.read_bytes() == recording
    assert not list(directory.glob('.s7sweep-*'))


def test_estimates(directory):
    source = directory / 'sweep.csv'
    source.write_text('run,step,time_s,param:k:factor,output,target\n'
                      '1,1,0.5,1,4,1\n1,2,1,1,1,2\n1,3,1.5,1,3,2\n'
                      '2,1,0.5,2,5,1\n2,2,1,2,2,2\n2,3,1.5,2,2,2\n', encoding='utf-8')
    script = Path(__file__).resolve().parents[2] / 'tools/analyze_sweep.py'
    command = [sys.executable, str(script), str(source), '--signal', 'output', '--reference', 'target',
               '--window', '1', '1.5', '--metric', 'rmse', '--best']
    result = subprocess.run(command, text=True, capture_output=True, timeout=10, cwd=directory)
    assert result.returncode == 0, result.stderr
    first, second = csv.DictReader(io.StringIO(result.stdout))
    assert (first['samples'], first['start_s'], first['end_s']) == ('2', '1.0', '1.5')
    assert float(first['mean']) == 2 and float(first['stddev']) == 1
    assert math.isclose(float(first['rms']), math.sqrt(5)) and float(first['rmse']) == 1
    assert float(second['rmse']) == 0 and 'run 2, k:factor=2' in result.stderr
    reference = directory / 'measurements.csv'
    reference.write_text('time_s,target\n1.00000000000001,2\n1.5,2\n', encoding='utf-8')
    external_command = [*command, '--reference-csv', str(reference)]
    external = subprocess.run(external_command, text=True, capture_output=True, timeout=10, cwd=directory)
    assert external.returncode == 0 and external.stdout == result.stdout, external
    mismatch = subprocess.run([*external_command, '--reference-tolerance', '0'], text=True, capture_output=True,
                              timeout=10, cwd=directory)
    assert mismatch.returncode != 0 and 'expected one reference sample' in mismatch.stderr, mismatch
    filtered = subprocess.run([*command, '--where', 'k:factor=1'], text=True, capture_output=True,
                              timeout=10, cwd=directory)
    assert filtered.returncode == 0 and len(list(csv.DictReader(io.StringIO(filtered.stdout)))) == 1
    source.write_text(source.read_text(encoding='utf-8').rsplit('2,3,', 1)[0], encoding='utf-8')
    truncated = subprocess.run(command, text=True, capture_output=True, timeout=10, cwd=directory)
    assert truncated.returncode != 0 and 'different step counts' in truncated.stderr, truncated


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='s7-simulation-cli-') as temp:
        directory = Path(temp)
        run_tests(sys.argv[1:], directory)
        test_estimates(directory)
