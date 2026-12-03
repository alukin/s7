# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check release fixture bytes, caps, layout, PTS and EOS at the GstApp boundary."""
import json
from pathlib import Path
import struct

import gi

gi.require_version("Gst", "1.0")
gi.require_version("GstApp", "1.0")
gi.require_version("GstVideo", "1.0")
from gi.repository import Gst, GstApp, GstVideo

ROOT = Path(__file__).resolve().parents[1]
TIMEOUT = 2 * Gst.SECOND


def transfer(caps, buffers, verify):
    # At most one outstanding buffer per endpoint; a missing sample times out.
    pipeline = Gst.parse_launch(
        "appsrc name=input format=time max-buffers=1 ! "
        "appsink name=output max-buffers=1 sync=false"
    )
    src = pipeline.get_by_name("input")
    sink = pipeline.get_by_name("output")
    assert isinstance(src, GstApp.AppSrc) and isinstance(sink, GstApp.AppSink)
    src.set_caps(caps)
    try:
        assert pipeline.set_state(Gst.State.PLAYING) != Gst.StateChangeReturn.FAILURE
        for buffer in buffers:
            assert src.push_buffer(buffer) == Gst.FlowReturn.OK
            sample = sink.try_pull_sample(TIMEOUT)
            assert sample is not None and sample.get_caps().is_equal(caps)
            received = sample.get_buffer()
            assert (received.pts, received.duration, received.offset, received.offset_end) == (
                buffer.pts, buffer.duration, buffer.offset, buffer.offset_end)
            assert received.extract_dup(0, received.get_size()) == buffer.extract_dup(0, buffer.get_size())
            verify(sample)
        assert src.end_of_stream() == Gst.FlowReturn.OK
        assert sink.try_pull_sample(TIMEOUT) is None and sink.is_eos()
        message = pipeline.get_bus().timed_pop_filtered(TIMEOUT, Gst.MessageType.ERROR | Gst.MessageType.EOS)
        assert message is not None and message.type == Gst.MessageType.EOS
    finally:
        pipeline.set_state(Gst.State.NULL)


def packet(payload, start, end, rate):
    buf = Gst.Buffer.new_allocate(None, len(payload), None)
    assert buf.fill(0, payload) == len(payload)
    buf.offset, buf.offset_end = start, end
    buf.pts = start * Gst.SECOND // rate
    buf.duration = end * Gst.SECOND // rate - buf.pts
    return buf


def audio():
    pairs = [tuple(map(int, line.split())) for line in
             (ROOT / "education/mit-audio/AU02/stereo.pcm16.txt").read_text().splitlines()]
    for channels in (1, 2):
        caps = Gst.Caps.from_string(
            f"audio/x-raw,format=S16LE,channels={channels},rate=48000,layout=interleaved")
        payload = b"".join(struct.pack("<" + "h" * channels, *pair[:channels]) for pair in pairs)
        frame_bytes = 2 * channels
        packets = [packet(payload[start*frame_bytes:end*frame_bytes], start, end, 48000)
                   for start, end in [(0, 7), (7, 14), (14, 17)]]
        result = bytearray()

        def collect(sample):
            buf = sample.get_buffer()
            result.extend(buf.extract_dup(0, buf.get_size()))

        transfer(caps, packets, collect)
        assert result == payload
        print(f"S16LE {channels}ch: 17 frames, 7 + 7 + 3, PTS and drained PCM exact")


def video():
    elements = json.loads((ROOT / "s7video/examples/schema_vid01.json").read_text())["elements"]
    for name, fmt in [("rgb", "RGB"), ("yuy", "YUY2")]:
        values = next(e for e in elements if e["id"] == name)["params"]["values"]
        buf = packet(bytes(values), 0, 1, 25)
        GstVideo.buffer_add_video_meta_full(buf, GstVideo.VideoFrameFlags.NONE,
            GstVideo.VideoFormat.from_string(fmt), 5, 3, 1, [0]*4, [16, 0, 0, 0])
        caps = Gst.Caps.from_string(f"video/x-raw,format={fmt},width=5,height=3,framerate=25/1")
        if fmt == "YUY2":
            caps.set_value("colorimetry", "bt601")

        def layout(sample):
            meta = GstVideo.buffer_get_video_meta(sample.get_buffer())
            assert meta is not None and (meta.width, meta.height, meta.n_planes) == (5, 3, 1)
            assert meta.format == GstVideo.VideoFormat.from_string(fmt)
            assert meta.stride[0] == 16 and meta.offset[0] == 0

        transfer(caps, [buf], layout)
        print(f"{fmt}: 5 x 3, stride 16, payload, video metadata and EOS exact")


if __name__ == "__main__":
    Gst.init(None)
    print(Gst.version_string())
    audio()
    video()
