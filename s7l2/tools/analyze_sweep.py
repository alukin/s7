#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Estimate and plot responses from `s7runtime simulate` CSV files."""

import argparse
from bisect import bisect_left, bisect_right
import csv
from dataclasses import dataclass, field
import json
import math
from pathlib import Path
import statistics
import sys


@dataclass
class Run:
    parameters: dict[str, str]
    times: list[float] = field(default_factory=list)
    values: list[float] = field(default_factory=list)
    errors: list[float] = field(default_factory=list)
    last_step: int = 0
    last_time: float = -math.inf


METRICS = ('final', 'mean', 'rms', 'peak_abs', 'stddev', 'rmse')


def finite(text):
    value = float(text)
    if not math.isfinite(value):
        raise ValueError(f'expected a finite number, got {text!r}')
    return value


def parse_filter(text):
    name, sep, value = text.partition('=')
    if not sep or not name or not value:
        raise ValueError(f'expected PARAM=JSON, got {text!r}')
    return name, json.loads(value)


def load_reference(args):
    times, values = [], []
    with args.reference_csv.open(newline='', encoding='utf-8') as stream:
        rows = csv.DictReader(stream)
        columns = rows.fieldnames or []
        if len(columns) != len(set(columns)) or not {'time_s', args.reference}.issubset(columns):
            raise ValueError('reference CSV needs unique columns including time_s and the selected reference')
        for row in rows:
            if None in row or any(value is None for value in row.values()):
                raise ValueError(f'incomplete reference CSV row at line {rows.line_num}')
            time = finite(row['time_s'])
            if times and time <= times[-1]:
                raise ValueError('reference CSV times must be strictly increasing')
            times.append(time)
            values.append(finite(row[args.reference]))
    if not times:
        raise ValueError('reference CSV has no samples')

    def at(time):
        first = bisect_left(times, time - args.reference_tolerance)
        after = bisect_right(times, time + args.reference_tolerance)
        if after - first != 1:
            raise ValueError(f'expected one reference sample at {time:g} s, found {after - first}')
        return values[first]

    return at


def read_runs(args):
    filters = [parse_filter(value) for value in args.where]
    reference = load_reference(args) if args.reference_csv else None
    with args.csv.open(newline='', encoding='utf-8') as stream:
        rows = csv.DictReader(stream)
        names = rows.fieldnames or []
        required = {'run', 'step', 'time_s', args.signal}
        if args.reference and reference is None:
            required.add(args.reference)
        if len(set(names)) != len(names) or required.difference(names):
            raise ValueError(f'duplicate or missing CSV columns ({", ".join(sorted(required.difference(names)))})')
        parameters = [name for name in names if name.startswith('param:')]
        for name, _ in filters:
            if f'param:{name}' not in parameters and not (name == 'sampling_rate_hz' and name in names):
                raise ValueError(f'unknown parameter {name!r}')
        runs = {}
        horizons = {}
        for row in rows:
            if None in row or any(value is None for value in row.values()):
                raise ValueError(f'incomplete CSV row at line {rows.line_num}')
            run_id = int(row['run'])
            settings = {name.removeprefix('param:'): row[name] for name in parameters}
            if 'sampling_rate_hz' in row:
                settings = {'sampling_rate_hz': row['sampling_rate_hz'], **settings}
            run = runs.get(run_id)
            if run is None:
                if any(json.loads(settings[name]) != value for name, value in filters):
                    continue
                if run_id <= 0:
                    raise ValueError(f'invalid run number at line {rows.line_num}')
                run = Run(settings)
                runs[run_id] = run
                if 'expected_steps' in row:
                    horizons[run_id] = int(row['expected_steps'])
            step = int(row['step'])
            time = finite(row['time_s'])
            if run_id in horizons and horizons[run_id] != int(row['expected_steps']):
                raise ValueError(f'inconsistent expected step count in run {run_id}')
            if settings != run.parameters or step != run.last_step + 1 or time <= run.last_time:
                raise ValueError(f'inconsistent settings or sample order in run {run_id} at line {rows.line_num}')
            run.last_step, run.last_time = step, time
            if args.window and not args.window[0] <= time <= args.window[1]:
                continue
            value = finite(row[args.signal])
            run.times.append(time)
            run.values.append(value)
            if args.reference:
                target = reference(time) if reference else finite(row[args.reference])
                run.errors.append(finite(value - target))
    if not runs:
        raise ValueError('no runs match the selected parameters')
    if horizons:
        if any(run.last_step != horizons[run_id] for run_id, run in runs.items()):
            raise ValueError('a sweep run did not reach its expected step count.')
    elif len({run.last_step for run in runs.values()}) != 1:
        raise ValueError('sweep runs have different step counts. Check whether the simulation completed.')
    for run_id, run in runs.items():
        if not run.values:
            raise ValueError(f'no samples in the selected window for run {run_id}')
    return runs


