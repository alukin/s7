# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the installed host entry point without resolving a physical provider."""
import copy
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time


def verify(command, lab, work):
    graph = lab / "capture.s7diagram"
    source = lab / "stereo.json"
    model = json.loads(graph.read_text())
    original = graph.read_bytes()
    record = json.loads(source.read_bytes())
    # Explicit vectors distinguish channel order, signed values and the nonzero delay initial state.
    left = [.5, -.5, 0, -.125, .75, -.625, .25, 1, -1, .375, .125]
    right = [-.25, .125, 1, -1, 0, .5, -.75, .25, .5, -.5, .75]
    expected = [(left[n-1] if n else .25)-.5*r for n, r in enumerate(right)]

    def run(*args, error=None):
        p = subprocess.run([*command, *map(str, args)], cwd=work, text=True, capture_output=True, timeout=20)
        if error:
            assert p.returncode != 0 and error in p.stdout+p.stderr, (args, p)
        else:
            assert p.returncode == 0, (args, p.stderr)
        return p.stdout

    def output(count):
        rows = [line.split() for line in (work/"processed.dat").read_text().splitlines() if not line.startswith("#")]
        assert [(int(n), float(v)) for n, v in rows] == list(enumerate(expected[:count]))

    run("--check", graph)
    studio_model = copy.deepcopy(model)
    studio_model["schema"].pop("dt", None)
    studio_model["schema"]["elements"].append(
        dict(id="independent", type="Constant", params=dict(value=1.0)))
    studio_graph = work / "studio-model-step.s7diagram"
    studio_graph.write_text(json.dumps(studio_model))
    run("--check", studio_graph)
    studio_model["schema"]["elements"].pop()
    studio_model["dt"] = 1 / 44100
    studio_graph.write_text(json.dumps(studio_model))
    run("--check", studio_graph, error="Set the model step rate to 48000")
    run("--check", graph, "--audio-input", "portaudio", "br-a-offline-selector")
    run("--run", graph, "--frames", 11, error="hardware backend unavailable: unbound")
    run("--run", graph, "--frames", 11, "--audio-input", "portaudio", "unused", "--replay-audio", source,
        error="select distinct capture modes")
    run("--check", graph, "--replay-audio", source)
    assert not (work/"processed.dat").exists()
    log = run("--run", graph, "--frames", 11, "--replay-audio", source)
    assert "operation=capture calls=3 timeouts=0 " in log
    output(11)

    # Split the timestamped fixture chunk with a smaller read than the live profile uses.
    small_model = copy.deepcopy(model)
    small_model["schema"]["elements"][0]["params"].update(block_frames=4, queue_frames=16)
    small_graph = work/"small-block.s7diagram"
    small_graph.write_text(json.dumps(small_model))
    rec = work/"rec.json"
    log = run("--run", small_graph, "--frames", 11, "--replay-audio", source, "--record-audio", rec)
    assert "backend=audio-replay" in log and "recorded_segment=3 recorded_clock=synthetic-clock" in log
    assert "status=ok graph_frames=11 transferred_frames=11 playback_frames=0" in log
    assert "operation=capture calls=4 timeouts=0 " in log
    assert "operation=playback calls=0 timeouts=0 late_returns=0 max_lateness_ns=0" in log
    assert "operation=drain calls=0 timeouts=0 late_returns=0 max_lateness_ns=0" in log
    output(11)
    produced = json.loads(rec.read_text())
    assert {k: v for k, v in produced.items() if k != "chunks"} == {k: v for k, v in record.items() if k != "chunks"}
    chunks = produced["chunks"]
    assert [c["first_frame"] for c in chunks] == [0, 2, 6, 9]
    assert [c["timestamp"] for c in chunks] == [None, record["chunks"][1]["timestamp"], None, None]
    assert all(c["status"] == "ok" and c["native_error"] == 0 for c in chunks)
    assert [s for c in chunks for s in c["samples"]] == [v for pair in zip(left, right) for v in pair]
    for count in (5, 11):
        run("--run", graph, "--replay-audio", rec, "--frames", count)
        output(count)
    run("--run", graph, "--frames", 12, "--replay-audio", rec, error="end of segment")
    output(11)
    run("--run", graph, "--frames", 11, "--replay-audio", "absent", error="cannot open capture recording")
    run("--run", graph, "--frames", 11, "--replay-audio", source, "--record-audio", rec, error="new recording path")
    run("--run", graph, "--frames", 11, "--replay-audio", source, "--provider-library", "unavailable",
        error="excludes device discovery and provider modules")
    run("--devices", "portaudio", "--replay-audio", source, error="excludes device discovery")

    bad = work/"bad.json"
    for key, value, message in [("frame_rate", [44100, 1], "rate mismatch"),
                                ("channels", ["1", "0"], "channel layout mismatch"),
                                ("sample_type", "F64", "unsupported capture recording format")]:
        bad.write_text(json.dumps({**record, key: value}))
        run("--check", graph, "--replay-audio", bad, error=message)
    for key, value, message in [("first_frame", 3, "frame position mismatch"), ("samples", [0], "interleaved frames"),
                                ("status", "source overflow", "data after terminal chunk")]:
        invalid = copy.deepcopy(record)
        invalid["chunks"][1][key] = value
        bad.write_text(json.dumps(invalid))
        run("--check", graph, "--replay-audio", bad, error=message)
    for status in ("source overflow", "continuity lost", "disconnected", "cancelled", "timeout"):
        failed = copy.deepcopy(record)
        failed["clock_domain"] = ""
        failed["chunks"] = failed["chunks"][:1]
        failed["chunks"][0].update(status=status, native_error=17)
        bad.write_text(json.dumps(failed))
        archive = work/"failed.json"
        log = run("--run", graph, "--frames", 11, "--replay-audio", bad, "--record-audio", archive,
                  error=f"status={status} graph_frames=2 transferred_frames=2 playback_frames=0")
        assert "recorded_clock=unknown" in log and "native_error=17" in log
        assert f"operation=capture calls=1 timeouts={int(status == 'timeout')} " in log
        output(2)
        assert json.loads(archive.read_text()) == failed
        archive.unlink()

    # Even a valid duplex model cannot resolve a playback endpoint in replay mode.
    endpoints = model["schema"]["elements"]
    sink = copy.deepcopy(endpoints[0])
    sink.update(id="physical-output", type="AudioSink")
    endpoints.append(sink)
    for port in (0, 1):
        model["schema"]["connections"].append(dict(from_element="capture", from_port=port,
                                                    to_element="physical-output", to_port=port))
    bad.write_text(json.dumps(model))
    run("--run", bad, "--frames", 11, "--replay-audio", rec, error="single F32 capture boundary")
    assert graph.read_bytes() == original


