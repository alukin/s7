# Opt-in hardware experiments

`s7hardware_probe` exercises the production provider API directly. It is excluded
from normal builds, CTest and installation. These experiments supplement the
scalar graph tests; they do not relax `hardware::Run` clock/profile validation.

```sh
cmake -S . -B build-hardware -DS7_BUILD_STUDIO=OFF -DCMAKE_BUILD_TYPE=Release \
  -DS7_PORTAUDIO=ON -DS7_PIPEWIRE=ON -DS7_SOAPYSDR=ON
cmake --build build-hardware --target s7hardware_probe --parallel 2
```

A request file describes exactly one endpoint:

```json
{
  "backend": "pipewire", "device": "s7_test_loop", "direction": "capture",
  "type": "F32", "channels": ["0", "1"], "rate": [48000, 1],
  "block_frames": 256, "queue_frames": 8192,
  "options": {"capture_sink": "true"}
}
```

`capture_sink` explicitly selects a sink monitor. Ordinary microphone/line-input
capture omits it. Native PipeWire explicit targets disable default fallback,
movement and reconnection; a missing/removed endpoint faults the stream.

```sh
build-hardware/s7hardware_probe --request capture.json --frames 48000 \
  --output /tmp/capture.f32 --summary /tmp/capture.json
```

Playback reads `--input <raw-file>` or generates an F32/C32 tone with
`--tone-hz <offset>` and `--amplitude <normalized-value>`. `--output -` and
`--input -` provide raw interleaved native PCM on Linux stdin/stdout. Summary
and progress use stderr. Capture/playback counts are complete simultaneous
frames; playback counts mean acceptance, with abort-on-completion semantics.
Trailing guards keep marker verification independent of unpresented output tails.

Other useful options:

| Option | Experiment |
| --- | --- |
| `--provider-library <path>` | Explicit external provider, including a separately built private adapter |
| `--cancel-after-ms <n>` | Concurrent stream cancellation, reporting return latency |
| `--cancel-token-only` | Use the supplied stop token without an extra direct cancel call |
| `--stall-after-frames <n> --stall-ms <n>` | Owner stalls to expose bounded-queue overflow/underflow |
| `--ready-file <path> --start-gate <path>` | Prepare endpoints before a coordinated application start; gate wait is bounded to 15 seconds |

Gate synchronization is application scheduling evidence, not hardware clock or
RF phase synchronization. `first_transfer_steady_ns` is host read completion;
it is never a hardware acquisition timestamp. Missing driver loss counters stay
unknown even when the API returns success.

## Two-host digital audio loopback

This experiment routes generated stereo markers through local capture, an SSH
PCM pipe, remote playback/capture, another SSH PCM pipe and local playback/
capture. It uses the production sound providers, not the S7 network wire
protocol. The first profile's production graph restrictions remain unchanged.

1. Build/deploy a matching `s7hardware_probe` and public shared libraries on a
   second Linux host. A temporary directory plus `LD_LIBRARY_PATH` suffices;
   system installation is unnecessary. Keep an SSH session open if that host's
   user audio services stop at logout.
2. Create named null sinks on both hosts with `pactl load-module module-null-sink`.
   On the local host create `s7_test_loop` and `s7_return_loop`; on the remote host
   create `s7_test_loop`. Use 48 kHz stereo and retain returned module IDs for cleanup.
3. Run the script, requiring local NumPy and SciPy for marker generation/analysis:

```sh
python3 tools/hardware/audio_loopback.py \
  --probe /path/to/s7hardware_probe --host labhost \
  --remote-probe /tmp/s7-lab/bin/s7hardware_probe --remote-lib /tmp/s7-lab/lib \
  --work /tmp/s7-loopback-local --remote-work /tmp/s7-loopback-remote --seconds 28
```

The local work directory must be empty. The experiment writes raw reference and
return PCM, per-process logs/results, and `analysis.json`. It checks both channel
values bit-for-bit at two separated markers. Round-trip estimates use local host
read-completion anchors and nominal rate; callback/queue scheduling uncertainty
remains. A short successful test does not establish long-term independent-clock
stability. Remove the created null-sink modules with `pactl unload-module <id>`
when finished; system default endpoints need not be changed.

