# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise recorded complex input and the host's receive-only binding."""
import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def verify(command, lab, work, provider=None):
    graph = lab/"receive.s7diagram"
    original = graph.read_bytes()
    fixture = lab/"received.json"
    retained = work/"retained.json"
    output = work/"received.dat"

    def run(*options, mode="--run", model=graph, failure=None):
        args = [*command, mode, str(model), *map(str, options)]
        result = subprocess.run(args, cwd=work, capture_output=True, text=True, timeout=45)
        if failure:
            assert result.returncode and failure in result.stdout+result.stderr, result
        else:
            assert result.returncode == 0, result
        return result.stdout

    def check_samples(samples):
        # Compute the entire complex FIR independently of the graph and file encoding.
        previous = 0j
        expected = []
        for n, value in enumerate(samples):
            y = value - previous/2
            expected.append((n, y.real, y.imag))
            previous = value
        data = [line.split() for line in output.read_text().splitlines() if not line.startswith("#")]
        assert [(int(n), float(i), float(q)) for n, i, q in data] == expected

    if provider:
        log = run("--iq-input", "sdk-test", "br-s-iq", "--provider-library", provider,
                  "--record-iq", retained, "--frames", 11)
        assert "backend=sdk-test" in log and "playback_frames=0" in log
        samples = [complex((n%8)/8, -(n%4)/4) for n in range(11)]
        check_samples(samples)
        initial = output.read_bytes()
        r = json.loads(retained.read_bytes())
        assert r["component_order"] == "IQ" and r["amplitude"] == "signed code divided by 2048"
        assert r["native_format"] == "fixture CI12" and r["source_backend"] == "sdk-test"
        assert r["requested_options"]["frequency_hz"] == "100000000"
        assert r["readbacks"]["channel.0.frequency_hz"] == "99999999"
        assert [c["first_frame"] for c in r["chunks"]] == [0, 3, 6, 9]
        assert all(c["timestamp"]["domain"] == "sdk-test-clock" for c in r["chunks"])
        output.unlink()
        log = run("--replay-iq", retained, "--frames", 11)
        assert "channel.0.sample_rate_hz=2400000.5" in log
        assert output.read_bytes() == initial and graph.read_bytes() == original
        return

    signed = [(2047,-2048),(3,11),(-731,146),(-129,-117),(0,0),(0,1),(-1,0),
              (512,-317),(1201,145),(20,-487),(121,837)]
    samples = [complex(i, q)/2048 for i, q in signed]
    record = json.loads(fixture.read_bytes())
    run("--iq-input", "soapy", "driver=unavailable", mode="--check")
    run("--frames", 1, failure="hardware backend unavailable: unbound")
    run("--replay-iq", fixture, mode="--check")
    assert not output.exists()
    log = run("--replay-iq", fixture, "--record-iq", retained, "--frames", 11)
    check_samples(samples)
    assert "recorded_clock=unknown" in log and "channel.0.frequency_hz=99999998" in log
    actual = json.loads(retained.read_bytes())
    assert {k:v for k,v in actual.items() if k != "chunks"} == {k:v for k,v in record.items() if k != "chunks"}
    assert [c["first_frame"] for c in actual["chunks"]] == [0, 2, 6, 9]
    assert [c["timestamp"] for c in actual["chunks"]] == [None, record["chunks"][1]["timestamp"], None, None]
    assert [v for c in actual["chunks"] for v in c["samples"]] == [v for z in samples for v in (z.real,z.imag)]
    run("--replay-iq", retained, "--frames", 7)
    check_samples(samples[:7])
    run("--replay-iq", retained, "--frames", 12, failure="end of segment")
    run("--replay-iq", "missing", "--frames", 1, failure="cannot open capture recording")
    run("--replay-iq", fixture, "--record-audio", "unused", "--frames", 1, failure="cannot mix audio and I/Q")
    bad = work/"bad.json"
    for key, value, error in [("component_order", "QI", "IQ component order"),
                              ("requested_options", {**record["requested_options"], "frequency_hz":"0"}, "settings mismatch"),
                              ("channels", ["1"], "channel layout mismatch")]:
        bad.write_text(json.dumps({**record, key:value}))
        run("--replay-iq", bad, mode="--check", failure=error)
    gap = copy.deepcopy(record)
    gap["chunks"] = gap["chunks"][:1]
    gap["chunks"][0].update(status="continuity lost", native_error=23)
    bad.write_text(json.dumps(gap))
    log = run("--replay-iq", bad, "--frames", 11, failure="continuity lost")
    assert "graph_frames=2 transferred_frames=2 playback_frames=0" in log and "native_error=23" in log
    check_samples(samples[:2])
    gap["chunks"][0]["samples"].pop()
    bad.write_text(json.dumps(gap))
    run("--replay-iq", bad, mode="--check", failure="interleaved frames")
    # Select the second receiver channel. Each frame now contains I0,Q0,I1,Q1.
    model = json.loads(original)
    model["schema"]["elements"][0]["params"]["channels"] = ["0", "1"]
    for wire in model["schema"]["connections"]:
        if wire["from_element"] == "capture":
            wire["from_port"] = 1
    two_channel_graph = work/"two-channel.json"
    two_channel_graph.write_text(json.dumps(model["schema"]))
    channels = copy.deepcopy(record)
    channels["channels"] = ["0", "1"]
    for chunk in channels["chunks"]:
        values = chunk["samples"]
        chunk["samples"] = [v for i,q in zip(values[::2], values[1::2]) for v in (i,q,-q,i)]
    bad.write_text(json.dumps(channels))
    run("--replay-iq", bad, "--frames", 11, model=two_channel_graph)
    check_samples([1j*z for z in samples])

    model = json.loads(original)
    sink = copy.deepcopy(model["schema"]["elements"][0])
    sink.update(type="SdrSink", id="output-radio")
    model["schema"]["elements"].append(sink)
    model["schema"]["connections"].append(dict(from_element="capture", from_port=0, to_element=sink["id"], to_port=0))
    bad.write_text(json.dumps(model))
    run("--replay-iq", fixture, "--frames", 1, model=bad, failure="single C32 capture boundary")
    assert graph.read_bytes() == original


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        if sys.argv[2:3] == ["--sdk-provider"]:
            verify(sys.argv[4:], Path(sys.argv[1]), Path(tmp), Path(sys.argv[3]))
        else:
            verify(sys.argv[2:], Path(sys.argv[1]), Path(tmp))
