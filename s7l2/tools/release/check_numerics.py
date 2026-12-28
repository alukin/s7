#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Record the 0.3.1 F64 baseline or check a build against the release budgets."""

import argparse
from contextlib import contextmanager
import csv
from fractions import Fraction
from itertools import groupby, product
import json
from decimal import Decimal
import math
import mmap
import os
from pathlib import Path
import statistics
import struct
import subprocess
import sys


REPO = Path(__file__).resolve().parents[3]
RESEARCH = REPO / 's7_numeric_correctness'
BASELINE = 'ed6f0645584146266d0ef6140d92a8e757ab9971'
QUICK_TESTS = ('s7core_smoke', 's7core_coupled_integration_smoke', 's7core_trapezoid_smoke',
               's7runtime_simulation_cli')
BUDGETS = {
    ('duffing-A1', 640): '3.60e-11',
    ('pendulum-below', 320): '1.30e-8',
    ('pendulum-above', 320): '3.12e-9',
    ('pendulum-below', 640): '1.20e-7',
    ('pendulum-above', 640): '1.18e-7',
}


def verify_regressions(build, output, full):
    command = ['ctest', '--test-dir', str(build), '--no-tests=error', '--output-on-failure',
               '--output-junit', str(output / 'ctest.xml')]
    isolated = None
    if full:
        beast = '^s7transport_beast_stream_smoke$'
        isolated = ['ctest', '--test-dir', str(build), '-R', beast, '-j1', '--no-tests=error',
                    '--output-on-failure', '--output-junit', str(output / 'ctest-transport.xml')]
        command.extend(('-E', beast))
    else:
        command.extend(('-R', '^(' + '|'.join(QUICK_TESTS) + ')$'))
        inventory = subprocess.check_output([*command, '--show-only=json-v1'], text=True)
        discovered = {test['name'] for test in json.loads(inventory)['tests']}
        if discovered != set(QUICK_TESTS):
            raise ValueError(f'Missing smoke tests: {", ".join(sorted(set(QUICK_TESTS) - discovered))}')
    with (output / 'ctest.log').open('w') as log:
        result = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, timeout=1800)
    evidence = {'command': command, 'exit_code': result.returncode}
    if isolated:
        with (output / 'ctest-transport.log').open('w') as log:
            transport = subprocess.run(isolated, stdout=log, stderr=subprocess.STDOUT, timeout=300)
        evidence['isolated_command'] = isolated
        evidence['exit_code'] = result.returncode or transport.returncode
    return evidence


def read_metadata(recorded):
    prefix = recorded.read(4)
    if len(prefix) != 4:
        raise ValueError('Missing sweep metadata')
    size, = struct.unpack('<I', prefix)
    if size > 65536:
        raise ValueError('Unexpectedly large sweep header')
    return json.loads(recorded.read(size))


def check_probes(header, graph, fmt):
    expected = [(probe['element'], probe['port'], fmt) for probe in graph['probes']]
    observed = [(probe['element'], probe['port'], probe['type']) for probe in header['probes']]
    if expected != observed:
        raise ValueError(f'Unexpected probe descriptors: {observed}')


@contextmanager
def fixed_trace(path, graph, fmt, rate, count):
    with path.open('rb') as recorded:
        if recorded.read(8) != b'S7SWP01\n':
            raise ValueError('Expected a fixed-count v1 sweep recording')
        header, run = read_metadata(recorded), read_metadata(recorded)
        check_probes(header, graph, fmt)
        if ((header['runs'], header['steps']) != (1, count)
                or (run['rate_num'], run['rate_den']) != (rate, 1)):
            raise ValueError(f'Wrong rate or publication count at {rate} Hz')
        with mmap.mmap(recorded.fileno(), length=0, access=mmap.ACCESS_READ) as data:
            with memoryview(data)[recorded.tell():] as payload:
                expected_bytes = count * len(graph['probes']) * (16 if fmt == 'F128' else 8)
                if len(payload) != expected_bytes:
                    raise ValueError(f'Incomplete {fmt} publication stream at {rate} Hz')
                yield payload