def rms(values):
    scale = max(map(abs, values))
    if scale == 0:
        return 0.0
    return scale * math.sqrt(statistics.fmean((value / scale) ** 2 for value in values))


def estimate(run):
    result = {'samples': len(run.values), 'start_s': run.times[0], 'end_s': run.times[-1],
              'final': run.values[-1], 'mean': statistics.fmean(run.values), 'rms': rms(run.values),
              'peak_abs': max(map(abs, run.values)), 'stddev': statistics.pstdev(run.values)}
    if run.errors:
        result['rmse'] = rms(run.errors)
    return result


def write_summary(out, runs, estimates):
    parameters = list(next(iter(runs.values())).parameters)
    writer = csv.writer(out, lineterminator='\n')
    writer.writerow(['run', *(f'param:{key}' for key in parameters), *next(iter(estimates.values()))])
    for run_id, run in runs.items():
        writer.writerow([run_id, *run.parameters.values(), *estimates[run_id].values()])


def coordinates(runs, axes):
    points = []
    for run in runs.values():
        point = []
        for axis in axes:
            if axis not in run.parameters:
                raise ValueError(f'unknown plot parameter {axis!r}')
            value = json.loads(run.parameters[axis])
            if type(value) not in (float, int):
                raise ValueError(f'plot parameter {axis!r} needs numeric values')
            point.append(finite(value))
        points.append(tuple(point))
    if len(set(points)) != len(points):
        raise ValueError('more than one run occupies a plot coordinate. Slice other parameters with --where.')
    return points


