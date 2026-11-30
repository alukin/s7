#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: CC0-1.0
"""IN06–IN08 and SP16: Wiener and Kalman estimation, time-delay estimation and
whole-frame 2D filtering; standard Python only.

Drawing helpers and one small design calculation: the IN06 FIR Wiener taps
solve the Wiener–Hopf normal equations of the stated AR(1)-plus-white-noise
model (Gaussian elimination below). Nothing here simulates a graph. Each
lab's equations and oracle are in its guide and in
s7tests/education_estimation_reference.hpp; library cross-checks are in
tools/gen_education_estimation_fixtures.py.
"""
import json
import math
from generate_foundations import diagram_path, Drawing
from generate_linear_labs import note_height

OCW = 'https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/resources/mit6_011s18lec{}/'
SIGPROC = 'https://sigproc.mit.edu/_static/fall26/'
WELCH_BISHOP = 'https://techreports.cs.unc.edu/papers/95-041.pdf'

# IN06 model: s[n] = 0.8 s[n−1] + w[n], w ~ N(0, 0.75²); x[n] = s[n] + v[n], v ~ N(0, 1).
AR_POLE, DRIVE_STD, SENSOR_STD, TAPS = .8, .75, 1., 8
# IN07 model: x[n] = x[n−1] + w[n], w ~ N(0, 0.125²); z[n] = x[n] + v[n], v ~ N(0, 0.5²).
PROCESS_STD, MEASUREMENT_STD = .125, .5
# IN08: 8 kHz, c = 343 m/s, path delays 20 and 27 samples, 256-sample window.
RATE_HZ, SOUND_MPS, DELAY_A, DELAY_B, WINDOW, MAX_LAG, HOP = 8000, 343, 20, 27, 256, 16, 32
# SP16: a 32×32 Gray8 test pattern.
SIDE = 32

# Elements that come from optional plugins, declared in the diagram's "requires".
PLUGIN_ELEMENTS = {'s7noise': {'WhiteNoiseGenerator'},
                   's7spectral': {'CrossCorrelation', 'ArgMax', 'Conv2D', 'FFT2D'}}
LABS = {
    'IN06': ('in06_wiener_filter', 'IN06-wiener-filter', 'How much noise can a filter remove?', .01, 40),
    'IN07': ('in07_kalman_filter', 'IN07-kalman-filter', 'How sure is the Kalman filter?', .1, 60),
    'IN08': ('in08_time_delay', 'IN08-time-delay', 'Which microphone heard it first?', 1 / RATE_HZ, .25),
    'SP16': ('sp16_image_filtering', 'SP16-image-filtering', 'What does a filter do to a picture?', .25, 8),
}


def solve(matrix, vector):
    """Gaussian elimination with partial pivoting (small dense systems)."""
    n = len(vector)
    rows = [list(matrix[i]) + [vector[i]] for i in range(n)]
    for col in range(n):
        pivot = max(range(col, n), key=lambda r: abs(rows[r][col]))
        rows[col], rows[pivot] = rows[pivot], rows[col]
        for r in range(col + 1, n):
            f = rows[r][col] / rows[col][col]
            for c in range(col, n + 1):
                rows[r][c] -= f * rows[col][c]
    out = [0.] * n
    for r in reversed(range(n)):
        out[r] = (rows[r][n] - sum(rows[r][c] * out[c] for c in range(r + 1, n))) / rows[r][r]
    return out


def wiener_taps(sensor_std=SENSOR_STD, taps=TAPS):
    """Causal FIR Wiener filter: sum_j h[j] R_x(k−j) = R_sx(k), k = 0..M−1."""
    var_s = DRIVE_STD ** 2 / (1 - AR_POLE ** 2)
    r_s = [var_s * AR_POLE ** k for k in range(taps)]
    r_x = [[r_s[abs(i - j)] + (sensor_std ** 2 if i == j else 0) for j in range(taps)] for i in range(taps)]
    return solve(r_x, r_s)