def run_sweep(build, directory, name, graph, arguments):
    from run import write_json

    diagram = directory / (name + '.s7diagram')
    sweep = diagram.with_suffix('.s7sweep')
    write_json(diagram, graph)
    command = [str(build / 's7runtime/s7runtime'), 'simulate', '--schema', str(diagram),
               *arguments, '--sweep-file', str(sweep)]
    timings = directory / (name + '.time')
    # GNU time isolates process wall time and peak RSS from the Python scorer.
    benchmark = ['/usr/bin/time', '-o', str(timings), '-f', '%e %M'] if os.path.isfile('/usr/bin/time') else []
    subprocess.run([*benchmark, *command], check=True, timeout=900)
    result = {'command': command}
    if benchmark:
        elapsed, rss = timings.read_text().split()
        result.update({'elapsed_seconds': float(elapsed), 'peak_rss_kib': int(rss)})
    return sweep, result


def typed_graph(model, fmt, rate, duration):
    from models import document

    graph = document(model, 'gauss', rate, duration)
    for element in graph['schema']['elements']:
        element['params']['type'] = fmt
    return graph


def measure_harmonic(build, output, model, plan, fmt, full):
    from flint import acb, ctx
    from high_rate import score
    from run import sha
    from width import Samples

    rates = plan['rates_hz'] if full else plan['rates_hz'][:1]
    duration = plan['duration']
    graph = typed_graph(model, fmt, rates[0], duration)
    grouped_record, grouped_cost = run_sweep(
        build, output, f'harmonic-{fmt.lower()}-grid', graph,
        ['--rates', json.dumps(rates), '--duration', str(duration)])
    rows = []
    label = f's7-gauss-{fmt.lower()}'
    with grouped_record.open('rb') as grouped, ctx.workprec(plan['precision_bits']):
        if grouped.read(8) != b'S7SWP02\n':
            raise ValueError('Expected a duration-based v2 sweep recording')
        header = read_metadata(grouped)
        check_probes(header, graph, fmt)
        if (header['runs'], header['duration_seconds'], header['rate_axis']) != (len(rates), duration, True):
            raise ValueError('Unexpected harmonic grid dimensions')
        for rate in rates:
            steps = duration * rate
            count = steps + 1
            run = read_metadata(grouped)
            if run != {'rate_num': rate, 'rate_den': 1, 'expected_steps': steps, 'settings': [rate]}:
                raise ValueError(f'Unexpected harmonic sweep settings at {rate} Hz: {run}')
            graph = typed_graph(model, fmt, rate, duration)
            sweep, cost = run_sweep(build, output, f'harmonic-{fmt.lower()}-{rate}', graph, ['--steps', str(count)])
            with fixed_trace(sweep, graph, fmt, rate, count) as payload:
                size = steps * (32 if fmt == 'F128' else 16)
                with payload[:size] as prefix:
                    if prefix != grouped.read(size):
                        raise ValueError(f'{fmt} harmonic sweep and standalone traces differ at {rate} Hz')
                if read_metadata(grouped) != {'actual_steps': steps, 'complete': True}:
                    raise ValueError(f'Missing harmonic sweep completion at {rate} Hz')
                samples = Samples(payload, fmt, count)
                scores = score(rate, count, [label], {label: samples}, as_complex=lambda pair: acb(*pair),
                               diagnostics=True)
                digest = sha(payload)
            rows.append({'rate_hz': rate, 'publications': count, 'shared_publications': steps,
                         'trajectory_sha256': digest, **cost, 'scores': scores})
            print(f'{fmt} harmonic, {rate} Hz: scored {count} publications', flush=True)
        if grouped.read(1):
            raise ValueError('Unexpected data after last harmonic run')

    result = {'rates': rows, 'sweep': grouped_cost}
    if full:
        errors = [tuple(map(Fraction, row['scores']['physical_error'][label]['interval'])) for row in rows]
        best = min(range(len(rates)), key=lambda index: errors[index][1])
        result['smallest_error_rate_hz'] = rates[best]
        if fmt == 'F128':
            orders = [[math.log2(left[0] / right[1]), math.log2(left[1] / right[0])]
                      for left, right in zip(errors[-4:-1], errors[-3:], strict=True)]
            result['last_three_order_intervals'] = orders
            result['meets_harmonic_budget'] = errors[-1][1] < Fraction('2e-24') and all(
                3.8 <= lower <= upper <= 4.2 for lower, upper in orders)
    return result


