# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify hard and soft clipping sample by sample, their harmonics and the aliases they fold back.

Usage:
  check_overdrive.py <s7runtime command...> [--duplex <s7audio_duplex_smoke command...>]
  check_overdrive.py --check-output output.wav <drive> [<bias> [<level>]]
"""
import cmath
import json
import math
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile
import wave

LAB = Path(__file__).resolve().parent
RATE = 48000
COUNT = 12000          # 0.25 s: 330 whole cycles of the tone, 4 Hz per DFT bin
TONE = 1320
AMPLITUDE = 16384      # PCM codes: half of full scale
FULL = 32768
HARMONICS = [k for k in range(1, 40) if k * TONE < RATE / 2]


def fixture():
    return [round(AMPLITUDE * math.sin(math.tau * TONE * n / RATE)) for n in range(COUNT)]


def multitone(seed):
    """Three tones on the 4 Hz grid with seeded frequencies, amplitudes and phases; peak below 0.6 FS."""
    rng = random.Random(seed)
    tones = [(4 * rng.randrange(20, 500), rng.uniform(.05, .2), rng.uniform(0, math.tau)) for _ in range(3)]
    return [round(FULL * sum(a * math.sin(math.tau * f * n / RATE + p) for f, a, p in tones)) for n in range(COUNT)]


def hard(u):
    return max(-1., min(1., u))


def expected_code(code, drive, bias, level, shape):
    """The diagram's arithmetic in double, then the output Convert: x32768, saturating at the PCM limits."""
    scaled = level * shape(drive * code / FULL + bias) * FULL
    return max(-FULL, min(FULL - 1, scaled))


def read(path, channels):
    with wave.open(str(path), "rb") as f:
        assert (f.getsampwidth(), f.getnchannels(), f.getframerate(), f.getnframes()) == (2, channels, RATE, COUNT)
        return list(struct.iter_unpack("<" + "h" * channels, f.readframes(COUNT)))


def coefficient(samples, hz):
    """One-sided complex amplitude at a DFT bin, in full-scale units."""
    return 2 / COUNT / FULL * sum(x * cmath.rect(1, -math.tau * hz * n / RATE) for n, x in enumerate(samples))


