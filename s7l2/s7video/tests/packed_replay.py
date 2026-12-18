# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
"""Independently verify raw frame exports and reject incomplete or ambiguous segments."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

recorder, plugin, lab_path = sys.argv[1:]
lab = Path(lab_path)
with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    for name in ("br_v.s7diagram", "br_v_capture.json", "br_v.rgb"):
        shutil.copyfile(lab/name, work/name)

    def export(frames, target, error=None):
        r = subprocess.run([recorder, plugin, "br_v.s7diagram", "crop", str(frames), target, "--gray8"],
                           cwd=work, text=True, capture_output=True, timeout=15)
        if error:
            assert r.returncode != 0 and error in r.stderr, r
            assert not list(work.glob(target+"*")), target
        else:
            assert r.returncode == 0, r.stderr
            return (work/target).read_bytes()

    def save(name, data):
        (work/name).write_text(json.dumps(data))

    # Independent RGB -> gray reference over only the requested ROI.
    expected = bytes(round(.299*((37*x+23*y+11*n)%256) + .587*((17*x+31*y+29*n)%256)
                           + .114*((53*x+7*y+19*n)%256))
                     for n in range(5) for y in (1, 2) for x in (1, 2, 3))
    assert export(5, "whole.gray") == expected
    assert export(2, "prefix.gray") == expected[:12]
    diagram = json.loads((lab/"br_v.s7diagram").read_bytes())
    diagram["schema"].pop("dt", None)
    diagram["schema"]["elements"].append(dict(id="independent", type="Constant", params=dict(value=1.0)))
    save("br_v.s7diagram", diagram)
    assert export(2, "document-rate.gray") == expected[:12]
    diagram["schema"]["elements"].pop()
    diagram["dt"] = 0.02
    save("br_v.s7diagram", diagram)
    export(1, "conflicting-rate.gray", "Model-time rate")
    shutil.copyfile(lab/"br_v.s7diagram", work/"br_v.s7diagram")
    export(6, "past-end.gray", "End of packed video")
    manifest = json.loads((lab/"br_v_capture.json").read_bytes())
    for key, value in [("format", "yuy2_limited"), ("frame_rate", [24,1]), ("width", 4)]:
        save("br_v_capture.json", {**manifest, key:value})
        export(1, "invalid.gray", "layout or rate")
    manifest["frames"][2]["discontinuity_before"] = False
    save("br_v_capture.json", manifest)
    export(5, "gap.gray", "unreported gap")
    manifest["frames"][2]["discontinuity_before"] = True
    save("br_v_capture.json", manifest)
    raw = (work/"br_v.rgb").read_bytes()
    for data in (raw[:-1], raw+b"x"):
        (work/"br_v.rgb").write_bytes(data)
        export(5, "length.gray", "payload length")

    # Same plane size and stride, different color interpretation. The crop must
    # explicitly agree with the source even though the array shapes still match.
    model = json.loads((work/"br_v.s7diagram").read_bytes())
    model["schema"]["elements"][0]["params"]["format"] = "yuy2_limited"
    save("br_v.s7diagram", model)
    save("br_v_capture.json", {**manifest, "format":"yuy2_limited"})
    packed = bytearray()
    lumas = []
    for n in range(5):
        for y in range(3):
            row = bytearray([251]*16)
            for x in range(5):
                luma = (75*x+57*y+19*n)%256
                row[2*x] = luma
                if y in (1, 2) and x in (1, 2, 3):
                    lumas.append(round(255*(max(16,min(235,luma))-16)/219))
            packed.extend(row)
    (work/"br_v.rgb").write_bytes(packed)
    export(5, "wrong-crop.gray", "metadata differs from the crop layout")
    model["schema"]["elements"][1]["params"]["format"] = "yuy2_limited"
    save("br_v.s7diagram", model)
    assert export(5, "luma.gray") == bytes(lumas)