def measure(build, output, mode):
    sys.path.insert(0, str(RESEARCH / 'rk4_comparison'))
    from compare_methods import capture, joint_interval, state_digest, scoring_model, score_trace
    from cost import collect
    from flint import ctx, __version__ as flint_version
    from high_rate import score
    from investigate_losses import reference
    from models import Model
    from numpy import __version__ as numpy_version
    from run import read, sha, trace_native, validate_publications, write_json
    from study import load_trace

    binary = build / 's7-research-trace'
    fixtures = RESEARCH / 'rk4_comparison' / 'fixtures'
    mixed = fixtures / 'harmonic-f128-boundary.s7diagram'
    mixed_probes = mixed.with_suffix('.probes.json')
    if mode != 'baseline':
        document = read(mixed)
        for element in document['schema']['elements']:
            if element['type'] == 'GaussLegendreIntegrator':
                element['params']['type'] = 'F64'
        mixed = output / 'mixed-pinned.s7diagram'
        write_json(mixed, document)
    _, _, rejection = trace_native(binary, mixed, mixed_probes, 2, output / 'mixed.jsonl')
    if (rejection['status'] != 'validation_rejected'
            or not any('F64' in error and 'F128' in error for error in rejection['errors'])):
        raise ValueError(f'Mixed-width Gauss fixture changed: {rejection}')

    trapezoid_failure = None
    if mode == 'baseline':
        trap = RESEARCH / 'fixtures' / 'trapezoid_fault.s7diagram'
        _, publications, trapezoid_failure = trace_native(binary, trap, trap.with_suffix('.probes.json'), 2,
                                                         output / 'trapezoid-failure.jsonl')
        if (publications or trapezoid_failure['status'] != 'step_failed' or trapezoid_failure['completed_step'] != 0
                or trapezoid_failure['after_retry_step'] != 0
                or trapezoid_failure['restored'] != trapezoid_failure['after_retry']):
            raise ValueError(f'Baseline trapezoid retry changed the published state: {trapezoid_failure}')

    model = Model('harmonic', 'harmonic', (1., 0.))
    width_plan = read(RESEARCH / 'rk4_comparison' / 'width_plan.json')
    rate, duration = width_plan['rates_hz'][0], width_plan['duration']
    count = duration * rate + 1
    trace = collect(binary, model, 'gauss', rate, duration, output)
    if trace['returncode']:
        raise ValueError(f'Could not capture harmonic Gauss trace: {trace}')
    states, harmonic = load_trace(output, trace, model)
    if harmonic['status'] != 'complete' or len(states) != count:
        raise ValueError(f'Harmonic Gauss run did not complete: {harmonic}')

    # Fresh runtime, reversed declaration order, same initial publication and grid.
    diagram = output / trace['diagram']
    probes = output / trace['probes']
    reversed_diagram = diagram.with_name('harmonic-reversed.s7diagram')
    reversed_doc = read(diagram)
    reversed_doc['schema']['elements'].reverse()
    write_json(reversed_diagram, reversed_doc)
    header, reversed_rows, terminal = trace_native(binary, reversed_diagram, probes, count,
                                                  output / 'harmonic-reversed.jsonl')
    if header['rate'] != [rate, 1] or terminal['status'] != 'complete':
        raise ValueError(f'Reversed harmonic run did not complete: {terminal}')
    reversed_states = validate_publications(model, reversed_rows, rate, count)
    if state_digest(reversed_states) != state_digest(states):
        raise ValueError('Harmonic Gauss publications changed with declaration order')
    with ctx.workprec(width_plan['precision_bits']):
        harmonic['scores'] = score(rate, count, ['s7-gauss'], {'s7-gauss': states})

    command = [str(binary), str(diagram), str(probes), str(count), '--benchmark', '2', '7']
    timed = json.loads(subprocess.check_output(command, text=True, timeout=180))
    if (timed['status'] != 'benchmark_complete' or timed['publications'] != count or len(timed['runs']) != 7
            or any(row['endpoint'] != harmonic['endpoint'] for row in timed['runs'])):
        raise ValueError(f'Unexpected Gauss benchmark result: {timed}')
    timed['median_stepping_ns'] = statistics.median(row['stepping_ns'] for row in timed['runs'])

    losses = []
    stiff = None
    if mode in ('baseline', 'gauss', 'full'):
        cases = {case['id']: case for case in read(RESEARCH / 'rk4_comparison' / 'plan.json')['cases']}
        loss_plan = read(RESEARCH / 'rk4_comparison' / 'loss_plan.json')
        study_grid = {(case['case'], case['rate']) for case in loss_plan['cases']}
        if study_grid != BUDGETS.keys():
            raise ValueError('Release budgets do not cover the frozen study grid')
        for (case_id, rate), budget in BUDGETS.items():
            case = cases[case_id]
            suffix = '-lifted' if case['family'] == 'pendulum' else ''
            with ctx.workprec(loss_plan['precision_bits']):
                analytic, bands = reference(case, rate)
                scored = []
                for method in (f's7-gauss{suffix}', f'native-rk4{suffix}'):
                    record, states = capture(build, output, case, rate, method)
                    if states is None:
                        scored.append({**record, 'certified_interval': None, 'meets_budget': False})
                        continue
                    measurement = score_trace(case, scoring_model(case), states, analytic, rate, 1, bands)
                    lower, upper = joint_interval(case, measurement)
                    same_regime = bands is None or measurement['band_counts'] == bands
                    scored.append({**record, 'certified_interval': [str(lower), str(upper)],
                                   'measurement': measurement,
                                   'meets_budget': upper <= Fraction(budget) and same_regime
                                   and not measurement['observable_issues']})
            losses.append({'case': case_id, 'rate_hz': rate, 'budget': budget, 'runs': scored})
            interval = scored[0]['certified_interval']
            upper = format(float(Fraction(interval[1])), '.8e') if interval else 'unavailable'
            print(f'{case_id}, {rate} Hz: certified upper bound {upper}, budget {budget}', flush=True)

        fixture = RESEARCH / 'gauss_tolerance_followup' / 'fixtures' / 'large-state.s7diagram'
        sidecar = fixture.with_suffix('.probes.json')
        _, samples, terminal = trace_native(binary, fixture, sidecar, 2, output / 'stiff-gauss.jsonl')
        stiff = {'fixture': str(fixture), 'terminal': terminal, 'meets_budget': False}
        if terminal['status'] == 'complete' and len(samples) == 2:
            initial, endpoint = [float.fromhex(row['values'][0]) for row in samples]
            element = read(fixture)['schema']['elements'][0]
            # The scalar [2/2] Padé pole at h*lambda=-10 is exactly 13/43.
            equilibrium = Fraction(10**6)
            reference = equilibrium + (Fraction(initial) - equilibrium) * Fraction(13, 43)
            rounded = float(reference)
            error_ulps = abs(Fraction(endpoint) - Fraction(rounded)) / Fraction(math.ulp(rounded))
            stiff.update({'initial': initial, 'endpoint': endpoint, 'rounded_reference': rounded,
                          'error_ulps': float(error_ulps), 'meets_budget': error_ulps <= 1
                          and initial == element['params']['initial_value']
                          and terminal['jacobian_probes'] > 0 and [row['n'] for row in samples] == [0, 1]})

    result = {'trace_sha256': sha(binary.read_bytes()), 'mixed_width_rejection': rejection, 'harmonic': harmonic,
              'trapezoid_baseline_failure': trapezoid_failure, 'benchmark_command': command, 'benchmark': timed,
              'gauss_losses': losses, 'gauss_stiff': stiff,
              'dependencies': {'python-flint': flint_version, 'numpy': numpy_version}}
    if mode in ('quick', 'width', 'full'):
        result['binary128_harmonic'] = measure_harmonic(build, output, model, width_plan, 'F128', mode != 'quick')
    if mode in ('width', 'full'):
        result['binary64_harmonic'] = measure_harmonic(build, output, model, width_plan, 'F64', True)
    return result