class Lab(Drawing):
    def wire_from(self, source, port_out, target, port_in=0, *, observer=False):
        if not observer:
            self.connections.append(dict(from_element=source, from_port=port_out, to_element=target, to_port=port_in))
        self.wires.append(dict(id=f'w{len(self.wires)}', **{'from': {'port': [source, 'out', port_out]},
                                                            'to': {'port': [target, 'in', port_in]}}, bends=[]))

    def scope(self, channels, x, y, ident, title):
        """channels: (name, source, source_port, unit)."""
        self.nodes.append(dict(id=ident, position=[x, y], observer=True, type='Scope', title=title,
                               params=dict(channel_count=len(channels), channel_names=[c[0] for c in channels],
                                           channel_units=[c[3] for c in channels])))
        for port, (_, source, out, _) in enumerate(channels):
            self.wire_from(source, out, ident, port, observer=True)

    def video(self, source, x, y, ident, title):
        self.nodes.append(dict(id=ident, position=[x, y], observer=True, type='VideoPlayer', title=title))
        self.wire_from(source, 0, ident, 0, observer=True)

    def meter(self, prefix, a, b, x, y, alpha, title):
        """Exponential average of (a − b)²: m[n] = alpha·e² + (1 − alpha)·m[n−1]."""
        self.element(prefix + '_squared', 'Multiply', {}, x, y, 'Squared error')
        self.element(prefix + '_meter', 'IirFilter', dict(b0=alpha, b1=0, a1=-(1 - alpha)), x + 12, y, title)
        self.wire(a, prefix + '_squared', 0)
        self.wire(b, prefix + '_squared', 1)
        self.wire(prefix + '_squared', prefix + '_meter')


