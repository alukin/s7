#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: CC0-1.0
"""SP02, SP04, SP12 and SP13: beats, converter, wavelet/window and resonance.

Drawing helpers only; the graphs are explicit S7 blocks and no numerical
model lives here. Each lab's equations and oracle are in its guide and in
s7tests/education_signals_later_reference.hpp.
"""
import json
import math
from generate_foundations import diagram_path
from generate_linear_labs import note_height
from generate_physics_labs import Lab

MIT = {
    'SP02': ('MIT 8.03SC beats', 'https://ocw.mit.edu/courses/8-03sc-physics-iii-vibrations-and-waves-fall-2016/pages/part-i-mechanical-vibrations-and-waves/lecture-5/'),
    'SP04': ('MIT sampling and quantization', 'https://ocw.mit.edu/courses/6-003-signals-and-systems-fall-2011/resources/mit6_003f11_lec22/'),
    'SP12': ('MIT 18.327 wavelets', 'https://ocw.mit.edu/courses/18-327-wavelets-filter-banks-and-applications-spring-2003/'),
    'SP13': ('MIT frequency response', 'https://ocw.mit.edu/courses/6-003-signals-and-systems-fall-2011/resources/mit6_003f11_lec11/'),
}
S7_DOC = {
    'SP02': ('S7 signal sources', 'qrc:/s7studio/help/docs/SIGNAL_SOURCES.md'),
    'SP04': ('S7 signal sources', 'qrc:/s7studio/help/docs/SIGNAL_SOURCES.md'),
    'SP12': ('S7 time–frequency guide', 'qrc:/s7studio/help/examples/time_frequency/README.md'),
    'SP13': ('S7 frequency sweeps', 'qrc:/s7studio/help/docs/SIGNAL_SOURCES.md'),
}
# id: (file, slug, title, rate Hz, seconds)
LABS = {
    'SP02': ('sp02_beats_phase', 'SP02-beats-phase', 'Two close tones make a beat', 128, 2),
    'SP04': ('sp04_quantization_hold', 'SP04-quantization-hold', 'A converter: hold, then round', 4096, 1),
    'SP12': ('sp12_wavelet_stft', 'SP12-wavelet-stft', 'Short events: wavelet or window?', 256, 4),
    'SP13': ('sp13_chirp_resonance', 'SP13-chirp-resonance', 'Sweeping through a resonance', 256, 12),
}
FRAME_WIDTH = 1300