def measure_nonlinear(build, output, cache):
    sys.path.insert(0, str(RESEARCH / 'rk4_comparison'))
    from compare_methods import joint_interval, model_for, scoring_model, score_trace
    from flint import arb, ctx
    from investigate_losses import component_difference, energy_diagnostics, iter_wide, reference, stage_controls
    from models import Model, document
    from observables import reference_grid
    from run import read, sha, trace_native, write_json
    from width import binary128

    study = RESEARCH / 'rk4_comparison'
    plan = read(study / 'loss_plan.json')
    plan['discrete_controls'].append('exact-wide')
    cases = {case['id']: case for case in read(study / 'plan.json')['cases']}
    grid = list(BUDGETS) + [(case, 640) for case in cases if case.startswith('stuart') or case == 'duffing-A4']
    control = output / 'loss-control'
    compile_control = [cache['CMAKE_CXX_COMPILER:FILEPATH'], '-std=c++26',
                       *cache['CMAKE_CXX_FLAGS_RELEASE:STRING'].split(), '-ffp-contract=off',
                       str(study / 'loss_control.cpp'), '-o', str(control)]
    subprocess.run(compile_control, check=True, timeout=120)

    def decode(payload, components, fmt):
        if fmt == 'F64':
            return list(struct.iter_unpack('<' + 'd' * components, payload))
        return [tuple(binary128(*bits[index:index+2]) for index in range(0, len(bits), 2))
                for bits in struct.iter_unpack('<' + 'QQ' * components, payload)]

    rows = []
    with ctx.workprec(plan['precision_bits']):
        for case_id, rate in grid:
            case = cases[case_id]
            duration = case['horizon']
            count = duration * rate + 1
            direct = scoring_model(case)
            evolved = model_for(case, 's7-gauss-lifted' if case['family'] == 'pendulum' else 's7-gauss')
            baseline, bands = (reference_grid(direct, rate, duration), None) if case['family'] == 'stuart' else reference(case, rate)
            directory = output / f'{case_id}-{rate}'
            directory.mkdir()
            stored_control, control_changes = stage_controls(plan, control, directory, case, evolved, rate, count)
            wide_control = list(iter_wide(directory / 'exact-wide.bin', len(evolved.initial), count))
            for fmt in ('F64', 'F128'):
                graph = typed_graph(evolved, fmt, rate, duration)
                path, cost = run_sweep(build, directory, fmt.lower(), graph, ['--steps', str(count)])
                with fixed_trace(path, graph, fmt, rate, count) as payload:
                    states = decode(payload, len(graph['probes']), fmt)
                    digest = sha(payload)
                if tuple(map(arb, states[0])) != tuple(map(arb, evolved.initial)):
                    raise ValueError(f'{case_id} {fmt}: rounded initial state differs from the represented reference launch')
                measurement = score_trace(case, direct, states, baseline, rate, 1, bands)
                if bands is not None:
                    angle = Fraction(measurement['angle_rad']['interval'][1])
                    passes = angle <= Fraction(BUDGETS[(case_id, rate)]) and bands == measurement['band_counts']
                else:
                    passes = True
                    if case_id == 'duffing-A1':
                        passes = joint_interval(case, measurement)[1] <= Fraction(BUDGETS[(case_id, rate)])
                result = {'case': case_id, 'rate_hz': rate, 'format': fmt, 'publications': count,
                          'trajectory_sha256': digest, 'measurement': measurement, **cost,
                          'meets_budget': passes and not measurement['observable_issues']}
                independent = wide_control if fmt == 'F128' else stored_control
                result.update({'implementation_difference': component_difference(states, independent, len(evolved.initial)),
                               'independent_physical_score': score_trace(case, direct, independent, baseline, rate, 1, bands),
                               'independent_control_variations': control_changes})
                if bands is not None:
                    result['pendulum_energy'] = energy_diagnostics(states, baseline, rate)
                rows.append(result)
                print(f'{case_id}, {rate} Hz, {fmt}: measures {"pass" if result["meets_budget"] else "fail"}',
                      flush=True)

        graph = read(RESEARCH / 'gauss_tolerance_followup/fixtures/large-state.s7diagram')
        for element in graph['schema']['elements']:
            element['params']['type'] = 'F128'
        path, cost = run_sweep(build, output, 'stiff-f128', graph, ['--steps', '2'])
        with fixed_trace(path, graph, 'F128', 1000, 2) as payload:
            initial, endpoint = [row[0] for row in decode(payload, 2, 'F128')]
        mantissa, exponent = initial.man_exp()
        initial_fraction = Fraction(int(mantissa)) * Fraction(2) ** int(exponent)
        reference_endpoint = 10**6 + (initial_fraction - 10**6) * Fraction(13, 43)
        # The entire fixture lies in the binade [2^19, 2^20).
        ulp = Fraction(2) ** (19 - 112)
        mantissa, exponent = endpoint.man_exp()
        endpoint_units = Fraction(int(mantissa)) * Fraction(2) ** int(exponent) / ulp
        error_ulps = abs(endpoint_units - round(reference_endpoint / ulp))

    # These negative controls independently establish a discretization effect
    # and an endpoint equation without real roots, respectively.
    controls = []
    for method, growth, initial in (('euler', 4., .125), ('trap', 16., 2.)):
        node = Model('logistic', 'logistic', (initial,), (growth,))
        graph = document(node, method, 2, 2)
        diagram = output / f'logistic-{method}.s7diagram'
        probes = diagram.with_suffix('.probes.json')
        write_json(diagram, graph)
        write_json(probes, {'probes': graph['probes']})
        _, samples, terminal = trace_native(build / 's7-research-trace', diagram, probes, 5,
                                            output / f'logistic-{method}.jsonl')
        points = [float.fromhex(sample['values'][0]) for sample in samples]
        if method == 'euler':
            overshoot = next((index for index, value in enumerate(points) if value > 1), None)
            passed = overshoot == 3 and terminal['status'] == 'complete'
        else:
            passed = terminal['status'] == 'step_failed' and terminal['completed_step'] == 0 and not points
        controls.append({'method': method, 'samples': points, 'terminal': terminal, 'meets_expectation': passed})
    return {'cases': rows, 'control_compile_command': compile_control,
            'stiff': {'error_ulps': float(error_ulps), **cost},
            'logistic_controls': controls, 'meets_budget': error_ulps <= 1
            and all(row['meets_budget'] for row in rows) and all(row['meets_expectation'] for row in controls)}


