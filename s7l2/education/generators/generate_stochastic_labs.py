#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: CC0-1.0
"""SP15 and IN01–IN05: noise, random processes, correlation, PSD and detection.

Drawing helpers only; every graph is explicit S7 blocks and no statistics are
computed here. Each lab's equations, confidence intervals and oracle are in
its guide and in s7tests/education_stochastic_reference.hpp.

All six labs run at 64 Hz (h = 1/64 s, exact in binary). Noise comes from the
s7noise plugin's WhiteNoiseGenerator (Gaussian, standard deviation
`amplitude`, nonzero `seed` repeatable on one build, not across standard
libraries). IN02 also uses the s7spectral plugin's CrossCorrelation and ArgMax.

    python3 education/generators/generate_stochastic_labs.py
"""
import json
import math
from generate_foundations import diagram_path, Drawing
from generate_linear_labs import note_height

RATE = 64
H = 1 / RATE
MIT = 'https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/resources/mit6_011s18lec{}/'
NOISE = dict(plugin='s7noise', version='1.0.0', elements=['WhiteNoiseGenerator'])
SPECTRAL = dict(plugin='s7spectral', version='1.0.0', elements=['CrossCorrelation', 'ArgMax'])
BARKER5 = [1, 1, 1, -1, 1]
# id: (file, slug, title, seconds, MIT lecture, S7 help page)
LABS = {
    'SP15': ('sp15_noise_correlation', 'SP15-noise-correlation', 'Random, or only random-looking?', 8, 15, 'STUDIO_SPECTRUM.md'),
    'IN01': ('in01_ensemble_statistics', 'IN01-ensemble-statistics', 'One run or many runs?', 4, 15, 'SCOPE_RESULTS.md'),
    'IN02': ('in02_correlation_delay', 'IN02-correlation-delay', 'How late is the echo?', 8, 16, 'STUDIO_PAIR_ANALYSIS.md'),
    'IN03': ('in03_power_spectral_density', 'IN03-power-spectral-density', 'Where does the power live?', 16, 18, 'STUDIO_SPECTRUM.md'),
    'IN04': ('in04_random_lti', 'IN04-random-lti', 'Identify a filter with noise', 16, 17, 'STUDIO_SPECTRUM.md'),
    'IN05': ('in05_matched_filter', 'IN05-matched-filter', 'Find the pulse in the noise', 32, 24, 'CONVOLUTION.md'),
}


class Lab(Drawing):
    def wire_from(self, source, port_out, target, port_in=0, *, observer=False):
        if not observer:
            self.connections.append(dict(from_element=source, from_port=port_out, to_element=target, to_port=port_in))
        self.wires.append(dict(id=f'w{len(self.wires)}', **{'from': {'port': [source, 'out', port_out]},
                                                            'to': {'port': [target, 'in', port_in]}}, bends=[]))

    def scope(self, ident, title, channels, x, y):
        """channels: (name, source, source_port, unit)."""
        self.nodes.append(dict(id=ident, position=[x, y], observer=True, type='Scope', title=title,
                               params=dict(channel_count=len(channels), channel_names=[c[0] for c in channels],
                                           channel_units=[c[3] for c in channels])))
        for port, (_, source, out, _) in enumerate(channels):
            self.wire_from(source, out, ident, port, observer=True)


def running_mean(d, prefix, source, x, y, title):
    """mean[n] = (source[0] + … + source[n]) / (n + 1); `count` holds n + 1."""
    d.element(prefix + '_sum', 'Accumulator', dict(initial_value=0), x, y, 'Running sum')
    d.element(prefix, 'Divider', {}, x + 13, y, title)
    d.wire(source, prefix + '_sum')
    d.wire(prefix + '_sum', prefix)
    d.wire('count', prefix, 1)


def counter(d, x, y):
    d.element('one', 'Constant', dict(value=1), x, y, 'One per step')
    d.element('count', 'Accumulator', dict(initial_value=0), x + 13, y, 'Count n + 1')
    d.wire('one', 'count')


def lag_product(d, prefix, a, b, x, y, title):
    """mean of a[n]·b[n] over the run so far."""
    d.element(prefix + '_product', 'Multiply', {}, x, y, 'Product')
    d.wire(a, prefix + '_product', 0)
    d.wire(b, prefix + '_product', 1)
    running_mean(d, prefix, prefix + '_product', x + 13, y, title)


