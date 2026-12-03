# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the same DSP graph with file and fixture-device boundaries."""
import json
import subprocess


def device_diagram(doc, rate, backend, device, block_frames, queue_frames):
    # Replace only file boundaries in the exact graph just rendered.
    model = json.loads(json.dumps(doc))
    for e in model["schema"]["elements"]:
        if e["type"] in ("WavSource", "WavSink"):
            e["type"] = "AudioSource" if e["type"] == "WavSource" else "AudioSink"
            e["params"] = dict(type="I16", backend=backend, device=device, channels=["0","1"],
                               frame_rate=[rate, 1], block_frames=block_frames, queue_frames=queue_frames)
    return model


def compare_duplex(work, doc, samples, pairs, command, rate):
    model = device_diagram(doc, rate, "fixture", "stereo-loop", 64, 256)
    (work/"device.s7diagram").write_text(json.dumps(model))
    stereo = ((v, 0) if isinstance(v, int) else v for v in samples)
    (work/"capture.txt").write_text("".join(f"{left} {right}\n" for left, right in stereo))
    (work/"expected.txt").write_text("".join(f"{left} {right}\n" for left, right in pairs))
    subprocess.run([*command, "--compare-render", "device.s7diagram", "capture.txt", "expected.txt"],
                   cwd=work, check=True, timeout=45)
