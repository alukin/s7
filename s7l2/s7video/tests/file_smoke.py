# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

import json
from pathlib import Path
import subprocess
import sys
import tempfile


recorder, graph, plugin, roundtrip, replay = sys.argv[1:]
with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    recording = work / "recording.mjpeg"
    command = (recorder, plugin, roundtrip, "encode", "5", recording.name)
    subprocess.run(command, cwd=work, check=True)
    original = recording.read_bytes()
    if subprocess.run(command, cwd=work).returncode != 1 or recording.read_bytes() != original:
        raise RuntimeError("Existing recording was not protected")
    # Stop playback before EOF and drain exactly that prefix to a new recording.
    prefix = work / "first_two.mjpeg"
    subprocess.run((recorder, plugin, replay, "file", "2", prefix.name), cwd=work, check=True)
    tail = work / "remaining.mjpeg"
    first = prefix.read_bytes()
    if not first or len(first) >= len(original) or not original.startswith(first):
        raise RuntimeError("Early stop did not publish a non-empty strict recording prefix")
    tail.write_bytes(original[len(first):])
    # The suffix must still be three complete frames with no partial tail.
    tail_model = json.loads(Path(replay).read_text())
    next(e for e in tail_model["elements"] if e["id"] == "file")["params"]["file"] = tail.name
    tail_schema = work / "tail.json"
    tail_schema.write_text(json.dumps(tail_model))
    subprocess.run((recorder, plugin, tail_schema, "file", "3", "tail_copy.mjpeg"), cwd=work, check=True)
    if (work / "tail_copy.mjpeg").read_bytes() != tail.read_bytes():
        raise RuntimeError("Early stop split a frame or lost the final packet")
    failed = subprocess.run(
        (recorder, plugin, replay, "file", "6", "incomplete.mjpeg"), cwd=work
    )
    if failed.returncode != 1 or list(work.glob("incomplete.mjpeg*")):
        raise RuntimeError("Failed recording left a destination or staging directory")
    (work / "truncated.mjpeg").write_bytes(original[:-1])
    subprocess.run((graph, plugin, roundtrip, replay, "truncated.mjpeg"), cwd=work, check=True)