def make(lab, y0=None):
    """y0: the first element row, just below the notes frame (found by a first pass)."""
    ident, slug, title, seconds, lecture, page = LABS[lab]
    if y0 is None:
        frame = make(lab, 0)['diagram']['text_frames'][0]['params']
        y0 = math.ceil(1 + frame['height'] / 20) + 2
    d = Lab()
    requires = [NOISE]
    if lab == 'SP15':
        d.element('prbs', 'PRBSGenerator', dict(order=7, seed=1, bit_time=H, low=-1, high=1), 3, y0,
                  'Deterministic PRBS7: ±1 V, period 127')
        d.element('noise', 'WhiteNoiseGenerator', dict(amplitude=1, seed=15), 3, y0 + 16,
                  'Seeded Gaussian noise: σ = 1 V, seed 15')
        counter(d, 3, y0 + 32)
        for row, source in ((0, 'prbs'), (16, 'noise')):
            running_mean(d, source + '_mean', source, 18, y0 + row, f'{source} running mean (V)')
            d.element(source + '_previous', 'Delay', dict(initial_value=0), 18, y0 + row + 8, 'Previous sample: starts at 0 V')
            d.wire(source, source + '_previous')
            lag_product(d, source + '_lag1', source, source + '_previous', 31, y0 + row + 8,
                        f'{source} lag-1 product mean (V²)')
        d.scope('signals', 'Signals: PRBS and noise (V)', [('prbs', 'prbs', 0, 'V'), ('noise', 'noise', 0, 'V')], 70, y0)
        d.scope('statistics', 'Running statistics', [('prbs mean', 'prbs_mean', 0, 'V'), ('noise mean', 'noise_mean', 0, 'V'),
                                                     ('prbs lag-1', 'prbs_lag1', 0, 'V²'), ('noise lag-1', 'noise_lag1', 0, 'V²')],
                70, y0 + 14)
        question = 'Both signals look random. Which one is?'
        prediction = ('At t = 7.9375 s (four PRBS periods) the PRBS mean is exactly 1/127 = 0.00787 V and its lag-1 mean '
                      '−3/508 V²; the noise values fall within ±0.087 about 0 (95 %) and change with the seed.')
        experiment = 'Select noise, press F4, change seed 15 → 16 and rerun. Which curves change? Then set seed 0 twice.'
        sheet = (420, 330)
    elif lab == 'IN01':
        d.element('noise', 'WhiteNoiseGenerator', dict(amplitude=1, seed=101), 3, y0, 'Gaussian noise w: σ = 1 V, seed 101')
        counter(d, 3, y0 + 16)
        d.element('walk', 'Accumulator', dict(initial_value=0), 18, y0, 'Random walk S = w[0]+…+w[n]')
        d.wire('noise', 'walk')
        d.element('time_average', 'Divider', {}, 33, y0, 'Time average S/(n+1)')
        d.wire('walk', 'time_average'); d.wire('count', 'time_average', 1)
        d.element('root_count', 'MathFunction', dict(function='sqrt'), 33, y0 + 16, '√(n+1)')
        d.wire('count', 'root_count')
        d.element('normalized', 'Divider', {}, 48, y0 + 8, 'Normalized walk S/√(n+1)')
        d.wire('walk', 'normalized'); d.wire('root_count', 'normalized', 1)
        d.scope('scope', 'One realization (V)', [('noise', 'noise', 0, 'V'), ('walk', 'walk', 0, 'V'),
                                                 ('time average', 'time_average', 0, 'V'), ('normalized walk', 'normalized', 0, 'V')],
                64, y0 + 4)
        question = 'What does one run tell you about the ensemble?'
        prediction = ('At t = 4 s (n = 255): walk has standard deviation 16 V, time average 1/16 V, normalized walk 1 V. '
                      'One run gives one draw from each; only many seeds reveal the spread.')
        experiment = 'Rerun with seeds 101…105 (F4 on noise) and note walk at 4 s. Then seed 0 twice: can you reproduce it?'
        sheet = (400, 290)
    elif lab == 'IN02':
        requires = [NOISE, SPECTRAL]
        d.element('source', 'WhiteNoiseGenerator', dict(amplitude=1, seed=2), 3, y0, 'Source s: σ = 1 V, seed 2')
        previous = 'source'
        for k in range(1, 8):
            d.element(f'delay{k}', 'Delay', dict(initial_value=0), 3 + 10 * (k - 1), y0 + 10, f'Delay {k} of 7')
            d.wire(previous, f'delay{k}')
            previous = f'delay{k}'
        d.element('interference', 'WhiteNoiseGenerator', dict(amplitude=.5, seed=22), 3, y0 + 22, 'Interference v: σ = 0.5 V, seed 22')
        d.element('received', 'Adder', dict(weights=[1, 1]), 32, y0 + 22, 'Received r = s[n−7] + v')
        d.wire('delay7', 'received', 0); d.wire('interference', 'received', 1)
        d.element('echo', 'Adder', dict(weights=[1, .5]), 32, y0, 'Echo e = s + 0.5 s[n−7]')
        d.wire('source', 'echo', 0); d.wire('delay7', 'echo', 1)
        d.element('xcorr', 'CrossCorrelation', dict(window=256, max_lag=16, hop=1, scaling='biased'), 46, y0 + 22,
                  'R_rs(m), m = −16…16, last 256 samples')
        d.wire('received', 'xcorr', 0); d.wire('source', 'xcorr', 1)
        d.element('peak', 'ArgMax', dict(length=33, element_type='F64', index_offset=-16), 60, y0 + 22, 'Lag of the peak')
        d.wire('xcorr', 'peak')
        d.scope('scope', 'Correlation and delay', [
            ('source', 'source', 0, 'V'), ('interference', 'interference', 0, 'V'), ('received', 'received', 0, 'V'),
            ('echo', 'echo', 0, 'V'), ('lag', 'peak', 0, 'samples'), ('peak value', 'peak', 1, 'V²'),
            ('valid', 'xcorr', 1, '')], 76, y0 + 4)
        question = 'The received signal is the source, late and noisy. How late?'
        prediction = ('Once valid = 1 (t = 4 s), lag = +7 samples (109.4 ms) with peak ≈ 249/256 V². Before that the window '
                      'is filling: lag reads −16, peak 0.')
        experiment = 'F4 on interference: amplitude 0.5 → 2 V and rerun. Does the lag survive? Then try the guide’s too-small search range.'
        sheet = (470, 320)
    elif lab == 'IN03':
        d.element('tone', 'AnalogOscillator', dict(amplitude=1, frequency_hz=8), 3, y0, 'Tone: 1 V sine at 8 Hz')
        d.element('noise', 'WhiteNoiseGenerator', dict(amplitude=1, seed=3), 3, y0 + 12, 'Noise: σ = 1 V, seed 3')
        d.element('signal', 'Adder', dict(weights=[1, 1]), 18, y0 + 6, 'x = tone + noise')
        d.wire('tone', 'signal', 0); d.wire('noise', 'signal', 1)
        counter(d, 3, y0 + 24)
        lag_product(d, 'mean_square', 'signal', 'signal', 32, y0 + 6, 'Mean square of x (V²)')
        d.scope('scope', 'Record, then analyze PSD', [('tone', 'tone', 0, 'V'), ('noise', 'noise', 0, 'V'),
                                                      ('signal', 'signal', 0, 'V'), ('mean square', 'mean_square', 0, 'V²')],
                70, y0 + 4)
        question = 'A tone and noise have the same power. Why do their PSDs look so different?'
        prediction = ('Mean square → 1.5 V² (0.5 tone + 1 noise). One-sided Hann PSD: noise floor 2σ²/Fs = 0.03125 V²/Hz at any N; '
                      'tone peak (A²/2)/ENBW = 1.333 V²/Hz at N = 256, 5.333 at N = 1024.')
        experiment = 'Analyze signal with N = 256 and N = 1024. Which part grows? Integrate the PSD: do you get 1.5 V²?'
        sheet = (420, 300)
    elif lab == 'IN04':
        taps = [1, .5, -.25]
        d.element('noise', 'WhiteNoiseGenerator', dict(amplitude=1, seed=4), 3, y0, 'White input w: σ = 1 V, seed 4')
        d.element('system', 'FirFilter', dict(taps=taps), 18, y0, 'System h = [1, 0.5, −0.25]')
        d.wire('noise', 'system')
        counter(d, 3, y0 + 40)
        lag_product(d, 'output_power', 'system', 'system', 32, y0, 'Output mean square (V²)')
        d.element('w1', 'Delay', dict(initial_value=0), 3, y0 + 16, 'w[n−1]')
        d.element('w2', 'Delay', dict(initial_value=0), 3, y0 + 28, 'w[n−2]')
        d.wire('noise', 'w1'); d.wire('w1', 'w2')
        for k, row in ((0, 8), (1, 16), (2, 28)):
            lag_product(d, f'h{k}', 'system', ['noise', 'w1', 'w2'][k], 32, y0 + row, f'ĥ[{k}] = mean y[n]·w[n−{k}] (V²)')
        d.scope('scope', 'Identify h from noise', [('input', 'noise', 0, 'V'), ('output', 'system', 0, 'V'),
                                                   ('output power', 'output_power', 0, 'V²'), ('h0', 'h0', 0, 'V²'),
                                                   ('h1', 'h1', 0, 'V²'), ('h2', 'h2', 0, 'V²')], 70, y0 + 8)
        question = 'Can noise in and noise out reveal the filter?'
        prediction = ('Output power → σ²Σh² = 1.3125 V². Cross-correlations → σ²h[k]: 1, 0.5, −0.25 V², each ±0.1 (95 %) '
                      'after 16 s. Output PSD = |H|² × input PSD: 25 times larger at DC than at Nyquist.')
        experiment = 'F4 on noise: amplitude 1 → 2. Predict output power and ĥ. Why must you divide by σ²?'
        sheet = (420, 380)
    else:
        amplitude, threshold = 1, 2.5
        d.element('trigger', 'PulseGenerator', dict(low=0, high=1, duty=1 / 32, frequency_hz=2, phase=0), 3, y0,
                  'One 1 every 32 samples (2 Hz)')
        d.element('pulse', 'FirFilter', dict(taps=[amplitude * c for c in BARKER5]), 17, y0, 'Known pulse: Barker-5 chips ±1 V')
        d.wire('trigger', 'pulse')
        d.element('noise', 'WhiteNoiseGenerator', dict(amplitude=1, seed=5), 3, y0 + 14, 'Noise: σ = 1 V, seed 5')
        d.element('received', 'Adder', dict(weights=[1, 1]), 31, y0 + 7, 'Received = pulse + noise')
        d.wire('pulse', 'received', 0); d.wire('noise', 'received', 1)
        d.element('matched', 'FirFilter', dict(taps=BARKER5[::-1]), 45, y0, 'Matched filter: time-reversed pulse')
        d.element('mismatched', 'FirFilter', dict(taps=BARKER5), 45, y0 + 14, 'Mistake: pulse not reversed')
        d.wire('received', 'matched'); d.wire('received', 'mismatched')
        d.element('threshold', 'Constant', dict(value=threshold), 31, y0 + 21, 'Threshold γ = 2.5 V')
        d.element('decision', 'Comparator', dict(operation='gt'), 59, y0, 'Decide H1 if matched > γ')
        d.element('mismatched_decision', 'Comparator', dict(operation='gt'), 59, y0 + 14, 'Decide H1 if mismatched > γ')
        d.wire('matched', 'decision', 0); d.wire('threshold', 'decision', 1)
        d.wire('mismatched', 'mismatched_decision', 0); d.wire('threshold', 'mismatched_decision', 1)
        d.scope('scope', 'Detection', [('noise', 'noise', 0, 'V'), ('pulse', 'pulse', 0, 'V'), ('received', 'received', 0, 'V'),
                                       ('matched', 'matched', 0, 'V'), ('decision', 'decision', 0, ''),
                                       ('mismatched', 'mismatched', 0, 'V'), ('mismatched decision', 'mismatched_decision', 0, '')],
                72, y0 + 4)
        question = 'Is the pulse there? Decide at the end of each possible pulse.'
        prediction = ('Matched output at n = 32k+4: mean 5 V, std √5 V. With γ = 2.5 V: P_FA = Q(1.118) = 0.132, '
                      'P_D = 0.868. The unreversed filter peaks at only 1 V there: P_D = 0.251.')
        experiment = 'F4 on threshold: γ 2.5 → 5.2 V. Predict P_FA = 0.010 and P_D = 0.464 — one more point on the ROC.'
        sheet = (430, 320)

    frame_width = int(sheet[0] * 96 / 25.4) - 100
    # Sheet height: the lowest node (a Scope is 2·channels + 1 grid steps high) plus a margin.
    bottom = max(n['position'][1] + (2 * n['params']['channel_count'] + 1 if n.get('type') == 'Scope' else 5) for n in d.nodes)
    sheet = (sheet[0], math.ceil((bottom + 3) * 20 * 25.4 / 96 / 10) * 10)
    notes = (f'**{lab} — {title}**  \n'
             f'**{question}** Run **{seconds:g} s at {RATE} Hz**, then open the Scope.  \n'
             f'{prediction}  \n{experiment}  \n'
             f'[Open {lab} student lab](qrc:/s7studio/help/education/labs/{slug}/README.md)'
             f' · [MIT 6.011 lecture slides]({MIT.format(lecture)}) · [S7 viewer guide](qrc:/s7studio/help/docs/{page})')
    height = max(260, note_height(notes, 18, frame_width))
    return dict(id=ident, dt=H, description=f'Original S7 lesson {lab}; see its linked student guide.',
                document_kind='s7.diagram',
                studio_run=dict(runtime_seconds=seconds, clear_scope_traces=True),
                sheet=dict(orientation='landscape', width_mm=sheet[0], height_mm=sheet[1]),
                schema=dict(name=f'{lab} — {title}', dt=H, requires=requires, elements=d.elements, connections=d.connections),
                probes=[], diagram=dict(grid=dict(step=20, mm_per_step=5.291666666666667),
                                        nodes=d.nodes, wires=d.wires, text_frames=[dict(id='notes', position=[2, 1],
                                        params=dict(text=notes, text_format='markdown', width=frame_width,
                                                    height=height, font_size=18))]))


if __name__ == '__main__':
    for lab, (ident, *_) in LABS.items():
        diagram_path(ident + '.s7diagram').write_text(json.dumps(make(lab), indent=2) + '\n')