def check_parameter_sweeps(build, output):
    examples = REPO / 's7l2/examples/sweeps'
    runner = str(build / 's7runtime/s7runtime')
    evidence = {}

    def simulate(diagram, duration, *arguments):
        command = [runner, 'simulate', '--schema', str(diagram), '--duration', str(duration), *arguments]
        result = subprocess.check_output(command, text=True, timeout=180)
        rows = list(csv.DictReader(result.splitlines()))
        return command, rows

    def values(selection):
        if isinstance(selection, list):
            return selection
        start, stop, step = (Decimal(str(selection[key])) for key in ('start', 'stop', 'step'))
        return [float(start + index * step) for index in range(int((stop - start) // step) + 1)]

    for name, runs in (('rc', 3), ('oscillator', 3), ('rlc', 8), ('pendulum', 3),
                       ('first-order-pid', 9), ('dc-motor', 3)):
        diagram = examples / (name + '.s7diagram')
        graph = json.loads(diagram.read_text())
        run = graph['studio_run']
        duration = run['runtime_seconds']
        steps = int(Fraction(duration) / Fraction(str(graph['dt'])))
        axes = [axis['element'] + ':' + axis['parameter'] for axis in run['sweep']]
        signal_names = [probe['name'] for probe in graph['probes']]
        columns = ['step', 'time_s', *signal_names]
        selections = [values(axis['selection']) for axis in run['sweep']]
        expected = list(product(*(tuple(map(lambda item: Decimal(str(item)), axis)) for axis in selections)))
        command, grouped = simulate(diagram, duration, '--diagram-sweep')

        def traces(rows):
            traces_by_setting = {}
            for _, records in groupby(rows, lambda row: row['run']):
                records = list(records)
                settings = {tuple(Decimal(row['param:' + axis]) for axis in axes) for row in records}
                if len(settings) != 1 or len(records) != steps:
                    raise ValueError(f'Unexpected settings or publication count in {name}')
                settings, = settings
                if settings in traces_by_setting:
                    raise ValueError(f'Duplicate run for {settings} in {name}')
                traces_by_setting[settings] = [tuple(row[column] for column in columns) for row in records]
            return traces_by_setting

        forward = traces(grouped)
        if len(forward) != runs or list(forward) != expected:
            raise ValueError(f'Unexpected tuples in {name}: {list(forward)}')
        for axis, selection in zip(run['sweep'], selections, strict=True):
            axis['selection'] = list(reversed(selection))
        reverse = output / (name + '-reversed.s7diagram')
        reverse.write_text(json.dumps(graph) + '\n')
        reverse_command, reverse_rows = simulate(reverse, duration, '--diagram-sweep')
        backward = traces(reverse_rows)
        if forward != backward or list(backward) != list(reversed(expected)):
            raise ValueError(f'Reversing the tuple order changes {name} results')
        run_evidence = []
        for setting, trace in forward.items():
            overrides = [part for axis, value in zip(axes, setting, strict=True) for part in ('--set', f'{axis}={value}')]
            standalone, single = simulate(diagram, duration, *overrides)
            if trace != [tuple(row[column] for column in columns) for row in single]:
                raise ValueError(f'{name}, {setting}: sweep and standalone traces differ')
            entry = {'settings': list(map(str, setting)), 'command': standalone,
                     'first': dict(zip(columns, trace[0], strict=True)),
                     'last': dict(zip(columns, trace[-1], strict=True))}
            if name == 'first-order-pid':
                reference, measured = columns.index('reference'), columns.index('output')
                differences = [(float(row[measured]) - float(row[reference])) ** 2
                               for row in trace if Decimal(row[1]) >= Decimal('6.001')]
                entry['rmse_after_load'] = math.sqrt(math.fsum(differences) / len(differences))
            run_evidence.append(entry)
        binary = output / (name + '.s7sweep')
        export = [*command, '--sweep-file', str(binary)]
        subprocess.run(export, check=True, timeout=180)
        evidence[name] = {'command': command, 'reverse_command': reverse_command, 'export_command': export,
                          'steps_per_run': steps, 'runs': run_evidence}
        print(f'{name}: {runs} tuples match forward, reversed and fresh runs over {steps} publications', flush=True)
    return evidence


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', required=True, type=Path, help='built Release tree with research trace and control')
    parser.add_argument('--output', required=True, type=Path, help='new evidence directory outside the checkout')
    parser.add_argument('--mode', choices=('baseline', 'quick', 'gauss', 'width', 'sweeps', 'nonlinear', 'full'), default='quick',
                        help='record the historical baseline, run smoke checks, score F64 Gauss cases, '
                             'score both widths, verify the parameter sweep examples, score the nonlinear grid, or run all candidate checks')
    args = parser.parse_args()
    build, output = args.build_dir.resolve(), args.output.resolve()
    try:
        cache = dict(line.split('=', 1) for line in (build / 'CMakeCache.txt').read_text().splitlines()
                     if line and not line.startswith(('#', '//')) and '=' in line)
        if cache.get('CMAKE_BUILD_TYPE:STRING') != 'Release':
            raise ValueError('Use a Release build')
        source = Path(cache['CMAKE_HOME_DIRECTORY:INTERNAL']).resolve().parent
        if output.is_relative_to(REPO) or output.is_relative_to(source):
            raise ValueError('Keep evidence outside the source checkouts')
        profile = json.loads(subprocess.check_output([sys.executable, str(source / 'tools/ai/env_probe.py')], text=True))
        if args.mode == 'baseline' and (profile['repo_sha'] != BASELINE or profile['dirty_worktree']):
            raise ValueError(f'Use a clean baseline worktree at {BASELINE}')
        output.mkdir()
        results = {'mode': args.mode, 'environment': profile, 'cmake': {
            key: value for key, value in cache.items()
            if key.startswith(('CMAKE_BUILD_TYPE:', 'CMAKE_CXX_COMPILER:', 'CMAKE_CXX_FLAGS', 'S7_BUILD_STUDIO:'))}}
        if args.mode in ('sweeps', 'full'):
            results['parameter_sweeps'] = check_parameter_sweeps(build, output)
        if args.mode in ('nonlinear', 'full'):
            results['nonlinear'] = measure_nonlinear(build, output, cache)
        if args.mode not in ('sweeps', 'nonlinear'):
            results['ctest'] = verify_regressions(build, output, args.mode == 'full')
            results.update(measure(build, output, args.mode))
        (output / 'summary.json').write_text(json.dumps(results, indent=2, allow_nan=False) + '\n')
        print(output / 'summary.json')
        regression_failed = results.get('ctest', {}).get('exit_code', 0) != 0
        gauss_failed = args.mode in ('gauss', 'full') and (
            not results['gauss_stiff']['meets_budget']
            or any(not row['runs'][0]['meets_budget'] for row in results['gauss_losses']))
        width_budget_failed = not results.get('binary128_harmonic', {}).get('meets_harmonic_budget', True)
        nonlinear_failed = not results.get('nonlinear', {}).get('meets_budget', True)
        return int(regression_failed or gauss_failed or width_budget_failed or nonlinear_failed)
    except (OSError, KeyError, ValueError, ArithmeticError, ImportError, RuntimeError, subprocess.SubprocessError) as error:
        print(f'Numerical check failed: {error}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
