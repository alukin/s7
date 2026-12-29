# S7 recording formats

`RecordingSink` and `RecordedSource` in `s7io` share the formats below.
Both are registered in Studio, `s7runtime` and `s7ctl`. Compact binary is the
default for both elements; Gnuplot text is available for inspection and plotting.
Every file starts with a mandatory, versioned header. There is no headerless mode.

The runtime flushes buffered output before reporting a successful run,
including a run shorter than the 1,024-sample periodic flush interval.
The graph can remain loaded while another program reads the file. A flush
error fails the run. Flushing makes data visible to readers and does not
guarantee durability across a power loss.

A recording is one uniformly sampled signal, starting at model sample zero.
The header stores the signal type, exact positive sample rate as an unsigned
64-bit numerator/denominator pair (samples per second), and a short UTF-8
description. The description field is always present, may be empty, and is
limited to **1024 encoded bytes**. Use it for signal meaning, units and experiment
context, for example `Output voltage [V]; 12 V PID; changing RLC load`.
It is user-supplied text, not interpreted configuration.

The model time of sample n is `n * rate_denominator / rate_numerator` seconds.
There is no wall-clock timestamp or implicit resampling. Supported signal types
are F64 and C64 with IEEE-754 binary64 components, and F128 and C128 with
IEEE-754 binary128 components.

## Compact binary, version 3

All integers and floating-point bit patterns use **little-endian** byte order,
regardless of host architecture. There is no native-struct padding. The first
40 bytes are fixed, followed by the description and then packed samples.

| Byte offset | Bytes | Field | Required value / meaning |
|---|---:|---|---|
| 0 | 4 | Magic | ASCII `S7B1` (`53 37 42 31` hex) |
| 4 | 1 | Format version | `3` |
| 5 | 1 | Flags | `0`; nonzero values are rejected |
| 6 | 2 | Signal type ID | F64 `0x000F`, C64 `0x0103`, F128 `0x0010`, C128 `0x0104` |
| 8 | 8 | Total header bytes | `40 + description_bytes` |
| 16 | 8 | Rate numerator | Positive uint64 |
| 24 | 8 | Rate denominator | Positive uint64 |
| 32 | 8 | Description bytes | uint64, 0–1024 |
| 40 | Description bytes | Description | UTF-8, no terminator or padding |
| Total header bytes | Remaining bytes | Samples | Packed layout below |

F64, C64, F128 and C128 samples occupy **8, 16, 16 and 32 bytes**,
respectively. Complex samples store the real component first, followed by
the imaginary component. There are no per-sample indices,
separators, block headers, compression or checksums. The sample index is its
zero-based position in the payload.

There is no sample-count field because writers stream samples without knowing
the final count. For a completed file:

```
sample_count = (file_bytes - total_header_bytes) / sample_bytes
```

A nonintegral result indicates a truncated sample and is rejected. Replay also
rejects empty payloads, nonfinite values, invalid UTF-8, unsupported versions,
flags/types, zero rates, inconsistent lengths and truncated headers.
Previous binary versions are not accepted; this project does not provide a
compatibility reader.

An independent byte fixture, used in the regression test, is a 49-byte F64 file
with rate 8/1, description `V` and one sample with value 1.25:

```text
53 37 42 31 03 00 0f 00  # magic, version, flags, F64
29 00 00 00 00 00 00 00  # 41 header bytes
08 00 00 00 00 00 00 00  # 8 samples/second numerator
01 00 00 00 00 00 00 00  # denominator 1
01 00 00 00 00 00 00 00  # 1 description byte
56                       # UTF-8 "V"
00 00 00 00 00 00 f4 3f  # binary64 1.25
```

Comments and whitespace in this illustration are not file bytes.

## Gnuplot text, version 1

Readers accept LF and Windows CRLF line endings in headers and sample rows.
JSON escapes inside descriptions retain their content; newline normalization
applies only to the physical line delimiter.

The file starts with these **seven header lines, in this order**:

```text
# s7 gnuplot sample file
# format=gnuplot-text
# version=1
# signal=F64
# rate=1000/1
# description="Output voltage [V]; PID regulator"
# columns=sample_index value
0 1.25
1 -3.5
```

For C64, the signal line is `# signal=C64`, the columns line is
`# columns=sample_index real imag`, and a data row might be `0 1.25 -0.5`.

The description is a **JSON string**, including its quotation marks. Quotes,
backslashes and control characters use JSON escaping, so a description cannot
inject extra header lines. Other UTF-8 characters are preserved. Both LF and
CRLF line endings are accepted. Writers use the classic locale, decimal `.` and
up to 17 significant digits for binary64 and 36 for binary128 to preserve
finite samples on round trip. The signal line names the recorded width.

CSV uses the first line `# s7 csv sample file`, the format line
`# format=csv`, and a column header of `sample_index,value` or
`sample_index,real,imag`. It uses the same rate, description and signal
headers, with commas between the data columns.