def make(lab):
    ident, slug, title, rate, seconds = LABS[lab]
    d = Lab()
    requires = None
    if lab == 'SP02':
        question = 'Where does the slow rhythm of two close tones come from?'
        prediction = ('Beat period 1/(12 − 10 Hz) = 0.5 s; nulls at 0.25, 0.75, 1.25, 1.75 s. '
                      'sum = 2·sin(2π·11t)·cos(2πt): the residual stays at rounding level.')
        experiment = ('F4 on tone_high: phase 0 → 1.5707963267948966. Nulls move 0.125 s earlier; the residual grows. '
                      'Then run at 21 Hz: the apparent beat becomes 1 Hz.')
    elif lab == 'SP04':
        question = 'How large are the hold error and the rounding error of a converter?'
        prediction = ('Clock 512 Hz: a new value every 8 samples. Δ = 0.125 V (4 bits), 0.0078 V (8 bits); '
                      '|error| ≤ Δ/2. SQNR = 10·log10(signal/error energy) ≈ 25.7 and 50.1 dB.')
        experiment = 'F4 on source: amplitude 0.99 → 1.2. The converter clips; the error exceeds Δ/2 and SQNR falls to 16–19 dB.'
    elif lab == 'SP12':
        question = 'Which analysis tells when the click happened?'
        prediction = ('Fourier window: 128 samples (0.5 s) at both frequencies. Wavelet: 247 samples at 8 Hz, 63 at 32 Hz. '
                      'Wavelet peaks lag the click by delay_samples (123, 31).')
        experiment = 'F4 on wavelet32: cycles 6 → 12. Predict 125 taps, valid from sample 124. Needs the s7spectral and s7wavelet plugins.'
        requires = [dict(plugin='s7spectral', version='1.0.0', elements=['FourierCoefficient']),
                    dict(plugin='s7wavelet', version='1.0.0', elements=['WaveletCoefficient'])]
    else:
        question = 'Does a slow sweep trace |H(f)|, and when does the resonance answer?'
        prediction = ('8 → 56 Hz in 12 s crosses 32 Hz at 6 s. Far from 32 Hz the envelope equals |H(f)| (0.118 at 20 Hz); '
                      'the peak, 0.99, arrives 2τ ≈ 0.16 s late.')
        experiment = 'F4 on chirp_cos and chirp_sin: sweep_time 12 → 0.75 s. Peak 0.77, then ringing: too fast to measure |H|.'

    notes = (f'**{lab} — {title}**  \n'
             f'**{question}** Run **{seconds:g} s at {rate:g} Hz**, then open the Scopes.  \n'
             f'{prediction}  \n{experiment}  \n'
             f'[Open {lab} student lab](qrc:/s7studio/help/education/labs/{slug}/README.md)'
             f' · [{MIT[lab][0]}]({MIT[lab][1]}) · [{S7_DOC[lab][0]}]({S7_DOC[lab][1]})')
    height = max(260, note_height(notes, 18, FRAME_WIDTH))
    y = 3 + math.ceil(height / 20)

    if lab == 'SP02':
        d.element('tone_low', 'AnalogOscillator', dict(amplitude=1, frequency_hz=10, phase=0), 3, y, 'Tone 10 Hz, 1 V')
        d.element('tone_high', 'AnalogOscillator', dict(amplitude=1, frequency_hz=12, phase=0), 3, y + 9, 'Tone 12 Hz, 1 V: edit phase')
        d.element('sum', 'Adder', dict(weights=[1, 1]), 22, y + 4, 'Sum of the tones')
        d.element('carrier', 'AnalogOscillator', dict(amplitude=1, frequency_hz=11, phase=0), 3, y + 20, 'Carrier: 11 Hz average')
        d.element('envelope', 'AnalogOscillator', dict(amplitude=2, frequency_hz=1, phase=math.pi / 2), 3, y + 29,
                  'Envelope 2·cos(2π·1 Hz·t)')
        d.element('product', 'Multiply', {}, 22, y + 24, 'Product form')
        d.element('residual', 'Adder', dict(weights=[1, -1]), 40, y + 14, 'Residual: sum − product')
        d.wire('tone_low', 'sum', 0); d.wire('tone_high', 'sum', 1)
        d.wire('carrier', 'product', 0); d.wire('envelope', 'product', 1)
        d.wire('sum', 'residual', 0); d.wire('product', 'residual', 1)
        d.scope([('10 Hz tone', 'tone_low', 0, 'V'), ('12 Hz tone', 'tone_high', 0, 'V')], 58, y, 'tones_scope', 'Two tones')
        d.scope([('sum', 'sum', 0, 'V'), ('product', 'product', 0, 'V'), ('envelope', 'envelope', 0, 'V'),
                 ('residual', 'residual', 0, 'V')], 58, y + 18, 'beat_scope', 'Sum, product and envelope')
    elif lab == 'SP04':
        d.element('source', 'AnalogOscillator', dict(amplitude=.99, frequency_hz=31, phase=.25), 3, y, 'Input: 0.99 V, 31 Hz')
        d.element('clock', 'PulseGenerator', dict(low=0, high=1, frequency_hz=512, duty=.5, phase=0), 3, y + 9,
                  'Converter clock 512 Hz')
        d.element('hold', 'SampleHold', dict(mode='rising_edge', threshold=.5, initial_value=0), 20, y + 4,
                  'Sample-and-hold')
        d.element('adc4', 'Quantizer', dict(bits=4, full_scale=1, characteristic='mid_rise'), 37, y, '4-bit quantizer, ±1 V')
        d.element('adc8', 'Quantizer', dict(bits=8, full_scale=1, characteristic='mid_rise'), 37, y + 9, '8-bit quantizer, ±1 V')
        d.element('error4', 'Adder', dict(weights=[1, -1]), 54, y, '4-bit error')
        d.element('error8', 'Adder', dict(weights=[1, -1]), 54, y + 9, '8-bit error')
        d.element('hold_error', 'Adder', dict(weights=[1, -1]), 37, y + 18, 'Hold error: held − input')
        d.element('signal_square', 'Multiply', {}, 20, y + 27, 'held²')
        d.element('signal_energy', 'Accumulator', dict(initial_value=0), 37, y + 27, 'Signal energy Σ held²')
        d.element('error4_square', 'Multiply', {}, 54, y + 27, 'error4²')
        d.element('error4_energy', 'Accumulator', dict(initial_value=0), 54, y + 36, 'Error energy, 4 bits')
        d.element('error8_square', 'Multiply', {}, 71, y + 27, 'error8²')
        d.element('error8_energy', 'Accumulator', dict(initial_value=0), 71, y + 36, 'Error energy, 8 bits')
        d.wire('source', 'hold', 0); d.wire('clock', 'hold', 1)
        d.wire('hold', 'adc4'); d.wire('hold', 'adc8')
        d.wire('adc4', 'error4', 0); d.wire('hold', 'error4', 1)
        d.wire('adc8', 'error8', 0); d.wire('hold', 'error8', 1)
        d.wire('hold', 'hold_error', 0); d.wire('source', 'hold_error', 1)
        d.wire('hold', 'signal_square', 0); d.wire('hold', 'signal_square', 1); d.wire('signal_square', 'signal_energy')
        d.wire('error4', 'error4_square', 0); d.wire('error4', 'error4_square', 1); d.wire('error4_square', 'error4_energy')
        d.wire('error8', 'error8_square', 0); d.wire('error8', 'error8_square', 1); d.wire('error8_square', 'error8_energy')
        d.scope([('input', 'source', 0, 'V'), ('held', 'hold', 0, 'V'), ('4-bit', 'adc4', 0, 'V'), ('8-bit', 'adc8', 0, 'V')],
                88, y, 'staircase_scope', 'Converter staircase (V)')
        d.scope([('4-bit error', 'error4', 0, 'V'), ('8-bit error', 'error8', 0, 'V'), ('hold error', 'hold_error', 0, 'V')],
                88, y + 14, 'error_scope', 'Converter errors (V)')
        d.scope([('signal', 'signal_energy', 0, 'V²'), ('4-bit error', 'error4_energy', 0, 'V²'),
                 ('8-bit error', 'error8_energy', 0, 'V²')], 88, y + 28, 'energy_scope', 'Running energy (V²)')
    elif lab == 'SP12':
        d.element('tone', 'AnalogOscillator', dict(amplitude=.1, frequency_hz=8, phase=0), 3, y, 'Tone 8 Hz, 0.1 V')
        d.element('gate', 'StepGenerator', dict(initial_value=1, final_value=0, start_time=1.5), 3, y + 9, 'Gate: off at 1.5 s')
        d.element('burst', 'Multiply', {}, 19, y + 4, 'Tone until 1.5 s')
        d.element('click', 'ImpulseGenerator', dict(area=1 / 64, start_time=2.5), 3, y + 18, 'Click: 4 V at 2.5 s')
        d.element('input', 'Adder', dict(weights=[1, 1]), 35, y + 9, 'Input = tone + click')
        d.wire('tone', 'burst', 0); d.wire('gate', 'burst', 1); d.wire('burst', 'input', 0); d.wire('click', 'input', 1)
        rows = [('wavelet8', 'WaveletCoefficient', dict(frequency_hz=8, cycles=6), 'Morlet 8 Hz, 6 cycles'),
                ('wavelet32', 'WaveletCoefficient', dict(frequency_hz=32, cycles=6), 'Morlet 32 Hz: edit cycles'),
                ('fourier8', 'FourierCoefficient', dict(frequency_hz=8, window_time=.5, hop_time=1 / 256), 'Fourier 8 Hz, 0.5 s window'),
                ('fourier32', 'FourierCoefficient', dict(frequency_hz=32, window_time=.5, hop_time=1 / 256), 'Fourier 32 Hz, 0.5 s window')]
        for i, (name, kind, params, label) in enumerate(rows):
            d.element(name, kind, params, 52, y + 9 * i, label)
            d.element(name + '_magnitude', 'ComplexToMagnitudePhase', {}, 69, y + 9 * i, '|' + name + '|')
            d.wire('input', name); d.wire(name, name + '_magnitude')
        d.scope([('input', 'input', 0, 'V')], 35, y + 22, 'input_scope', 'Input (V)')
        d.scope([('wavelet 8 Hz', 'wavelet8_magnitude', 0, 'V'), ('wavelet 32 Hz', 'wavelet32_magnitude', 0, 'V')],
                86, y, 'wavelet_scope', 'Wavelet magnitude')
        d.scope([('Fourier 8 Hz', 'fourier8_magnitude', 0, 'V'), ('Fourier 32 Hz', 'fourier32_magnitude', 0, 'V')],
                86, y + 14, 'fourier_scope', 'Fourier magnitude')
        d.scope([('valid 8 Hz', 'wavelet8', 1, '1'), ('valid 32 Hz', 'wavelet32', 1, '1')], 86, y + 28, 'support_scope',
                'Full support')
    else:
        for i, (name, phase, label) in enumerate([('chirp_cos', math.pi / 2, 'Sweep 8 → 56 Hz, cosine'),
                                                  ('chirp_sin', 0, 'Sweep 8 → 56 Hz, sine')]):
            row = y + 14 * i
            d.element(name, 'ChirpGenerator', dict(start_hz=8, end_hz=56, sweep_time=12, amplitude=1, phase=phase), 3, row, label)
            resonator = 'resonator_' + name.split('_')[1]
            square = 'square_' + name.split('_')[1]
            d.element(resonator, 'Biquad', dict(kind='bandpass', frequency_hz=32, q=8), 20, row, 'Band-pass 32 Hz, Q 8')
            d.element(square, 'Multiply', {}, 37, row, 'Square')
            d.wire(name, resonator); d.wire(resonator, square, 0); d.wire(resonator, square, 1)
        d.element('power', 'Adder', dict(weights=[1, 1]), 52, y + 7, 'Sum of squares')
        d.element('envelope', 'MathFunction', dict(function='sqrt'), 67, y + 7, 'Envelope √(cos² + sin²)')
        d.wire('square_cos', 'power', 0); d.wire('square_sin', 'power', 1); d.wire('power', 'envelope')
        d.scope([('sweep', 'chirp_cos', 0, 'V'), ('response', 'resonator_cos', 0, 'V')], 84, y, 'response_scope',
                'Sweep and response (V)')
        d.scope([('envelope', 'envelope', 0, 'V')], 84, y + 16, 'envelope_scope', 'Envelope versus time')

    xs = [n['position'][0] for n in d.nodes]
    ys = [n['position'][1] for n in d.nodes]
    width_mm = max(FRAME_WIDTH * 25.4 / 96 + 60, (max(xs) + 20) * 5.2917)
    height_mm = (max(ys) + 14) * 5.2917
    schema = dict(name=f'{lab} — {title}', dt=1 / rate, elements=d.elements, connections=d.connections)
    if requires:
        schema['requires'] = requires
    return dict(id=ident, dt=1 / rate, description=f'Original S7 lesson {lab}; see its linked student guide.',
                document_kind='s7.diagram',
                studio_run=dict(runtime_seconds=seconds, clear_scope_traces=True),
                sheet=dict(orientation='landscape', width_mm=round(width_mm), height_mm=round(height_mm)),
                schema=schema, probes=[],
                diagram=dict(grid=dict(step=20, mm_per_step=5.291666666666667), nodes=d.nodes, wires=d.wires,
                             text_frames=[dict(id='notes', position=[2, 1],
                                               params=dict(text=notes, text_format='markdown', width=FRAME_WIDTH,
                                                           height=height, font_size=18))]))


if __name__ == '__main__':
    for lab, (ident, *_) in LABS.items():
        diagram_path(ident + '.s7diagram').write_text(json.dumps(make(lab), indent=2) + '\n')
