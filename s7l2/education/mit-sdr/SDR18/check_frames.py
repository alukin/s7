# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify a frame correlator and packet boundaries against independent window decoding."""
import json
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile
import wave

LAB = Path(__file__).resolve().parent
RATE = 48000
PREAMBLE = "1111100110101"
# (preamble start, payload byte, damaged preamble chip)
PACKETS = [(42,0xA5,None), (103,0x36,3), (188,0xC3,None), (279,0x9A,None),
           (399,0x00,None), (547,0xFF,None), (751,0x5C,None)]
DECOY = 475


def fixture():
    rng = random.Random(1800)
    bits = [rng.getrandbits(1) for _ in range(768)]
    for start,payload,damage in [*PACKETS,(DECOY,0xE7,9)]:
        frame = [int(v) for v in PREAMBLE + format(payload,"08b")]
        if damage is not None:
            frame[damage] ^= 1
        for n,v in enumerate(frame[:len(bits)-start],start):
            bits[n] = v
    iq = [(8192 if b else -8192,0) for b in bits]
    valid = [1]*len(bits)
    for k in (188+15,279+5):
        valid[k] = 0
    return iq,valid


def write(path, channels, rows):
    with wave.open(str(path),"wb") as f:
        f.setparams((channels,2,RATE,0,"NONE","not compressed"))
        f.writeframes(b"".join(struct.pack("<"+"h"*channels,*r) for r in rows))


def read(path, channels):
    with wave.open(str(path),"rb") as f:
        assert (f.getnchannels(),f.getsampwidth(),f.getframerate()) == (channels,2,RATE)
        return list(struct.iter_unpack("<"+"h"*channels,f.readframes(f.getnframes())))


def oracle(iq, valid, threshold):
    bits = [int(i>0) for i,q in iq]
    starts,complete,aborted = [],[],[]
    scores,states,records = [],[],[]
    origin = -1
    end = -1
    for n in range(len(bits)):
        first = n-len(PREAMBLE)+1
        score = sum((1 if bits[k] == int(PREAMBLE[k-first]) else -1)*valid[k]
                    for k in range(max(0,first),n+1))
        start = status = byte = 0
        if n <= end:
            if not valid[n]:
                status = -1
                aborted.append((origin,n))
                end = -1
            elif n == end:
                byte = int("".join(str(b) for b in bits[n-7:n+1]),2)
                status = 1
                complete.append((origin,byte))
        elif first >= 0 and all(valid[first:n+1]) and score >= threshold:
            start = 1
            origin = first
            starts.append(first)
            end = n+8
        scores.append((score,start))
        states.append((status,max(0,end-n)))
        records.append((origin,byte))
    return (scores,states,records),(starts,complete,aborted)


def run(command,work,iq,valid,threshold):
    write(work/"capture.wav",2,iq)
    write(work/"valid.wav",1,[(v,) for v in valid])
    doc = json.loads((LAB/"acquire.s7diagram").read_text())
    assert doc["dt"] == 1/RATE and doc["studio_run"]["runtime_seconds"] == .016
    model = doc["schema"]
    params = {n["id"]:n["params"] for n in model["elements"]}
    assert params["threshold"]["value"] == 13
    params["threshold"]["value"] = threshold
    for name in ("correlation","state","packet"):
        params[name]["frame_count"] = len(iq)
    model["simulation"] = dict(sample_rate_hz=RATE,frequency_hz=RATE,periods=len(iq))
    (work/"schema.json").write_text(json.dumps(model))
    p = subprocess.run([*command,"--schema","schema.json","--state-dir","state"],cwd=work,
                       capture_output=True,text=True,timeout=45)
    assert p.returncode == 0,p.stdout+p.stderr
    expected,summary = oracle(iq,valid,threshold)
    for name,rows in zip(("correlation","state","packet"),expected):
        assert read(work/(name+".wav"),2) == rows, name
    return summary,expected[1][-1][1]


def main(command):
    iq,valid = fixture()
    assert read(LAB/"capture.wav",2) == iq
    assert read(LAB/"valid.wav",1) == [(v,) for v in valid]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        for threshold in (13,11):
            (starts,complete,aborted),due = run(command,work,iq,valid,threshold)
            assert aborted == [(188,203)] and due == 4 and starts[-1] == 751
            assert (103 in starts) == (threshold == 11)
            assert (DECOY in starts) == (threshold == 11)
            assert 279 not in starts and (42,0xA5) in complete and (547,0xFF) in complete
            print(f"threshold {threshold}: starts {starts}, completed {complete}, aborted {aborted}, "
                  f"{due} payload symbols due at EOF")
        # Two packets touch without an idle sample. A complete zero byte still emits a packet event.
        bits = [int(x) for x in (PREAMBLE+"00000000"+PREAMBLE+"11111111")]
        adjacent = [(4096 if b else -4096,0) for b in bits]
        (_,packets,_),due = run(command,work,adjacent,[1]*len(bits),13)
        assert packets == [(0,0),(21,255)] and due == 0
        # Move the gap through every preamble and payload position, including the final symbol.
        for missing in range(21):
            mask = [int(i!=missing) for i in range(len(bits))]
            (starts,packets,aborts),_ = run(command,work,adjacent,mask,13)
            assert packets == [(21,255)]
            assert (0 in starts) == (missing>=13)
            assert aborts == ([(0,missing)] if missing>=13 else [])

        # One valid 13-chip window per word. Gaps isolate candidates; short batches keep
        # exported PCM capture indices within the signed 16-bit recording range.
        for threshold,expected_count in ((13,1),(11,14)):
            accepted = []
            for first in range(0,8192,1024):
                rows,mask = [],[]
                for word in range(first,first+1024):
                    rows.extend((4096 if b=="1" else -4096,0) for b in format(word,"013b"))
                    rows.append((0,0))
                    mask.extend([1]*13+[0])
                (starts,packets,_),_ = run(command,work,rows,mask,threshold)
                assert not packets and all(k%14==0 for k in starts)
                accepted.extend(first+k//14 for k in starts)
            assert len(accepted) == expected_count
            assert all((w ^ int(PREAMBLE,2)).bit_count() <= (13-threshold)//2 for w in accepted)
            print(f"threshold {threshold}: {len(accepted)}/8192 equiprobable noise words accepted")


if __name__ == "__main__":
    main(sys.argv[1:])