Data rows contain an unsigned sample index followed by the real value, or real
and imaginary components. Replay requires contiguous indices starting at zero.
Blank lines and comment lines in the data section are ignored. Invalid headers,
extra data columns, missing values and malformed data are errors. Older text
files without the complete header must be regenerated.

## Elements and lifecycle

`RecordingSink` parameters:

| Parameter | Default | Meaning |
|---|---|---|
| `file_path` | Required | File on the executing node |
| `format` | `compact-binary` | `compact-binary`, `gnuplot-text` or `csv` |
| `sample_rate_hz` | 1000 | Model sample rate, stored as S7's resolved rate fraction |
| `description` | Empty | Short UTF-8 description, at most 1024 bytes |
| `type` | Inferred, otherwise F64 | F64, C64, F128 or C128 |

`RecordedSource` uses the same `file_path`, `format` and `type` parameters.
Its `sample_rate_hz` defaults to **0**, which uses the file's rate. A positive
value checks that the configured rate equals the header's rate; a mismatch is
an error. `end_behavior` is `error` (default), `hold` or `repeat`.

Example sink element:

```json
{"id": "voltage_record", "type": "RecordingSink", "params": {
  "file_path": "/tmp/voltage.s7bin",
  "sample_rate_hz": 100000,
  "description": "Output voltage [V]; 12 V PID; changing RLC load"
}}
```

Connect the voltage output to sink input 0. To replay the completed recording:

```json
{"id": "voltage_replay", "type": "RecordedSource", "params": {
  "file_path": "/tmp/voltage.s7bin"
}}
```

The sink declares its configured rate. Connected elements must agree with it.
Validation and compilation **do not create or truncate the file**. The first
execution step opens/truncates it, writes the header and first sample. Subsequent
samples are buffered; every 1024 samples the sink flushes and checks stream
errors. C++ callers can also call `flush()` explicitly. Destruction closes the
stream and flushes its buffer. A flush is not an `fsync` durability guarantee.
If a graph step fails after the sink has attempted file output, the sink refuses
a retry. Inspect the file before starting a new run. Replay sources present the
same sample again when a downstream element fails and the runtime retries.
Finish recording before loading it for replay.

Replay preloads and validates the entire file during construction. It then
emits one stored sample per model step without file I/O. Its memory consumption
scales with sample count. The recording remains a file on the executing node;
control deployment does not transfer it automatically.

## Multi-run sweep results

Studio and `s7runtime simulate` also produce `.s7sweep` files. These
contain several runs with their parameter settings, exact rate fractions,
probe types and packed scalar samples. The v2 layout stores a rate axis or
requested duration and each run's expected sample count. Fixed-count
results with one model rate can use the v1 layout. Studio opens both
versions through **File → Open Sweep Results…**.

Samples preserve their declared width, including F128 and C128. When
timing alignment is enabled, the run metadata stores any adjustments.
Use [the sweep guide](../examples/sweeps/README.md) to compare or export a
sweep. The single-signal formats above are used by `RecordedSource`.

Low-level `CompactBinaryFileSink<T>` and `GnuplotFileSink<T>` use the same
formats; their optional C++ `Rate` argument defaults to 1000/1. For custom
descriptions use `RecordingSink<T>`. The C++ real/complex aliases are
`s7::io::RealRecordingSink`, `ComplexRecordingSink`, `RealRecordedSource` and
`ComplexRecordedSource`.

## PCM16 WAV

`WavSource` and `WavSink` exchange one signed I16 sample per channel per
graph step. Set `file_path`, `channels` (1 or 2) and `sample_rate_hz` on
both elements. For real-time-equivalent playback, use one step per sample
period. The source checks the RIFF/WAVE PCM header against these parameters
and reports an error if the graph requests another frame after EOF. The
sample rate in the header describes the samples. Neither element resamples.

The sink also requires a positive `frame_count`. It writes to a temporary
file alongside the destination, publishes the completed WAV on the final
frame, and discards unfinished output on teardown. File I/O uses blocks of
up to 256 frames, including a short final block. Schema validation leaves
both paths untouched. See the [AU01 example and regression](../education/mit-audio/VERIFICATION_MATRIX.md#au01-offline-evidence)
and the [RIFF format reference](https://learn.microsoft.com/en-us/windows/win32/xaudio2/resource-interchange-file-format--riff-).

## Verification

```bash
cmake --build build --target s7io_smoke s7io_replay_smoke s7runtime_control_smoke
ctest --test-dir build -R '^(s7io_smoke|s7io_replay_smoke|s7runtime_control_smoke)$' --output-on-failure
```

Tests cover all four signal types and three formats, rate/description round trips,
independent binary header/payload bytes, every truncation point of the fixture,
corrupted header fields, malformed text, EOF modes, sink factory/type inference,
validation preserving existing files, and runtime recording/replay.
