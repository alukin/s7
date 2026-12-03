# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check recorded pulse timing, tentative octets and final DF17 verdicts in S7."""
import json
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile
import wave

LAB = Path(__file__).resolve().parent
RATE = 2_000_000
COUNT = 2000
PREAMBLE = "1010000101000000"
PUBLISHED = bytes.fromhex("8d780976990c83ad98041dc0fbd7")


def remainder(value):
    polynomial = 0x1fff409
    while value.bit_length() >= polynomial.bit_length():
        value ^= polynomial << (value.bit_length() - polynomial.bit_length())
    return value


def codeword(data):
    return data + remainder(int.from_bytes(data, "big") << 24).to_bytes(3, "big")


def fixture(other_long_format=False):
    test = codeword(bytes.fromhex("8d00000020000000000000"))
    bad = bytearray(test)
    bad[6] ^= 0x40
    short = bytes.fromhex("5d000000000001")
    assert remainder(int.from_bytes(PUBLISHED, "big")) == 0
    assert remainder(int.from_bytes(bad, "big")) != 0
    first = codeword(bytes([0x95]) + PUBLISHED[1:-3]) if other_long_format else PUBLISHED
    bursts = [(8, first), (248, test), (500, bad), (750, short), (884, test),
              (960, test), (1220, test), (1480, test), (1880, test)]
    chips = [0] * COUNT
    for start, data in bursts:
        preamble = PREAMBLE if start != 1220 else PREAMBLE.replace("101", "110", 1)
        payload = "".join(f"{byte:08b}" for byte in data)
        pattern = preamble + "".join("10" if bit == "1" else "01" for bit in payload)
        if start == 884:
            pattern = pattern[:32] + "11"  # Break the first pair after the first byte.
        for index, chip in enumerate(pattern[:COUNT-start], start):
            chips[index] = int(chip)
    rng = random.Random(2300)
    iq = []
    phasors = [(10000, 5000), (-5000, 10000), (-10000, -5000), (5000, -10000)]
    for n, chip in enumerate(chips):
        i, q = phasors[n % 4]
        iq.append((i * chip + rng.randint(-400, 400), q * chip + rng.randint(-400, 400)))
    valid = [1] * COUNT
    valid[1000] = 0
    return iq, valid, bursts


def write(path, rows, channels, rate=RATE):
    with wave.open(str(path), "wb") as f:
        f.setparams((channels, 2, rate, 0, "NONE", "not compressed"))
        f.writeframes(b"".join(struct.pack("<" + "h"*channels, *row) for row in rows))


def read(path, channels):
    with wave.open(str(path), "rb") as f:
        assert (f.getnchannels(), f.getsampwidth(), f.getframerate(), f.getnframes()) == (channels, 2, RATE, COUNT)
        return list(struct.iter_unpack("<" + "h"*channels, f.readframes(COUNT)))


def expected(bursts):
    events = [0] * COUNT
    octets = [-1] * COUNT
    for origin, frame in bursts:
        if origin == 1220:
            continue
        events[origin + 15] = 1
        for k, byte in enumerate(frame):
            n = origin + 31 + 16*k
            if n >= COUNT or (origin == 884 and k >= 1) or (origin == 960 and n >= 1000):
                break
            octets[n] = byte
        if origin == 884:
            events[origin + 33] = -1
        elif origin == 960:
            events[1000] = -4
        elif origin != 1880:
            verdict = -3 if frame[0] >> 3 != 17 else 2
            events[origin + 15 + 16*len(frame)] = -2 if origin == 500 else verdict
    return list(zip(events, octets))


def verify(command):
    doc = json.loads((LAB / "receive.s7diagram").read_text())
    schema = doc["schema"]
    assert doc["dt"] == 1/RATE and doc["studio_run"]["runtime_seconds"] == COUNT/RATE
    iq, valid, bursts = fixture()
    assert read(LAB / "capture.wav", 2) == iq
    assert read(LAB / "valid.wav", 1) == [(v,) for v in valid]
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        for profile in ("original", "other long format", "noise", "wrong rate"):
            iq, valid, bursts = fixture(other_long_format=profile == "other long format")
            rate = 1_000_000 if profile == "wrong rate" else RATE
            schema["dt"] = 1/rate
            schema["simulation"] = dict(sample_rate_hz=rate, frequency_hz=rate, periods=COUNT)
            for element in schema["elements"]:
                if element["type"] in ("WavSource", "WavSink"):
                    element["params"]["sample_rate_hz"] = rate
            rng = random.Random(2310)
            record = [(rng.randrange(-1000,1000), rng.randrange(-1000,1000)) for _ in iq] if profile == "noise" else iq
            write(work / "capture.wav", record, 2, rate)
            write(work / "valid.wav", [(v,) for v in valid], 1, rate)
            (work / "schema.json").write_text(json.dumps(schema))
            run = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                                 cwd=work, capture_output=True, text=True, timeout=45)
            if profile == "wrong rate":
                assert run.returncode and "Rate conflict" in run.stderr and "2000000 Hz" in run.stderr, run
                continue
            assert run.returncode == 0, run.stderr
            actual = read(work / "events.wav", 2)
            wanted = [(0, -1)] * COUNT if profile == "noise" else expected(bursts)
            for n, (a, b) in enumerate(zip(actual, wanted)):
                assert a == b, (profile, n, a, b)
            print(profile, [(n, e) for n, (e, _) in enumerate(actual) if e])


if __name__ == "__main__":
    verify(sys.argv[1:])