def make(lab):
    ident, slug, title, h, duration = LABS[lab]
    d = Lab()
    sheet = (420, 297)
    if lab == 'IN06':
        taps = wiener_taps()
        y = 20
        d.element('drive', 'WhiteNoiseGenerator', dict(amplitude=DRIVE_STD, seed=11), 3, y, 'Drive w: N(0, 0.75²), seed 11')
        d.element('signal', 'Adder', dict(weights=[1, AR_POLE]), 16, y, 's[n] = w[n] + 0.8·s[n−1]')
        d.element('signal_memory', 'Delay', dict(initial_value=0), 29, y + 8, 's[n−1]: starts at 0')
        d.wire('drive', 'signal', 0)
        d.wire('signal', 'signal_memory')
        d.wire('signal_memory', 'signal', 1)
        d.element('sensor_noise', 'WhiteNoiseGenerator', dict(amplitude=SENSOR_STD, seed=12), 3, y + 16,
                  'Sensor noise v: N(0, 1), seed 12')
        d.element('observed', 'Adder', dict(weights=[1, 1]), 29, y + 16, 'Observed x = s + v')
        d.element('wiener', 'FirFilter', dict(taps=taps), 42, y + 16, f'{TAPS}-tap Wiener filter (normal equations)')
        d.element('error', 'Adder', dict(weights=[1, -1]), 55, y + 16, 'Error s − ŝ')
        d.wire('signal', 'observed', 0)
        d.wire('sensor_noise', 'observed', 1)
        d.wire('observed', 'wiener')
        d.wire('signal', 'error', 0)
        d.wire('wiener', 'error', 1)
        d.meter('wiener', 'error', 'error', 42, y + 25, .002, 'Wiener MSE, 5 s average')
        d.meter('raw', 'sensor_noise', 'sensor_noise', 3, y + 25, .002, 'Raw MSE (x − s)², 5 s average')
        d.scope([('signal', 'signal', 0, 'V'), ('observed', 'observed', 0, 'V'), ('estimate', 'wiener', 0, 'V')],
                68, y, 'signal_scope', 'Signal, observation and estimate (V)')
        d.scope([('raw_mse', 'raw_meter', 0, 'V²'), ('wiener_mse', 'wiener_meter', 0, 'V²')], 68, y + 25, 'mse_scope',
                'Mean-square error (V²)')
        question = 'How much noise can a filter remove from a signal it has never seen?'
        prediction = ('Raw observation MSE is 1 V². The 8-tap Wiener filter predicts 0.4618 V² (h[0] = 0.4618); '
                      'the meters settle near 1 and 0.46 V².')
        experiment = 'Set sensor_noise amplitude 1 → 2. Predict: the same taps now give 1.247 V²; redesigned taps would give 0.878 V².'
        links = (f'[MIT 6.011 Wiener filtering]({OCW.format(20)})', f'[MIT 6.011 normal equations]({OCW.format(15)})')
    elif lab == 'IN07':
        y = 20
        q, r = PROCESS_STD ** 2, MEASUREMENT_STD ** 2
        d.element('process_noise', 'WhiteNoiseGenerator', dict(amplitude=PROCESS_STD, seed=21), 3, y,
                  'Process noise w: N(0, 0.125²), seed 21')
        d.element('position', 'Adder', dict(weights=[1, 1]), 16, y, 'x[n] = x[n−1] + w[n]')
        d.element('position_memory', 'Delay', dict(initial_value=0), 29, y + 8, 'x[n−1]: starts at 0')
        d.wire('process_noise', 'position', 0)
        d.wire('position', 'position_memory')
        d.wire('position_memory', 'position', 1)
        d.element('sensor_noise', 'WhiteNoiseGenerator', dict(amplitude=MEASUREMENT_STD, seed=22), 3, y + 16,
                  'Sensor noise v: N(0, 0.5²), seed 22')
        d.element('measurement', 'Adder', dict(weights=[1, 1]), 29, y + 16, 'Measurement z = x + v')
        d.element('kalman', 'KalmanFilter', dict(A=[[1]], H=[[1]], Q=[[q]], R=[[r]], initial_state=[0],
                                                 initial_covariance=[[q]], measurement_names=['z'],
                                                 output_names=['estimate', 'variance']),
                  42, y + 16, 'Kalman filter: Q = 0.015625, R = 0.25')
        d.element('error', 'Adder', dict(weights=[1, -1]), 55, y + 16, 'Error x − x̂')
        d.wire('position', 'measurement', 0)
        d.wire('sensor_noise', 'measurement', 1)
        d.wire('measurement', 'kalman')
        d.wire('position', 'error', 0)
        d.wire_from('kalman', 0, 'error', 1)
        d.meter('error', 'error', 'error', 42, y + 27, .02, 'Squared error, 5 s average')
        d.scope([('position', 'position', 0, 'm'), ('measurement', 'measurement', 0, 'm'), ('estimate', 'kalman', 0, 'm')],
                68, y, 'track_scope', 'Position, measurement and estimate (m)')
        d.scope([('variance', 'kalman', 1, 'm²'), ('squared_error', 'error_meter', 0, 'm²')], 68, y + 27, 'variance_scope',
                'Filter variance and measured squared error (m²)')
        question = 'The filter reports its own uncertainty. Should you believe it?'
        prediction = ('Variance starts at 0.0147 m² and settles at 0.05517 m² (gain 0.2207); '
                      'the averaged squared error wanders around it. Raw measurements have 0.25 m².')
        experiment = ('Set sensor_noise amplitude 0.5 → 1 without changing R. Predict: variance unchanged, '
                      'actual error 0.148 m². The filter cannot see its own model error.')
        links = (f'[MIT 6.011 observers]({OCW.format(9)})', f'[Welch & Bishop, TR 95-041]({WELCH_BISHOP})')
    elif lab == 'IN08':
        y = 20
        meters = SOUND_MPS / RATE_HZ
        d.element('source', 'PRBSGenerator', dict(order=15, seed=1, bit_time=1 / RATE_HZ, low=-1, high=1), 3, y,
                  'Source: PRBS15, ±1, one bit per sample')
        for k, (name, delay, seed, yy) in enumerate((('a', DELAY_A, 31, y), ('b', DELAY_B, 32, y + 14))):
            taps = [0] * (delay + 1)
            taps[delay] = 1
            d.element('path_' + name, 'FirFilter', dict(taps=taps), 16, yy,
                      f'Path to {name.upper()}: {delay} samples = {delay * meters:.6g} m')
            d.element('noise_' + name, 'WhiteNoiseGenerator', dict(amplitude=1, seed=seed), 16, yy + 7,
                      f'Noise at {name.upper()}: N(0, 1), seed {seed}')
            d.element('mic_' + name, 'Adder', dict(weights=[1, 1]), 29, yy + 3, f'Microphone {name.upper()}')
            d.wire('source', 'path_' + name)
            d.wire('path_' + name, 'mic_' + name, 0)
            d.wire('noise_' + name, 'mic_' + name, 1)
        d.element('xcorr', 'CrossCorrelation', dict(window=WINDOW, max_lag=MAX_LAG, hop=HOP, scaling='coeff'), 42, y + 8,
                  'xcorr(B, A): 256 samples, lags ±16, every 32')
        d.wire('mic_b', 'xcorr', 0)
        d.wire('mic_a', 'xcorr', 1)
        d.element('peak', 'ArgMax', dict(length=2 * MAX_LAG + 1, element_type='F64', index_offset=-MAX_LAG), 55, y + 8,
                  'Lag of the peak (samples)')
        d.wire('xcorr', 'peak')
        d.element('path_difference', 'Gain', dict(factor=meters), 55, y + 18, 'Path difference: 0.042875 m per sample')
        d.wire('peak', 'path_difference')
        d.scope([('mic_a', 'mic_a', 0, 'V'), ('mic_b', 'mic_b', 0, 'V')], 68, y, 'microphone_scope', 'Microphones A and B (V)')
        d.scope([('lag', 'peak', 0, 'samples'), ('path_difference', 'path_difference', 0, 'm'),
                 ('peak_coefficient', 'peak', 1, '1'), ('valid', 'xcorr', 1, '1')], 68, y + 10, 'delay_scope',
                'Delay estimate')
        question = 'Two microphones hear the same noise. Which one heard it first, and by how much?'
        prediction = ('B is 7 samples (0.875 ms, 0.300 m) farther. Lag reads −16 until valid = 1 at sample 256, '
                      'then 7 every time; peak coefficient ≈ 0.5.')
        experiment = 'Set noise_b amplitude 1 → 8 (−18 dB). Predict: lag 7 in only about a quarter of the windows.'
        links = (f'[MIT 6.011 WSS processes]({OCW.format(16)})', '[MATLAB xcorr lag convention](https://www.mathworks.com/help/signal/ref/xcorr.html)')
    else:
        y = 20
        d.element('pattern', 'TestPatternFrame', dict(width=SIDE, height=SIDE, format='gray8', source_id=16), 3, y + 8,
                  '32×32 checkerboard, moving bar')
        d.element('blur', 'Conv2D', dict(rows=SIDE, cols=SIDE, kernel=[[1 / 16, 2 / 16, 1 / 16], [2 / 16, 4 / 16, 2 / 16],
                                                                        [1 / 16, 2 / 16, 1 / 16]],
                                         mode='same', boundary='fill', fill_value=0, input_type='U8', output_type='U8'),
                  20, y, 'Low-pass [1 2 1]ᵀ[1 2 1]/16, zero fill')
        d.element('edges', 'Conv2D', dict(rows=SIDE, cols=SIDE, kernel=[[0, -1, 0], [-1, 4, -1], [0, -1, 0]], mode='same',
                                          boundary='symm', fill_value=0, input_type='U8', output_type='U8'),
                  20, y + 9, 'Edges: −Laplacian, mirrored border')
        d.element('spectrum', 'FFT2D', dict(rows=SIDE, cols=SIDE, input_type='U8', norm='backward', shift=True,
                                            output='log_magnitude_u8'),
                  20, y + 18, '2D DFT, centred, log magnitude')
        for target in ('blur', 'edges', 'spectrum'):
            d.wire('pattern', target)
        d.video('pattern', 36, y + 8, 'pattern_view', 'Input frame')
        d.video('blur', 50, y, 'blur_view', 'Low-pass')
        d.video('edges', 50, y + 9, 'edges_view', 'Edges')
        d.video('spectrum', 50, y + 18, 'spectrum_view', 'log |X[k, l]|')
        question = 'What does a filter do to a picture, and where does the picture live in frequency?'
        prediction = ('Blur: interior 98 or 142; last frame top-left 32 → 18 (zero fill). Spectrum: 96 lit bins on three '
                      'horizontal lines (k = 0, ±8) with four bright peaks at (±8, ±8); they never move.')
        experiment = 'Set blur fill_value 0 → 120. Predict: the dark border ring disappears (top-left 70.5 → 70, half to even); the interior is unchanged.'
        links = (f'[MIT 6.3000 2D Fourier transforms]({SIGPROC}lectures/2D_Fourier_Transforms_1-handout.pdf)',
                 f'[MIT 6.3000 filtering images]({SIGPROC}recitations/Filtering_Images-handout.pdf)')

    frame_width = int(sheet[0] * 96 / 25.4) - 100
    rate = f'{1 / h:g} Hz'
    notes = (f'**{lab} — {title}**  \n'
             f'**{question}** Run **{duration:g} s at {rate}**, then open the viewers.  \n'
             f'{prediction}  \n{experiment}  \n'
             f'[Open {lab} student lab](qrc:/s7studio/help/education/labs/{slug}/README.md) · {links[0]} · {links[1]}')
    height = max(260, note_height(notes, 18, frame_width))
    shift = max(0, 1 + math.ceil(height / 20) + 2 - 20)  # the graph starts two grid steps below the notes
    for node in d.nodes:
        node['position'][1] += shift
    schema = dict(name=f'{lab} — {title}', dt=h, elements=d.elements, connections=d.connections)
    requires = []
    for plugin, provided in PLUGIN_ELEMENTS.items():
        used = sorted({e['type'] for e in d.elements} & provided)
        if used:
            requires.append(dict(plugin=plugin, version='1.0.0', elements=used))
    if requires:
        schema['requires'] = requires
    return dict(id=ident, dt=h, description=f'Original S7 lesson {lab}; see its linked student guide.',
                document_kind='s7.diagram',
                studio_run=dict(runtime_seconds=duration, clear_scope_traces=True),
                sheet=dict(orientation='landscape', width_mm=sheet[0], height_mm=sheet[1]),
                schema=schema,
                probes=[], diagram=dict(grid=dict(step=20, mm_per_step=5.291666666666667),
                                        nodes=d.nodes, wires=d.wires, text_frames=[dict(id='notes', position=[2, 1],
                                        params=dict(text=notes, text_format='markdown', width=frame_width,
                                                    height=height, font_size=18))]))


if __name__ == '__main__':
    for lab, (ident, *_) in LABS.items():
        diagram_path(ident + '.s7diagram').write_text(json.dumps(make(lab), indent=2) + '\n')
