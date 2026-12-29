#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: LGPL-3.0-or-later

import cmath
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


def test_binary128_sweep(command, directory):
    # 1 + 2^-80 as an exact decimal. Binary64 would collapse both run settings.
    precise = '1.00000000000000000000000082718061255302767487140869206996285356581211090087890625'
    path = directory / 'wide.s7diagram'
    sweep = directory / 'wide.s7sweep'
    elements = []
    connections = []

    def add(element_id, kind, **params):
        elements.append({'id': element_id, 'type': kind, 'params': {'type': 'F128', **params}})

    def connect(target, *sources):
        for port, source in enumerate(sources):
            connections.append({'from_element': source, 'from_port': 0, 'to_element': target, 'to_port': port})

    add('input', 'Constant', value=1)
    add('unit', 'Constant', value=1)
    add('sum', 'Adder', weights=[1, -1])
    connect('sum', 'input', 'unit')
    add('weighted', 'Adder', weights=[precise, -1])
    connect('weighted', 'unit', 'unit')
    add('product', 'Multiply', factors=[precise, 2])
    connect('product', 'unit', 'unit')
    add('state', 'EulerIntegrator', initial_value=precise)
    connect('state', 'sum')
    add('gauss', 'GaussLegendreIntegrator', initial_value=precise)
    connect('gauss', 'sum')
    add('pair', 'Constant', type='C128', value=[precise, '-' + precise])
    probes = [{'name': source, 'element': source, 'port': 0}
              for source in ('sum', 'weighted', 'product', 'state', 'gauss', 'pair')]
    path.write_text(json.dumps({'document_kind': 's7.diagram', 'dt': 0.5, 'probes': probes, 'schema': {
        'name': 'wide', 'elements': elements, 'connections': connections,
    }}), encoding='utf-8')

    simulation = [*command, 'simulate', '--schema', str(path), '--steps', '2',
                  '--sweep', 'input:value=' + json.dumps([1, precise])]
    result = subprocess.run([*simulation, '--sweep-file', str(sweep)], cwd=directory, capture_output=True, timeout=20)
    assert result.returncode == 0, result.stderr
    with sweep.open('rb') as recording:
        assert recording.read(8) == b'S7SWP01\n'

        def metadata():
            size, = struct.unpack('<I', recording.read(4))
            return json.loads(recording.read(size))

        header = metadata()
        assert (header['steps'], header['runs']) == (2, 2)
        assert [probe['type'] for probe in header['probes']] == ['F128'] * 5 + ['C128']
        one = 16383 << 112
        low_bit = 1 << 32
        delta = (16383 - 80) << 112
        two_with_delta = (16384 << 112) | low_bit
        wide_one = one | low_bit
        negative_wide_one = wide_one | (1 << 127)
        for setting, difference in ((1, 0), (precise, delta)):
            assert metadata()['settings'] == [setting]
            for index in range(2):
                state = wide_one | ((low_bit // 2) if index and difference else 0)
                values = tuple(int.from_bytes(recording.read(16), 'little') for _ in range(7))
                assert values == (difference, delta, two_with_delta, state, state, wide_one, negative_wide_one), values
        assert recording.read() == b''

    varying = directory / 'wide-rate.s7sweep'
    rate_sim = [*command, 'simulate', '--schema', str(path), '--duration', '1',
                '--rates', '[2,4]', '--sweep', 'input:value=' + json.dumps([1, precise])]
    result = subprocess.run([*rate_sim, '--sweep-file', str(varying)], cwd=directory,
                            capture_output=True, timeout=20)
    assert result.returncode == 0, result.stderr
    stream = io.BytesIO(varying.read_bytes())

    def rate_metadata():
        size, = struct.unpack('<I', stream.read(4))
        return json.loads(stream.read(size))

    assert stream.read(8) == b'S7SWP02\n'
    rate_header = rate_metadata()
    assert [probe['type'] for probe in rate_header['probes']] == ['F128'] * 5 + ['C128']
    for rate in (2, 4):
        for setting, difference in ((1, 0), (precise, delta)):
            assert rate_metadata()['settings'] == [rate, setting]
            for index in range(rate):
                fields = tuple(int.from_bytes(stream.read(16), 'little') for _ in range(7))
                state = wide_one + ((low_bit // rate) * index if difference else 0)
                assert fields == (difference, delta, two_with_delta, state, state, wide_one, negative_wide_one), fields
            assert rate_metadata() == {'actual_steps': rate, 'complete': True}
    assert not stream.read()

    result = subprocess.run(simulation, cwd=directory, capture_output=True, text=True, timeout=20)
    assert result.returncode == 0, result.stderr
    first, _, third, fourth = csv.DictReader(io.StringIO(result.stdout))
    assert first['sum'] == '0'
    assert third['sum'] == '8.27180612553027674871408692069962854e-25'
    assert third['pair.real'] == third['state'] == '1.00000000000000000000000082718061255'
    assert third['pair.imag'] == '-' + third['pair.real']
    assert fourth['state'] == '1.00000000000000000000000124077091883'
    assert fourth['gauss'] == fourth['state']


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


def test_sampling_rate_sweep(command, directory):
    path = Path(__file__).resolve().parents[2] / 'examples/sweeps/oscillator-rate.s7diagram'
    base = [*command, 'simulate', '--schema', str(path)]

    def invoke(*args, error=None, selected=base):
        result = subprocess.run([*selected, *args], cwd=directory, text=True, capture_output=True, timeout=20)
        if error is not None:
            assert result.returncode != 0 and error in result.stderr and not result.stdout, result
            return []
        assert result.returncode == 0, result.stderr
        return list(csv.DictReader(io.StringIO(result.stdout)))

    rows = invoke('--diagram-sweep', '--duration', '2')
    assert len(rows) == 280
    for index, (rate, amplitude) in enumerate((r, a) for r in (10, 20, 40) for a in (1, 2)):
        run = [row for row in rows if int(row['run']) == index + 1]
        assert len(run) == 2*rate and float(run[-1]['time_s']) == 2
        assert all((int(row['rate_num']), int(row['rate_den']), int(row['expected_steps'])) ==
                   (rate, 1, len(run)) for row in run)
        alone = invoke('--steps', str(2*rate), '--dt', str(1/rate), '--set', f'sine:amplitude={amplitude}')
        assert len(alone) == len(run)
        for row, fresh in zip(run, alone):
            assert row['sine'] == fresh['sine'] and row['time_s'] == fresh['time_s']
            expected = amplitude * math.sin(2 * math.pi * (int(row['step']) - 1) / rate)
            assert abs(float(row['sine']) - expected) < 4e-14

    reverse = invoke('--duration', '2', '--rates', '[40,20,10]', '--sweep', 'sine:amplitude=[2,1]')
    assert {(row['rate_num'], row['param:sine:amplitude'], row['step']): row['sine'] for row in reverse} == {
        (row['rate_num'], row['param:sine:amplitude'], row['step']): row['sine'] for row in rows}
    fixed = invoke('--diagram-sweep', '--steps', '20')
    assert [float(row['time_s']) for row in fixed[19::20]] == [2, 2, 1, 1, .5, .5]
    short = invoke('--duration', '.125', '--rates', '{"start":20,"stop":20,"step":1}')
    assert len(short) == 2 and short[-1]['time_s'] == '0.1'
    fractional = invoke('--duration', '.1', '--rates', '[44100,"30000/1001"]')
    assert len(fractional) == 4412 and fractional[-1]['rate_den'] == '1001'
    assert math.isclose(float(fractional[-1]['time_s']), 2002/30000, abs_tol=1e-16)
    invoke('--duration', '.02', '--rates', '[20,100]', error='zero complete steps')
    invoke('--steps', '3', '--duration', '1', error='exactly one')
    invoke('--steps', '3', '--rates', '[10,"20/2"]', error='Duplicate sampling rate')
    invoke('--steps', '3', '--rates', '{"start":10,"stop":20,"factor":1}', error='factor greater than one')
    invoke('--steps', '3', '--rates', '[10]', '--dt', '.1', error='conflicts')

    sp07 = path.parents[2] / 'education/labs/SP07-filter-transfer/sp07_filter_transfer.s7diagram'
    timed = [*command, 'simulate', '--schema', str(sp07), '--probe', 'input:0']
    damping = ['--sweep', 'damping:factor=[1.6,3.2]']
    for rates, expected in (('[64]', 32), ('[64,128,256]', 224)):
        pulses = invoke('--duration', '.251', '--rates', rates, *damping, selected=timed)
        assert len(pulses) == expected
        for row in pulses:
            rate = int(row['rate_num'])
            expected_pulse = rate / 64 if int(row['step']) == 1 + rate // 8 else 0
            assert float(row['input:0']) == expected_pulse
    invoke('--duration', '.251', '--rates', '[64,10]', *damping, selected=timed,
           error="Element 'input' at 10 Hz: 'start_time' of 0.125 s falls between samples at 10 Hz (1.25 samples).")
    snapped = invoke('--duration', '.251', '--rates', '[64,10,20]', *damping, '--snap-timings', selected=timed)
    assert [(row['run'], row['step']) for row in snapped if float(row['input:0'])] == [
        ('1', '9'), ('2', '9'), ('3', '2'), ('4', '2'), ('5', '4'), ('6', '4')]
    aligned_recording = directory / 'adjusted-timings.s7sweep'
    result = subprocess.run([*timed, '--duration', '.251', '--rates', '[64,10,20]', '--snap-timings',
                             '--sweep-file', str(aligned_recording)], cwd=directory,
                            text=True, capture_output=True, timeout=20)
    assert result.returncode == 0, result.stderr
    assert result.stderr.count('Warning: run ') == 2
    assert "adjusted 'start_time' from 0.125 s to 0.1 s (1 sample)" in result.stderr
    assert "adjusted 'start_time' from 0.125 s to 0.15 s (3 samples)" in result.stderr
    assert b'"timing_warnings"' in aligned_recording.read_bytes()


    compact = directory / 'rate.s7sweep'
    invoke('--duration', '2', '--sweep-file', str(compact), '--diagram-sweep')
    stream = io.BytesIO(compact.read_bytes())
    assert stream.read(8) == b'S7SWP02\n'

    def metadata():
        size, = struct.unpack('<I', stream.read(4))
        return json.loads(stream.read(size))

    header = metadata()
    assert header['duration_seconds'] == 2 and header['rate_axis'] and header['runs'] == 6 and header['steps'] == 80
    for rate in (10, 20, 40):
        for amplitude in (1, 2):
            record = metadata()
            assert record == {'rate_num': rate, 'rate_den': 1, 'expected_steps': 2*rate, 'settings': [rate, amplitude]}
            values = struct.unpack(f'<{2*rate}d', stream.read(16*rate))
            assert values[0] == 0 and abs(values[1] - amplitude*math.sin(2*math.pi/rate)) < 1e-15
            assert metadata() == {'actual_steps': 2*rate, 'complete': True}
    assert not stream.read()

    graph = json.loads(path.read_text())
    graph['schema']['elements'].append({'id': 'filter', 'type': 'FirFilter',
                                         'params': {'taps': [1], 'design_rate_hz': 20}})
    graph['schema']['connections'] = [{'from_element': 'sine', 'from_port': 0,
                                       'to_element': 'filter', 'to_port': 0}]
    selected_path = directory / 'rate-authority.s7diagram'
    selected = [*command, 'simulate', '--schema', str(selected_path)]
    selected_path.write_text(json.dumps(graph))
    invoke('--rates', '[20,40]', '--steps', '20', error='were designed for 20 Hz', selected=selected)
    invoke('--rates', '[20,40]', '--steps', '20', '--snap-timings', error='were designed for 20 Hz', selected=selected)

    graph['schema']['elements'][-1].update(type='Resampler', params={'output_rate_hz': 10})
    graph['probes'].append({'name': 'filtered', 'element': 'filter', 'port': 0})
    selected_path.write_text(json.dumps(graph))
    resampled = invoke('--rates', '[20,40]', '--duration', '4', selected=selected)
    for rate in (20, 40):
        group = [row for row in resampled if int(row['rate_num']) == rate]
        single = invoke('--dt', str(1/rate), '--steps', str(4*rate), selected=selected)
        assert len(group) == len(single) == 4*rate
        assert [(row['time_s'], row['filtered']) for row in group] == [
            (row['time_s'], row['filtered']) for row in single]


def test_rlc_component_sweep(command, directory):
    path = Path(__file__).resolve().parents[2] / 'examples/frequency_response/rlc.s7diagram'
    result = subprocess.run([*command, 'simulate', '--schema', str(path), '--diagram-sweep', '--duration', '0.125'],
                            cwd=directory, text=True, capture_output=True, timeout=20)
    assert result.returncode == 0, result.stderr
    rows = list(csv.DictReader(io.StringIO(result.stdout)))
    assert len(rows) == 9 * 128
    for index in range(9):
        samples = rows[index*128:(index+1)*128]
        resistance = (10, 20, 40)[index // 3]
        capacitance_mf = (0.5, 1, 2)[index % 3]
        capacitance = capacitance_mf / 1000
        natural = 1 / (math.tau * math.sqrt(capacitance))  # L = 1 H
        quality = 1 / (resistance * math.sqrt(capacitance))
        peak = natural * math.sqrt(max(1 - resistance**2 * capacitance / 2, 0))
        voltage = velocity = 0.0
        for n, row in enumerate(samples):
            assert int(row['run']) == index + 1 and int(row['step']) == n + 1
            assert float(row['param:resistance:value']) == resistance
            assert float(row['param:capacitance:value']) == capacitance_mf
            for probe, expected in (('f0_Hz', natural), ('f_peak_Hz', peak), ('Q', quality), ('output', voltage)):
                assert math.isclose(float(row[probe]), expected, rel_tol=1e-12, abs_tol=1e-12), (probe, row)
            excitation = 1024 if n == 50 else 0
            voltage, velocity = (voltage + velocity/1024,
                                 velocity + ((excitation - voltage)/capacitance - resistance*velocity)/1024)


def test_rlc_stepped_sine(command, directory):
    path = Path(__file__).resolve().parents[2] / 'examples/frequency_response/rlc_sine_sweep.s7diagram'
    recording = directory / 'rlc-sine.s7sweep'
    result = subprocess.run([*command, 'simulate', '--schema', str(path), '--diagram-sweep', '--duration', '9',
                             '--sweep-file', str(recording)], cwd=directory, text=True, capture_output=True, timeout=20)
    assert result.returncode == 0, result.stderr

    # Independent transfer function of the sampled, forward-Euler plant.
    omega = math.tau * 5
    frequencies = [0.5, 1, 2, 3, 4, 4.5, 5, 6, 8, 10, 15, 20]
    with recording.open('rb') as stream:
        def metadata():
            size, = struct.unpack('<I', stream.read(4))
            return json.loads(stream.read(size))

        assert stream.read(8) == b'S7SWP02\n'
        header = metadata()
        assert header['runs'] == len(frequencies)
        names = [probe['name'] for probe in header['probes']]
        indices = [names.index(name) for name in ('gain_dB', 'phase_deg', 'gain_linear', 'drive_Hz')]
        sample = struct.Struct('<' + len(names) * 'd')
        for frequency in frequencies:
            run = metadata()
            count = run['expected_steps']
            assert (run['rate_num'], run['rate_den'], count) == (1024, 1, 9216)
            stream.seek((count - 1) * sample.size, io.SEEK_CUR)
            values = sample.unpack(stream.read(sample.size))
            derivative = 1024 * (cmath.exp(1j * math.tau * frequency / 1024) - 1)
            transfer = omega**2 / (derivative**2 + 0.6*omega*derivative + omega**2)
            expected = [20 * math.log10(abs(transfer)), math.degrees(cmath.phase(transfer)), abs(transfer), frequency]
            for index, value in zip(indices, expected, strict=True):
                assert math.isclose(values[index], value, rel_tol=1e-10, abs_tol=1e-10), (frequency, names[index], values[index], value)
            assert metadata() == {'actual_steps': count, 'complete': True}
        assert stream.read(1) == b''


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='s7-simulation-cli-') as temp:
        directory = Path(temp)
        run_tests(sys.argv[1:], directory)
        test_binary128_sweep(sys.argv[1:], directory)
        test_sampling_rate_sweep(sys.argv[1:], directory)
        test_rlc_component_sweep(sys.argv[1:], directory)
        test_rlc_stepped_sine(sys.argv[1:], directory)
        test_estimates(directory)