def fft(values):
    """Iterative radix-2 FFT (len(values) a power of two)."""
    data = list(values)
    size = len(data)
    j = 0
    for i in range(1, size):
        bit = size >> 1
        while j & bit:
            j ^= bit
            bit >>= 1
        j |= bit
        if i < j:
            data[i], data[j] = data[j], data[i]
    span = 2
    while span <= size:
        step = cmath.rect(1, -math.tau / span)
        for start in range(0, size, span):
            w = 1
            for k in range(span // 2):
                a, b = data[start + k], data[start + k + span // 2] * w
                data[start + k], data[start + k + span // 2] = a + b, a - b
                w *= step
        span *= 2
    return data


def series(waveform, points=1 << 15):
    """Complex amplitudes of harmonics 0..points/2-1 of the continuous periodic waveform f(theta).

    The midpoint rule over one period of the continuous tone (an FFT of 32,768 points
    per cycle), independent of the 48 kHz render, so the render's aliases are absent."""
    values = fft(waveform(math.tau * (m + .5) / points) for m in range(points))
    return [v * cmath.rect(1, -math.pi * k / points) * (2 if k else 1) / points for k, v in enumerate(values[:points // 2])]


def hard_clip_series(gain, k):
    """Closed-form sine amplitude of clamp(gain sin(theta), -1, 1) for odd k: a second, analytical oracle."""
    if gain <= 1:
        return gain if k == 1 else 0.
    edge = math.asin(1 / gain)
    if k == 1:
        inner = .5 * (edge - math.sin(2 * edge) / 2)
    else:
        inner = .5 * (math.sin((k - 1) * edge) / (k - 1) - math.sin((k + 1) * edge) / (k + 1))
    return 4 / math.pi * (gain * inner + math.cos(k * edge) / k)


def sampled(coefficients):
    """The 48 kHz spectrum of the continuous waveform: harmonic k at k*TONE folds to its
    distance from the nearest multiple of RATE (conjugated when it folds from above).
    Above harmonic 399 some fold onto harmonic bins: 1320 Hz and 48 kHz share 120 Hz."""
    bins = {}
    for k, c in enumerate(coefficients[1:], 1):
        rest = k * TONE % RATE
        if rest > RATE / 2:
            rest, c = RATE - rest, c.conjugate()
        bins[rest] = bins.get(rest, 0) + c
    return bins


def spectrum(samples):
    """DC, harmonic amplitudes and the power left in every other bin (Parseval), in full-scale units."""
    dc = sum(samples) / COUNT / FULL
    power = sum(x * x for x in samples) / COUNT / FULL**2
    harmonic = {k: coefficient(samples, k * TONE) for k in HARMONICS}
    rest = power - dc * dc - sum(abs(c)**2 / 2 for c in harmonic.values())
    return dc, harmonic, rest


def db(value, reference):
    return 20 * math.log10(max(abs(value), 1e-12) / abs(reference))


def check_output(path, samples, drive, bias=0., level=.5, tone=True):
    pairs = read(path, 2)
    shapes = (hard, math.tanh)
    for n, pair in enumerate(pairs):
        for channel, shape in enumerate(shapes):
            target = expected_code(samples[n], drive, bias, level, shape)
            assert abs(pair[channel] - target) <= .50001, (n, channel, pair[channel], target)
    if not tone:
        return pairs
    gain = drive * AMPLITUDE / FULL
    report = []
    for channel, (name, shape) in enumerate(zip(("hard", "soft"), shapes)):
        def waveform(theta, shape=shape):
            return max(-1., min((FULL - 1) / FULL, level * shape(gain * math.sin(theta) + bias)))
        dc, harmonic, rest = spectrum([pair[channel] for pair in pairs])
        fundamental = harmonic[1]
        continuous = series(waveform)
        bins = sampled(continuous)
        # The harmonic bins hold the continuous waveform's harmonics plus what folds
        # onto them from above harmonic 399; every other bin holds only aliases.
        assert abs(dc - continuous[0].real) < 2e-5, (name, dc)
        for k, c in harmonic.items():
            assert abs(c - bins[k * TONE]) < 2e-5, (name, k, c, bins[k * TONE])
        if name == "hard" and not bias and level < 1 and gain <= 2:
            for k in (1, 3, 5, 7):  # the closed form has no aliases; above 399 they stay below 1e-5 here
                assert abs(abs(harmonic[k]) - level * abs(hard_clip_series(gain, k))) < 2e-5, (k, harmonic[k])
        if not bias:
            assert all(abs(harmonic[k]) < 2e-5 for k in HARMONICS if k % 2 == 0), name
        harmonic_bins = {k * TONE for k in HARMONICS}
        aliases = {f: c for f, c in bins.items() if f not in harmonic_bins and f}
        predicted = sum(abs(c)**2 / 2 for c in aliases.values())
        ratio = 10 * math.log10(max(rest, 1e-20) / (abs(fundamental)**2 / 2))
        expected = 10 * math.log10(max(predicted, 1e-20) / (abs(fundamental)**2 / 2))
        if expected > -75:
            assert abs(ratio - expected) < .1, (name, ratio, expected)
            strongest = max((f for f in aliases if f < TONE), key=lambda f: abs(aliases[f]))
            measured = coefficient([pair[channel] for pair in pairs], strongest)
            assert abs(measured - aliases[strongest]) < 3e-5, (name, strongest, measured)
            alias_text = f"aliases {ratio:.1f} dB (predicted {expected:.1f}), {strongest} Hz at {db(measured, fundamental):.1f} dB"
        else:
            assert ratio < -75, (name, ratio)
            alias_text = f"aliases {ratio:.1f} dB, below the PCM floor (predicted {expected:.1f})"
        report.append(f"{name}: fundamental {abs(fundamental):.4f} FS, DC {dc:+.4f}, H2 {db(harmonic[2], fundamental):.1f}, "
                      f"H3 {db(harmonic[3], fundamental):.1f}, H5 {db(harmonic[5], fundamental):.1f} dB; {alias_text}")
    clipped = sum(1 for pair in pairs for code in pair if code in (-FULL, FULL - 1))
    print(f"drive {drive:g}, bias {bias:g}, level {level:g}: " + "; ".join(report) + f"; {clipped} PCM-limit samples")
    return pairs


def main(command):
    duplex = []
    if "--duplex" in command:
        pos = command.index("--duplex")
        command, duplex = command[:pos], command[pos + 1:]
        sys.path.insert(0, str(LAB.parent))
        from duplex_reference import compare_duplex
    samples = fixture()
    assert read(LAB / "input.wav", 1) == [(v,) for v in samples]
    doc = json.loads((LAB / "overdrive.s7diagram").read_text())
    assert doc["dt"] == 1 / RATE and doc["studio_run"]["runtime_seconds"] == COUNT / RATE
    schema = doc["schema"]
    schema["simulation"] = dict(sample_rate_hz=RATE, frequency_hz=RATE, periods=COUNT)
    params = {e["id"]: e["params"] for e in schema["elements"]}
    assert (params["drive"]["factor"], params["bias"]["value"], params["level"]["value"]) == (4, 0, .5)
    assert (params["hard"]["lower_limit"], params["hard"]["upper_limit"], params["soft"]["function"]) == (-1, 1, "tanh")
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)

        def run(drive, bias, level, overflow="saturate", source=None):
            params["drive"]["factor"], params["bias"]["value"], params["level"]["value"] = drive, bias, level
            for dac in ("hard_dac", "soft_dac"):
                params[dac]["overflow"] = overflow
            with wave.open(str(work / "input.wav"), "wb") as f:
                f.setnchannels(1), f.setsampwidth(2), f.setframerate(RATE)
                f.writeframes(b"".join(struct.pack("<h", v) for v in (source or samples)))
            (work / "schema.json").write_text(json.dumps(schema))
            return subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                                  cwd=work, capture_output=True, text=True, timeout=45)

        for name, drive, bias, level in [("saved", 4, 0, .5), ("clean", 1, 0, .5), ("heavy", 16, 0, .5),
                                         ("asymmetric", 4, .25, .5), ("too loud", 4, 0, 1.5)]:
            result = run(drive, bias, level)
            assert result.returncode == 0, (name, result.stderr)
            pairs = check_output(work / "output.wav", samples, drive, bias, level)
            if name == "clean":
                # Below the clipping threshold the hard clip is a plain gain: half of each input code.
                assert [left for left, _ in pairs] == [round(v / 2) for v in samples]
            if name == "too loud":
                assert sum(1 for pair in pairs for code in pair if code in (-FULL, FULL - 1)) > COUNT
            if duplex and name in ("saved", "asymmetric"):
                compare_duplex(work, doc, samples, pairs, duplex, RATE)
        # An out-of-range sample at the converter is a fault when the diagram asks for one.
        result = run(4, 0, 1.5, overflow="fault")
        assert result.returncode and "out of range" in result.stderr, result
        # Any input, not only one tone: the waveshaper is memoryless, so every sample of
        # a seeded multi-tone input follows the same formula.
        for seed in (1, 2, 3):
            source = multitone(seed)
            assert run(4, 0, .5, source=source).returncode == 0
            check_output(work / "output.wav", source, 4, 0, .5, tone=False)
        print("multi-tone inputs (seeds 1-3): every sample matched; the converter fault was reported")


if __name__ == "__main__":
    if sys.argv[1:2] == ["--check-output"]:
        values = [float(v) for v in sys.argv[3:6]]
        check_output(Path(sys.argv[2]), fixture(), *values)
    elif len(sys.argv) < 2 or sys.argv[1] in ("-h", "--help"):
        print(__doc__.strip())
    else:
        main(sys.argv[1:])