def sdk_roundtrip(command, lab, provider, work):
    graph = lab / "capture.s7diagram"
    original = graph.read_bytes()
    def run(*options):
        result = subprocess.run([*command, "--run", str(graph), "--frames", "11", *options],
                                cwd=work, capture_output=True, text=True, timeout=20)
        assert result.returncode == 0, result.stderr
    run("--audio-input", "sdk-test", "br-a-stereo", "--provider-library", str(provider), "--record-audio", "captured.json")
    file = work/"processed.dat"
    initial = file.read_bytes()
    rows = [line.split() for line in file.read_text().splitlines() if not line.startswith("#")]
    expected = [(.25 if n == 0 else ((n-1)%8)/8) + (n%4)/8 for n in range(11)]
    assert [(int(n), float(v)) for n, v in rows] == list(enumerate(expected))
    capture = json.loads((work/"captured.json").read_text())
    assert (capture["source_backend"], capture["source_device"], capture["stream_id"]) == ("sdk-test", "br-a-stereo", "sdk-session")
    assert [c["first_frame"] for c in capture["chunks"]] == [0, 3, 6, 9]
    for c in capture["chunks"]:
        assert c["timestamp"] == dict(nanoseconds=c["first_frame"]*1000, domain="sdk-test-clock", origin="fixture arrival")
    file.unlink()
    run("--replay-audio", "captured.json")
    assert file.read_bytes() == initial and graph.read_bytes() == original
    env = {**os.environ, "S7_HARDWARE_PROVIDER_PATH": str(work / "unused-fallback-provider")}
    listing = subprocess.run([*command, "--devices", "sdk-test", "--provider-library", str(provider)],
                             cwd=work, env=env, capture_output=True, text=True, timeout=20)
    assert listing.returncode == 0 and listing.stdout == \
        "sdk-test\tbr-a-stereo\tHeadset (@bthhfenum.sys,#2;%1 Hands-Free%0  ;(RZ) x)\tfixture\n", listing