On Linux, PortAudio's ALSA PipeWire device can be routed per process using the
PipeWire ALSA plugin's `PIPEWIRE_NODE` and `PIPEWIRE_ALSA` properties. Device IDs
must come from that host's current enumeration. Tests of that route qualify the
PortAudio/ALSA/PipeWire path, not other host APIs or an analog cable loopback.

Radio-specific fixtures and measurements stay with the separately maintained
provider. RF experiments require explicit device, band, gain and path selection;
no RF transmission is part of normal tests or this audio script.

## Analog loopback latency of the AU02 identity diagram

`measure_analog_loopback.py` runs the saved
[AU02 identity diagram](../../education/mit-audio/AU02/identity.s7diagram)
through the shipped `s7hw --run` path on one physical duplex interface. Connect
output 0 to input 0 and output 1 to input 1 with cables, and keep the
interface away from loudspeakers and headphones. The opt-in
`s7audio_loopback_marker` provider module wraps the PortAudio or native
PipeWire duplex session (`--backend`).
Output 0 carries a −32 dBFS reference chirp once per second and output 1
carries graph output 0. Both capture channels share the interface clock, so
the marker offset between them is the analog input → S7 → analog output
latency at sample resolution. The script also requires every graph output
sample to equal the captured input sample, zero emergency output, and a delay
that changes by no more than one sample within a run. A step in the delay
shows lost or repeated audio that the backend did not report. The Python
standard library is sufficient. NumPy accelerates marker correlation when
installed and uses the same integer calculation.

```sh
cmake --build build-release --target s7hw s7audio_plugin s7audio_loopback_marker
python3 tools/hardware/measure_analog_loopback.py build-release/s7hw \
  build-release/s7audio/libs7audio_loopback_marker.so /tmp/s7-au02-latency \
  --device 'name:ALSA: BOMGE USB Audio Device: - (hw:2,0)' \
  --profile 64:128:128 --profile 64:192:128 --seconds 30 --trials 5 --stress 16
```

A profile is `block_frames:queue_frames[:latency_frames]`. The duplex
session starts with `queue_frames` of silence. `latency_frames` is
PortAudio's suggested device latency; native PipeWire takes no options.
`--stress N` repeats each trial with N busy worker processes (`--stress-nice`
sets their niceness), and `--rtkit-priority P` asks RealtimeKit to make every
`s7hw` thread created in the first 3 s real-time. S7 now promotes its own
hardware threads (`docs/HARDWARE_IO.md`, "Real-time priority"); the option
remains for experiments, and `S7_REALTIME=off` in the environment gives the
normal-priority baseline. Use `--dry-run` to print the commands and
`--analyse-only <work>` to re-check recorded runs without devices. Each run
folder keeps the raw capture and output PCM, block service times, the `s7hw`
log and `analysis.json`.

For native PipeWire, `--device` names the PipeWire device (its `device.name`
from `pw-dump`) or one of its nodes:

```sh
python3 tools/hardware/measure_analog_loopback.py build-release/s7hw \
  build-release/s7audio/libs7audio_loopback_marker.so /tmp/s7-au02-pipewire \
  --backend pipewire --device alsa_card.usb-C-Media_Electronics_Inc._BOMGE_USB_Audio_Device-00 \
  --profile 64:256 --profile 256:1024 --seconds 20 --trials 3
```

Its capture and playback nodes must share a PipeWire clock. Most cards do
only in the Pro Audio profile; the script never changes the profile. A
PortAudio selector comes from `s7hw --devices portaudio` on the current host.
The third profile field, `latency_frames`, is PortAudio's only.

For GStreamer live duplex (GS-A2), give the s7gstreamer provider module and
one pipeline per direction; `--xrun fault` stops on lost continuity instead of
warning:

```sh
python3 tools/hardware/measure_analog_loopback.py build-release/s7hw \
  build-release/s7audio/libs7audio_loopback_marker.so /tmp/s7-gs-a2 \
  --backend gstreamer --gstreamer-module <s7gstreamer build>/libs7gstreamer-provider.so \
  --device alsa_card.usb-C-Media_Electronics_Inc._BOMGE_USB_Audio_Device-00 \
  --capture-pipeline "pipewiresrc target-object=<capture node.name>" \
  --playback-pipeline "pipewiresink target-object=<playback node.name>" \
  --profile 64:512 --seconds 15 --trials 3
```

