# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the saved AU01 graph through s7runtime; use Python's wave module as the oracle."""
import io
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave

COURSE = Path(__file__).resolve().parents[2] / "education" / "mit-audio"
LAB = COURSE / "AU01"


def encode(pcm, channels, rate=48000):
    buffer = io.BytesIO()
    with wave.open(buffer, "wb") as output:
        output.setparams((channels, 2, rate, 0, "NONE", "not compressed"))
        output.writeframes(pcm)
    return buffer.getvalue()


def check_output(path, pcm, channels):
    with wave.open(str(path), "rb") as output:
        assert output.getnchannels() == channels
        assert output.getsampwidth() == 2 and output.getframerate() == 48000
        frames = len(pcm) // (2 * channels)
        assert output.getnframes() == frames and output.readframes(frames + 1) == pcm


def main(command):
    doc = json.loads((LAB / "identity.s7diagram").read_text())
    schema = doc["schema"]
    frames = [tuple(map(int, row.split())) for row in
              (COURSE / "AU02" / "stereo.pcm16.txt").read_text().splitlines()]
    stereo = b"".join(struct.pack("<hh", *frame) for frame in frames)
    assert len(frames) == 17
    # The CLI owns its run settings. Studio deploys the graph separately.
    assert "simulation" not in schema
    rate = 48000
    assert doc["studio_run"]["runtime_seconds"] == len(frames) / rate
    schema["simulation"] = {"sample_rate_hz": rate, "frequency_hz": rate, "periods": len(frames)}
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        source, sink = work / "stereo.wav", work / "output.wav"

        def run(error=None):
            (work / "schema.json").write_text(json.dumps(schema))
            result = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                                    cwd=work, capture_output=True, text=True, timeout=45)
            message = result.stdout + result.stderr
            if error is None:
                assert result.returncode == 0, message
            else:
                assert result.returncode != 0 and error in message, message
            assert not list(work.glob("output.wav.*.tmp"))

        original = (LAB / "stereo.wav").read_bytes()
        source.write_bytes(original)
        check_output(source, stereo, 2)
        run()
        check_output(sink, stereo, 2)
        good_output = sink.read_bytes()

        # A dry run neither reads the source nor truncates an existing output.
        simulation = schema.pop("simulation")
        source.unlink()
        run()
        assert sink.read_bytes() == good_output
        schema["simulation"] = simulation

        # Malformed physical length, chunk boundary, partial stereo frame, and rate.
        for damaged, error in [
                (original[:6], "Truncated WAV field"),
                (original[:-1], "Truncated WAV RIFF payload"),
                (original[:40] + struct.pack("<I", 72) + original[44:], "Truncated WAV chunk payload"),
                (original[:40] + struct.pack("<I", 67) + original[44:], "partial frame"),
                (encode(stereo, 2, 44100), "declared PCM16 channels and rate"),
                (encode(stereo[:-4], 2), "end of WAV data")]:
            source.write_bytes(damaged)
            run(error)
            assert sink.read_bytes() == good_output

        # Cross the internal block boundary and preserve the last partial block.
        long_pcm = stereo * 16
        encoded = encode(long_pcm, 2)
        junk = b"JUNK" + struct.pack("<I", 3) + b"abc\0"
        source.write_bytes(b"RIFF" + struct.pack("<I", len(encoded) - 8 + len(junk)) +
                           encoded[8:12] + junk + encoded[12:])
        n = len(long_pcm) // 4
        schema["simulation"]["periods"] = n
        schema["elements"][1]["params"]["frame_count"] = n
        run()
        check_output(sink, long_pcm, 2)

        mono = b"".join(struct.pack("<h", left) for left, _ in frames)
        for element in schema["elements"]:
            element["params"]["channels"] = 1
        schema["connections"] = schema["connections"][:1]
        schema["simulation"]["periods"] = len(frames)
        schema["elements"][1]["params"]["frame_count"] = len(frames)
        source.write_bytes(encode(mono, 1))
        run()
        check_output(sink, mono, 1)


if __name__ == "__main__":
    main(sys.argv[1:])