def plot(args, runs, estimates, best):
    if args.view == 'curve' and not args.x:
        raise ValueError('a curve needs --x PARAM')
    if args.view == 'surface' and (not args.x or not args.y or args.x == args.y):
        raise ValueError('a surface needs distinct --x PARAM and --y PARAM')
    try:
        import matplotlib
        matplotlib.use('Agg')
        import matplotlib.pyplot as plt
    except ImportError as error:
        raise ValueError('plotting requires matplotlib') from error

    fig = plt.figure(figsize=(8, 5), layout='constrained')
    ax = fig.add_subplot(projection='3d' if args.view == 'surface' else None)
    try:
        if args.view == 'traces':
            for run_id, run in runs.items():
                label = ', '.join(f'{name}={value}' for name, value in run.parameters.items()) or f'Run {run_id}'
                ax.plot(run.times, run.values, label=label)
            ax.set(xlabel='Model time (s)', ylabel=args.signal)
            if len(runs) <= 12:
                ax.legend(fontsize='small')
        else:
            label = f'{args.metric.upper()} of {args.signal}'
            values = [estimates[run][args.metric] for run in runs]
            best_index = list(runs).index(best) if best is not None else None
            ax.set_title(label)
            ax.set_xlabel(args.x)
            if args.view == 'curve':
                points = coordinates(runs, [args.x])
                ordered = sorted((point[0], value) for point, value in zip(points, values, strict=True))
                ax.plot(*zip(*ordered), marker='o')
                ax.set_ylabel(label)
                if best_index is not None:
                    ax.scatter(points[best_index][0], values[best_index], marker='*', color='tab:red', s=125, zorder=3)
            else:
                points = coordinates(runs, [args.x, args.y])
                xs, ys = sorted({point[0] for point in points}), sorted({point[1] for point in points})
                if len(xs) < 2 or len(ys) < 2 or len(xs) * len(ys) != len(points):
                    raise ValueError('a surface needs a complete grid with at least two values per axis')
                import numpy as np
                grid = dict(zip(points, values, strict=True))
                x_grid, y_grid = np.meshgrid(xs, ys)
                z_grid = np.array([[grid[x, y] for x in xs] for y in ys])
                ax.plot_surface(x_grid, y_grid, z_grid, cmap='viridis', alpha=.8)
                ax.scatter(*zip(*points), values, color='black', s=13)
                if best_index is not None:
                    ax.scatter(*points[best_index], values[best_index], marker='*', color='tab:red', s=125)
                ax.set_ylabel(args.y)
                ax.set_zlabel(args.metric.upper())
        if args.view != 'surface':
            ax.grid(alpha=.25)
        fig.savefig(args.plot, dpi=160)
    finally:
        plt.close(fig)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('csv', type=Path)
    parser.add_argument('--signal', required=True, help='CSV signal column')
    parser.add_argument('--reference', help='reference signal column for RMSE')
    parser.add_argument('--reference-csv', type=Path, help='optional separate reference CSV with time_s')
    parser.add_argument('--reference-tolerance', type=finite, default=1e-12, metavar='SECONDS',
                        help='maximum reference timestamp difference (default 1e-12 s)')
    parser.add_argument('--window', nargs=2, type=finite, metavar=('START_S', 'END_S'))
    parser.add_argument('--where', action='append', default=[], metavar='PARAM=JSON')
    parser.add_argument('--summary', type=Path, help='summary CSV destination (default stdout)')
    parser.add_argument('--plot', type=Path, help='save a plot, for example result.png or result.svg')
    parser.add_argument('--view', choices=('traces', 'curve', 'surface'), default='traces')
    parser.add_argument('--x', metavar='PARAM')
    parser.add_argument('--y', metavar='PARAM')
    parser.add_argument('--metric', choices=METRICS, default='rms')
    parser.add_argument('--best', action='store_true', help='report the run minimizing --metric to stderr')
    args = parser.parse_args(argv)
    try:
        if args.window and args.window[0] > args.window[1]:
            raise ValueError('the start of --window must precede or equal its end')
        if args.metric == 'rmse' and not args.reference:
            raise ValueError('the rmse metric requires --reference')
        if args.reference_csv and not args.reference:
            raise ValueError('--reference-csv requires --reference COLUMN')
        if args.reference_tolerance < 0:
            raise ValueError('--reference-tolerance must be nonnegative')
        sources = {args.csv.resolve()}
        if args.reference_csv:
            sources.add(args.reference_csv.resolve())
        destinations = [path.resolve() for path in (args.summary, args.plot) if path]
        if sources.intersection(destinations) or len(set(destinations)) != len(destinations):
            raise ValueError('input, summary and plot must use different files')
        runs = read_runs(args)
        estimates = {run_id: estimate(run) for run_id, run in runs.items()}
        best = min(estimates, key=lambda run_id: (estimates[run_id][args.metric], run_id)) if args.best else None
        if args.plot:
            plot(args, runs, estimates, best)
        if args.summary:
            with args.summary.open('w', newline='', encoding='utf-8') as out:
                write_summary(out, runs, estimates)
        else:
            write_summary(sys.stdout, runs, estimates)
        if best is not None:
            settings = ', '.join(f'{name}={value}' for name, value in runs[best].parameters.items())
            print(f"Minimum {args.metric}: {estimates[best][args.metric]:.9g} (run {best}{', ' + settings if settings else ''})",
                  file=sys.stderr)
        return 0
    except (ValueError, TypeError, OSError, OverflowError, csv.Error) as error:
        parser.exit(1, f'analyze_sweep: {error}\n')


if __name__ == '__main__':
    sys.exit(main())