Check the interface's analog gains before a batch, and again after the
interface is re-plugged or drops off the bus: re-enumeration resets the
device to its own defaults, and the script does not touch the mixer. The
returned marker on the second pass is only about 30 LSB through PipeWire, so a
lower gain makes every run fail with "marker not found". The BOMGE bench
settings are capture +14 dB and headphone output −23 dB. The device's power-on
defaults are 0 dB and −20 dB. Use the ALSA card name from `/proc/asound/cards`
so re-enumeration can change the card number without changing the command:

```sh
amixer -c Device sget Mic        # expect Capture 29 [14.00dB]
amixer -c Device sget Headphone  # expect 22 [-23.00dB]
```

`--effect delay` puts a one-sample `Delay` on each channel between capture and
playback (the GS-A2 "one effect"); the oracle then checks that every output
sample equals the input sample one frame earlier. Each run records `cpu_s`,
the CPU time of `s7hw` alone.

The same bench runs the saved base-rate AU06 and AU12 effects. Select
`--effect hard-clip` or `soft-clip` for AU06. The analog chirp drives the
clipper at gain 128 with an output level of 0.02. The verifier requires the
input to cross the clipping threshold. For AU12 use `pedalboard-bypass`,
`pedalboard-drive`, `pedalboard-tone`, `pedalboard-echo` or
`pedalboard-combined`. File boundaries are replaced by duplex hardware
boundaries, and the bench routes the selected output to the physical return
channel. The independent lab references verify the submitted samples. The
analog return measures transport latency from the rendered marker,
excluding the effect's own phase and echo delays. These cable-loopback
profiles check processing and continuity. An instrument plugged into a
verified Hi-Z input or a buffered DI is a separate AU06 trial.

### BOMGE buffered PipeWire profile

Select the BOMGE Pro Audio profile and use `wpctl status -n` to get its
current capture and playback node IDs. Apply the changes while the BOMGE
streams are idle. These settings affect just the two selected nodes:

```sh
pw-cli set-param "$capture_id" Props '{ params = [ "api.alsa.period-size" 256 "api.alsa.period-num" 4 ] }'
pw-cli set-param "$playback_id" Props '{ params = [ "api.alsa.period-size" 256 "api.alsa.period-num" 4 "api.alsa.headroom" 256 ] }'
```

Read the properties back with `pw-cli enum-params "$playback_id" Props`.
On the Fedora bench, `/proc/asound/Device/pcm0p/sub0/hw_params` reported
a 256-frame period and a 1,024-frame hardware buffer during playback.
The native S7 run uses `--profile 256:512`. The GStreamer run uses
`--profile 64:512` with `stream-properties="props,node.latency=256/48000"`
on both elements. Record the actual GStreamer capture buffer size because
the PipeWire server can choose a different quantum. Restore the previous
settings with the same `set-param` commands after the bench run.

## USB low-latency playback A/B

`alsa_lowlatency_probe.c` runs a raw ALSA duplex loopback with the kernel's
USB low-latency playback mode on (`ll`, stop threshold = buffer size, as
PipeWire and PortAudio set it) or off (`free`, free-wheeling) for that stream
only, so it needs no root. `alsa_lowlatency_onsets.py` reports each marker's
delay and any step; it exits 1 on a step or a lost marker. The card must be
idle (PipeWire suspends an unused card) and an output wired to an input.

```sh
cc -O2 -o build-release/alsa_lowlatency_probe tools/hardware/alsa_lowlatency_probe.c -lasound
for i in 1 2 3; do for m in ll free; do
  build-release/alsa_lowlatency_probe hw:2,0 $m 300 256 /tmp/$m-$i.raw
  python3 tools/hardware/alsa_lowlatency_onsets.py /tmp/$m-$i.raw
done; done
```

Results for the BOMGE: `docs/performance/usb_lowlatency_ab_bomge_2026-12-14.json`.
