# S7 0.3.0 release notes

**Preview qualification is complete.** The maintainer accepted the tagged
build verification and the documented development bench evidence for 0.3.0.
Download the Linux and Windows packages and see the tagged build results on
the [S7 0.3.0 preview release page](https://github.com/alukin/s7/releases/tag/v0.3.0).

## Installation

The [0.3.0 installation guide](INSTALL.md) covers Fedora RPMs, Ubuntu DEBs,
the Linux portable tarball and the Windows portable ZIP. It describes how to
choose the runtime, Studio or SDK packages, upgrade a native installation
from 0.2.0 and start Studio for the first time.

## Highlights

- **Teaching labs.** The 0.3.0 tree adds [24 SDR labs](../education/mit-sdr/README.md)
  and [12 audio DSP labs](../education/mit-audio/README.md) to the 48 MIT-EE
  labs shipped with 0.2.0. Each new lab has a saved graph and independent
  reference checks. SDR08–SDR21 use simulation, I/Q replay and Studio for
  release verification. Their coax experiments are optional. The calibrated
  SDR22–SDR24 RF experiments are scheduled for 0.5.0.
- **Hardware and replay.** The same saved processing models run with live
  audio, complex I/Q or packed video frames and with recorded inputs. The
  execution host owns device pacing, buffered transfer and lifecycle. The
  [bench results](HARDWARE_IO_LIVE_TESTS.md) record frame counts, readbacks,
  recovery and timing limits.
- **GStreamer on Linux.** The [media adapters](RELEASE_0.3.0_GSTREAMER.md)
  include saved audio graphs, live PipeWire duplex audio, whole-frame
  video processing with `s7gst-video`, and opt-in camera capture and
  recording. The four video checks cover layout and pixel fidelity, frame
  lifecycle, live camera output and media adapter behavior.
- **Native Linux packages.** The [package layout](NATIVE_LINUX_PACKAGES.md)
  has three packages: `s7`, `s7-studio`, and `s7-devel` on Fedora or
  `s7-dev` on Ubuntu. The headless package replaces the previous
  `s7-libs`, `s7-runtime`, `s7-hardware` and `s7-analysis` packages.
  FFmpeg and GStreamer runtime libraries are recommended dependencies.

## Development evidence and known limits

- The two LibreSDRs and USB ADALM-PLUTO passed bounded and sustained RX,
  cancellation and BR-S capture/replay. A shielded two-LibreSDR link carried
  pilots and QPSK in both directions. The Pluto received the LibreSDR's
  transmissions and generated detectable tones through its built-in DDS.
  The LibreSDR did not detect the Pluto's S7-streamed TX pilots.
- The buffered BOMGE profile passed five-minute native PipeWire loopbacks
  at 30.48 ms under normal load and 28.31 ms under CPU stress. Shorter
  profiles faulted in longer trials. The maintainer accepted the live
  guitar and overdrive check. The separate GStreamer duplex evidence
  covers the named buffered profile.
- Fedora 45 and Ubuntu 26.04 development packages passed the fresh,
  minimal and upgrade checks. The UVC camera recording replayed through
  the same saved diagram and matched an independent pixel reference.
  The [release decision](RELEASE_0.3.0_WORKPLAN.md#candidate-and-release-decision--h7)
  records the accepted evidence and its limits.
- The [Windows build](WINDOWS_BUILD.md) is a Linux cross-build with Wine
  regression coverage. Its profile includes PortAudio and omits SDR.
  Native Windows device and desktop verification is separate.

## Build and verify

From the `s7l2/` source directory, with the build dependencies installed:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
./build/s7studio/s7studio --version
```

For published package checks and reproducible bench profiles, see the
[0.3.0 qualification record](RELEASE_0.3.0_WORKPLAN.md).
SDK consumers should use `find_package(s7core 0.3 CONFIG REQUIRED)` or
`find_package(s7hardware 0.3 CONFIG REQUIRED)` and rebuild out-of-tree
plugins against the 0.3 SDK.
