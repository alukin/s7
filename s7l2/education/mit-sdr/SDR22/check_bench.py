# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare aligned finite TX/RX records and an independently measured cable budget."""
import argparse
import cmath
import hashlib
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import wave

LAB = Path(__file__).resolve().parent
RATE = 48000
COUNT = 1536
PILOT = 512


def samples(path, start=0):
    with wave.open(str(path), "rb") as stream:
        if (stream.getframerate(), stream.getnchannels(), stream.getsampwidth()) != (RATE, 2, 2):
            raise ValueError("expected stereo PCM16 at 48000 Hz")
        if start < 0 or start + COUNT > stream.getnframes():
            raise ValueError("aligned burst extends outside the recording")
        stream.setpos(start)
        data = stream.readframes(COUNT)
        if len(data) != 4 * COUNT:
            raise ValueError("truncated I/Q burst")
        return [complex(i, q) for i, q in struct.iter_unpack("<hh", data)]


def measure(tx, rx):
    if any(v in (-32768, 32767) for z in rx for v in (z.real, z.imag)):
        raise ValueError("receiver reached a PCM rail")
    # Strip the known tone and estimate the carrier slope from adjacent pilot pairs.
    pilot = [y / x for x, y in zip(tx[PILOT:], rx[PILOT:])]
    correlation = sum(b * a.conjugate() for a, b in zip(pilot, pilot[1:]))
    if not abs(correlation):
        raise ValueError("missing carrier pilot")
    slope = cmath.phase(correlation)
    baseband = [y * cmath.rect(1, -slope * n) for n, y in enumerate(rx)]
    gain = sum(y / x for x, y in zip(tx[PILOT:], baseband[PILOT:])) / (COUNT - PILOT)
    if not abs(gain):
        raise ValueError("pilot fit has zero gain")
    signal = sum(abs(x)**2 for x in tx[:PILOT])
    error = sum(abs(y / gain - x)**2 for x, y in zip(tx[:PILOT], baseband[:PILOT]))
    return {"cfo_hz": slope * RATE / math.tau, "sample_gain_db": 20 * math.log10(abs(gain)),
            "rms_evm": math.sqrt(error / signal),
            "rx_pilot_dbfs": 10 * math.log10(sum(abs(y / 32768)**2 for y in rx[PILOT:]) / (COUNT-PILOT))}


def number(record, key):
    value = record.get(key)
    if type(value) not in (int, float) or not math.isfinite(value):
        raise ValueError(f"invalid or missing {key}")
    return value


def headroom(record):
    loss = number(record, "path_loss_db")
    uncertainty = number(record, "combined_uncertainty_db")
    peak = number(record, "tx_peak_upper_dbm")
    limit = number(record, "receiver_limit_dbm")
    if loss < 0 or uncertainty < 0:
        raise ValueError("negative path loss or uncertainty")
    margin = limit - (peak - loss + uncertainty)
    if margin <= 0:
        raise ValueError("insufficient attenuation at the receiver input")
    return margin


def cable_budget(record):
    headroom(record)
    tx = number(record, "tx_pilot_dbm")
    rx = number(record, "rx_pilot_dbm")
    if tx > record["tx_peak_upper_dbm"] or rx >= record["receiver_limit_dbm"]:
        raise ValueError("measured levels exceed the stated bounds")
    residual = rx - (tx - record["path_loss_db"])
    uncertainty = record["combined_uncertainty_db"]
    if abs(residual) > uncertainty:
        raise ValueError("measured pilot levels disagree with the characterized path")
    return residual


def check_output(path, shift):
    tx = samples(LAB / "tx.wav")
    rx = samples(path)
    for n, (x, y) in enumerate(zip(tx, rx)):
        ideal = x * cmath.rect(.25, math.tau * shift * n / RATE)
        assert abs(y - ideal) <= .71, (n, y, ideal)
    result = measure(tx, rx)
    assert abs(result["cfo_hz"] - shift) < .01, result
    assert abs(result["sample_gain_db"] - 20 * math.log10(.25)) < .01, result
    assert abs(result["rx_pilot_dbfs"] - 20 * math.log10(.0625)) < .01, result
    assert result["rms_evm"] < .001, result
    print(json.dumps(result))