def sdk_hosted_runtime(command, lab, provider, plugin_dir, work):
    schema = json.loads((lab / "capture.s7diagram").read_text())["schema"]
    capture = next(element for element in schema["elements"] if element["id"] == "capture")
    capture["params"].update(backend="sdk-test", device="br-a-stereo")
    schema["simulation"] = dict(sample_rate_hz=48000, periods=11, frequency_hz=48000)
    path = work / "hosted.json"
    path.write_text(json.dumps(schema))
    output = work / "processed.dat"
    expected = [(.25 if n == 0 else ((n-1)%8)/8) + (n%4)/8 for n in range(11)]
    for from_environment in (False, True):
        env = os.environ.copy()
        env.pop("S7_HARDWARE_PROVIDER_PATH", None)
        args = [*command, "--schema", str(path), "--state-dir", str(work / "state"),
                "--plugin-dir", str(plugin_dir)]
        if from_environment:
            env["S7_HARDWARE_PROVIDER_PATH"] = str(provider)
        else:
            env["S7_HARDWARE_PROVIDER_PATH"] = str(work / "unused-fallback-provider")
            args += ["--provider-library", str(provider), "--serve-seconds", "1"]
        result = subprocess.run(args, cwd=work, env=env, capture_output=True, text=True, timeout=20)
        assert result.returncode == 0 and "runtime.executed_steps=11" in result.stdout, result
        if not from_environment:
            assert "device session ended; waiting for deployment" in result.stdout, result
            assert "runtime.execution.error=" not in result.stderr, result
        rows = [line.split() for line in output.read_text().splitlines() if not line.startswith("#")]
        assert [(int(n), float(v)) for n, v in rows] == list(enumerate(expected))
        output.unlink()

    if len(command) == 1 and os.name == "posix":
        capture["params"]["device"] = "br-a-slow-start"
        path.write_text(json.dumps(schema))
        args = [*command, "--schema", str(path), "--state-dir", str(work / "state"),
                "--plugin-dir", str(plugin_dir), "--provider-library", str(provider), "--start-net"]
        with subprocess.Popen(args, cwd=work, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as process:
            try:
                for line in process.stdout:
                    if "Network Services Ready" in line:
                        break
                else:
                    raise AssertionError("The node exited before startup")
                time.sleep(0.1)
                process.send_signal(signal.SIGINT)
                log, _ = process.communicate(timeout=5)
                assert process.returncode == 0 and "runtime.executed_steps=0" in log, log
            finally:
                if process.poll() is None:
                    process.kill()


def start_cancellation(command, lab, provider, work):
    """A start honouring its deadline times out or is cancelled. One that ignores
    cancellation ends s7hw 2 s after SIGINT, or at once on a second signal."""
    graph = lab / "capture.s7diagram"

    def run(device, signals=0):
        args = [*command, "--run", str(graph), "--frames", "11", "--audio-input", "sdk-test", device,
                "--provider-library", str(provider)]
        p = subprocess.Popen(args, cwd=work, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            lines = []
            while not lines or not lines[-1].startswith("start_interruptible="):
                line = p.stdout.readline()
                assert line, (device, lines, p.stderr.read())
                lines.append(line)
            time.sleep(0.3)  # Handlers are installed after the prepared report; start has begun.
            began = time.monotonic()
            for _ in range(signals):
                p.send_signal(signal.SIGINT)
                time.sleep(0.05)
            out, err = p.communicate(timeout=20)
            return p.returncode, "".join(lines) + out, err, time.monotonic() - began
        finally:
            if p.poll() is None:
                p.kill()
                p.wait()

    code, out, err, _ = run("br-a-slow-start")
    assert code == 2 and "start_interruptible=unknown" in out, (out, err)
    assert "status=timeout graph_frames=0" in out and "operation=start calls=1 timeouts=1 " in out, out
    code, out, err, took = run("br-a-slow-start", signals=1)
    assert code == 2 and "status=cancelled graph_frames=0" in out and took < 1.0, (out, err, took)
    assert "operation=start calls=1 timeouts=0 late_returns=0" in out, out
    code, out, err, took = run("br-a-stuck-start", signals=1)
    assert code == 2 and "status=cancelled backend_returned=false" in out and 1.9 < took < 5, (out, err, took)
    assert "did not return after cancellation" in err, err
    code, out, err, took = run("br-a-stuck-start", signals=2)
    assert code == 2 and "status=cancelled backend_returned=false" in out and took < 1.0, (out, err, took)
    print("start: deadline, cancellation and the 2 s cancel grace of s7hw passed")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        if sys.argv[2:3] == ["--sdk-provider"]:
            sdk_roundtrip(sys.argv[4:], Path(sys.argv[1]), Path(sys.argv[3]), Path(tmp))
            if len(sys.argv[4:]) == 1:  # SIGINT delivery needs a native POSIX s7hw, not an emulator.
                start_cancellation(sys.argv[4:], Path(sys.argv[1]), Path(sys.argv[3]), Path(tmp))
        elif sys.argv[2:3] == ["--sdk-hosted"]:
            sdk_hosted_runtime(sys.argv[5:], Path(sys.argv[1]), Path(sys.argv[3]), Path(sys.argv[4]), Path(tmp))
        else:
            verify(sys.argv[2:], Path(sys.argv[1]), Path(tmp))