def require_rejection(operation, expected):
    try:
        operation()
    except ValueError as error:
        assert expected in str(error), error
    else:
        raise AssertionError(f"expected rejection: {expected}")


def compare_cable(capture, start, record):
    residual = cable_budget(record)
    result = measure(samples(LAB / "tx.wav"), samples(capture, start))
    digest = hashlib.sha256()
    with capture.open("rb") as source:
        for chunk in iter(lambda: source.read(1048576), b""):
            digest.update(chunk)
    return dict(result, pilot_budget_residual_db=residual, start=start,
                capture_sha256=digest.hexdigest())


def regress(command):
    assert hashlib.sha256((LAB / "tx.wav").read_bytes()).hexdigest() == (
        "6759ca3cb5554f1a5a7da121f13069170b6a679100e5e4510e6fd672ed8bfb91")
    # Numeric examples exercise the comparison only. They are not bench settings.
    record = dict(path_loss_db=40, combined_uncertainty_db=1, tx_peak_upper_dbm=0,
                  receiver_limit_dbm=-20, tx_pilot_dbm=-5, rx_pilot_dbm=-45.5)
    doc = json.loads((LAB / "bench.s7diagram").read_text())
    schema = doc["schema"]
    assert doc["studio_run"]["runtime_seconds"] == COUNT / RATE and doc["dt"] == 1 / RATE
    elements = {e["id"]: e["params"] for e in schema["elements"]}
    assert elements["lo"]["shift_hz"] == 750 and elements["unit"]["value"] == [.25, 0]
    schema["simulation"] = {"sample_rate_hz": RATE, "frequency_hz": RATE, "periods": COUNT}
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        shutil.copy(LAB / "tx.wav", work)
        for shift, gain in ((750, .25), (-1500, .25), (750, 5), (750, 0)):
            elements["lo"]["shift_hz"] = shift
            elements["unit"]["value"] = [gain, 0]
            (work / "schema.json").write_text(json.dumps(schema))
            subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                           cwd=work, check=True, timeout=45)
            if gain == .25:
                output = work / "output.wav"
                check_output(output, shift)
                prefixed = work / "aligned.wav"
                with wave.open(str(output), "rb") as source, wave.open(str(prefixed), "wb") as dest:
                    dest.setparams(source.getparams())
                    dest.writeframes(b"\0" * 28 + source.readframes(COUNT))
                result = compare_cable(prefixed, 7, record)
                assert abs(result["cfo_hz"] - shift) < .01 and result["rms_evm"] < .001
                require_rejection(lambda: samples(prefixed, 8), "outside")
            else:
                rx = samples(work / "output.wav")
                require_rejection(lambda: measure(samples(LAB / "tx.wav"), rx),
                                  "PCM rail" if gain else "missing carrier")
    assert cable_budget(record) == -.5
    require_rejection(lambda: cable_budget(dict(record, path_loss_db=20)), "insufficient attenuation")
    require_rejection(lambda: cable_budget(dict(record, rx_pilot_dbm=-41)), "disagree")
    require_rejection(lambda: cable_budget(dict(record, path_loss_db=float("nan"))), "invalid")


if __name__ == "__main__":
    if sys.argv[1:2] == ["--check-output"]:
        check_output(Path(sys.argv[2]), int(sys.argv[3]))
    elif sys.argv[1:2] == ["--check-budget"]:
        print(json.dumps({"headroom_db": headroom(json.loads(Path(sys.argv[2]).read_text()))}))
    elif sys.argv[1:2] == ["--compare-cable"]:
        parser = argparse.ArgumentParser(description=__doc__)
        parser.add_argument("--compare-cable", type=Path, required=True, metavar="RX_WAV")
        parser.add_argument("--calibration", type=Path, required=True)
        parser.add_argument("--start", type=int, required=True, help="independently aligned burst start sample")
        args = parser.parse_args()
        print(json.dumps(compare_cable(args.compare_cable, args.start, json.loads(args.calibration.read_text()))))
    else:
        regress(sys.argv[1:])
