# Native Fedora and Ubuntu packages

S7 can build distribution-native RPMs and DEBs with CPack. These install under
`/usr` and use the distribution's Qt, audio, SDR and other shared libraries.
Build separately on each target distribution. Fedora 45 x86-64 and
Ubuntu 26.04 LTS amd64 are the 0.3.1 qualification targets. The pinned
candidate passed fresh, minimal and 0.3.0 upgrade checks on both.
Ubuntu 26.10 is selectable for development builds.
See the [candidate evidence](RELEASE_0.3.1_WORKPLAN.md#local-candidate-6b13af7).

These are upstream binary packages for local installation. They are unsigned
and are not submissions to the Fedora or Ubuntu archives. Publishing a signed
repository, source RPM/Debian source packages and release automation are separate
work. The private AD936x provider is excluded.

## Packages

The 0.3.1 packages continue the three-package layout introduced in 0.3.0.

| Package | Contents |
| --- | --- |
| `s7` | Everything headless: core and hardware/audio/SDR shared libraries, schema-element library; `s7runtime`, `s7ctl`, `s7hw`, `s7analysis_lab`; noise, audio, SDR, radio, spectral, wavelet and video element plugins; the GStreamer hardware provider, `s7gst-video` and `s7video_record`; examples, teaching labs, operator documentation, licensing map and licence texts |
| `s7-studio` | Studio executable, desktop entry, icon and notices for statically incorporated UI dependencies |
| `s7-devel` (Fedora), `s7-dev` (Ubuntu) | Public core/hardware/audio/SDR/video headers, analysis headers, CMake exports and development library symlinks; compiler/build dependencies |

`s7` does not require Qt. `s7-studio` and the SDK depend on the `s7` package of
the same version and packaging revision.

The `s7` package requires the libraries its programs and plugins link
(PortAudio, PipeWire, SoapySDR, FFTW and others), except two optional media
stacks, which it only **recommends**:

| Optional files | Recommended libraries | Without them |
| --- | --- | --- |
| Video element plugin `libs7video-elements.so` | FFmpeg (`libavcodec`, `libavutil`, `libswscale`) | Every other plugin loads. Each run prints `Failed to load plugin …/libs7video-elements.so: libavcodec…`, and video elements are unavailable |
| GStreamer provider `libs7gstreamer-provider.so`, `s7gst-video` | GStreamer core and base libraries, base elements and the PipeWire plugin are recommended. Camera input and GL preview plugins are suggested. | `s7hw --provider-library …/libs7gstreamer-provider.so` and `s7gst-video` fail and name the missing `libgst…` library |

dnf and apt install recommended packages by default. To leave them out, use
`dnf --setopt=install_weak_deps=False` or `apt --no-install-recommends`. The
package build computes this split from the staged files
(`tools/linux/native_dependencies.py`): on Ubuntu with `dpkg-shlibdeps
-dDepends … -dRecommends …`; on Fedora, rpmbuild's automatic requirements skip
the media files and their `elfdeps` requirements become `Recommends`.

Normal installation neither starts an S7 service nor opens an audio endpoint,
camera or radio. The explicit `s7hw --run` operation remains the initial hardware
execution entry point; service/Studio activation is not added by packaging. Soapy
device modules are separate distribution/vendor packages: `s7` provides the
Soapy adapter, not every radio driver. Installing the SDK does not include the
private AD936x provider.

### Upgrading

For 0.3.0 installations, install the matching 0.3.1 packages together in a
single transaction. Include the matching SDK if it is installed. The
[installation guide](INSTALL.md#fedora-and-ubuntu) gives the commands.

0.2.0 shipped six packages: `s7-libs`, `s7-runtime`, `s7-hardware`,
`s7-analysis`, `s7-studio` and `s7-devel`/`s7-dev`. The `s7` package
replaces the first four. On Fedora it `Obsoletes` and `Provides` them. On Ubuntu
it `Replaces`, `Breaks` and `Provides` them, versioned. Installing the new
packages with `dnf install ./*.rpm` or `apt install ./*.deb` removes the old
ones in the same transaction. A script that installs `s7-runtime` by name still
resolves, to `s7`.

## Build on the target distribution

From `s7l2/`, install build dependencies and run the native helper:

```sh
# Fedora 45
tools/install_deps_fedora.sh --native-packages --no-gui-tests
# Ubuntu 26.04 LTS (or use this installer on 26.10)
tools/install_deps_ubuntu.sh --native-packages --no-gui-tests

tools/linux/build_native_packages.sh
```

Only run the dependency installer for the current distribution. The helper uses
a Release build, `/usr`, required PortAudio/PipeWire/SoapySDR providers and both
frame codecs. Missing native dependencies are errors, including the FFmpeg and GStreamer
development files. It builds the analysis plugins
(`tools/build_analysis_plugins.sh`) and the media plugins
(`tools/linux/build_media_plugins.sh`: s7video and s7gstreamer) separately
against a staged SDK, then packages them through the main CPack configuration
without adding them to the main build. It then stages the `s7` package's files
and writes `native-dependencies.cmake` in the build directory, which cpack
reads; calling cpack directly without it is an error.

`S7_BUILD_JOBS=2` is the default memory limit. Use `--no-studio` for a complete
headless package build and `--test` to build/run the full configured CTest suite.
The native GUI regression suite is disabled by this helper; the package behavior
checks below are separate. Override directories with `--build-dir DIR` and
`--output-dir DIR`. Output defaults to `dist/native/fedora45/`,
`dist/native/ubuntu26.04/` or the corresponding distribution/version.

The `--native-packages` installer option adds `rpm-build`, `file` and Ninja on
Fedora, or `dpkg-dev`, `file` and Ninja on Ubuntu, independently of `--no-extras`.
It does not automatically build or install S7 packages.

## Container builds

With the source and QSchematic submodule present, the helper can install build
dependencies inside a container instead of on the host:

```sh
tools/linux/build_native_container.sh fedora:45
tools/linux/build_native_container.sh ubuntu:26.04
# Podman alternative:
S7_CONTAINER_ENGINE=podman tools/linux/build_native_container.sh fedora:45
```

The default engine is Docker. The container sees the checkout read-only and
writes only its dedicated build and output directories. Network access is needed
for distribution packages and the pinned GPDS FetchContent dependency. The
helper accepts `--no-studio` and `--test`. The container wrapper itself received
shell syntax/argument review; the qualification below used an equivalent
manually prepared Ubuntu build container and a native Fedora build.

## Install and check

Use the package manager so it resolves system dependencies. In the directory
containing the packages:

```sh
# Fedora: all packages
sudo dnf install ./*.rpm
# Headless only
sudo dnf install ./s7-0*.rpm
# Headless, without FFmpeg and GStreamer
sudo dnf install --setopt=install_weak_deps=False ./s7-0*.rpm

# Ubuntu: all packages
sudo apt install ./*.deb
# Headless only
sudo apt install ./s7_*.deb
# Headless, without FFmpeg and GStreamer
sudo apt install --no-install-recommends ./s7_*.deb
```

Run the commands for the target distribution, not both sets. The SDK package brings development tools; it is not
required to run schemas. Test certificates/private keys from the source's
runtime test directory are excluded from native packages; provision credentials
explicitly before using network examples.

The installed check script runs programs from a temporary working directory,
clears custom plugin/library paths, uses a temporary home and state directories,
and does not discover/open hardware:

```sh
python3 tools/linux/smoke_native_package.py /tmp/s7-native-headless-check
# s7 installed without recommended packages: the media failures must name the library
python3 tools/linux/smoke_native_package.py /tmp/s7-native-minimal-check --without-recommends
# With Studio and SDK packages installed:
python3 tools/linux/smoke_native_package.py /tmp/s7-native-full-check \
  --studio --sdk-source s7hardware/tests/sdk
```

The `s7` checks run hardware validation, the analysis examples, and BR-V
through the installed video plugin. GS-A1 and GS-V1 run the installed
GStreamer tools on the saved audio diagrams, BR-V and the GS-V2 camera
diagram fed by generated raw frames. They check samples and pixels against
independent calculations and exercise startup timeouts, cancellation and
missing elements. The checks also verify diagnostics for missing S7 media
plugins and that offline validation produces no media output. With
`--without-recommends`, the media entry points must name the missing FFmpeg
or GStreamer shared library.

`tools/linux/check_native_install.sh` runs these checks in fresh containers:
all packages (`fresh`), `s7` without recommended packages (`minimal`), and an
upgrade from an older package set (`upgrade`), which must remove the replaced
package names:

```sh
tools/linux/check_native_install.sh ubuntu:26.04 dist/native/ubuntu26.04 /tmp/s7-install-checks \
  --old-packages /path/to/v0.2.0-debs --studio-gstreamer
S7_CONTAINER_ENGINE=podman tools/linux/check_native_install.sh fedora:45 dist/native/fedora45 \
  /tmp/s7-install-checks --old-packages /path/to/v0.2.0-rpms
```

It mounts the smoke scripts, the small SDK fixture and the packages read-only.
The supplied media diagrams and fixtures come from the packages.
`--dry-run` prints the container commands.
The full check compiles an external provider/consumer against `/usr`, exercises
provider-module lifetime and cancellation, and confirms all three public
backends were compiled in without opening them.

With `--studio-gstreamer`, the fresh case also opens the installed GS-A1
diagram in Studio on Xvfb and invokes Run.
`studio-gstreamer.log` records the byte comparison of 480 synthetic stereo
frames.

Studio checks default to Qt's offscreen platform and null rendering backend.
They test installed QML imports, local runs, save/reopen and observation behavior;
they do not qualify desktop pixels, GPU rendering or physical devices.

## Layout, notices and provenance

Fedora uses `/usr/lib64`; Ubuntu uses the CMake-selected multiarch directory,
initially `/usr/lib/x86_64-linux-gnu`. Element plugins live under that directory's
`s7/plugins`. Runtime, CLI and Studio now search the configured installed library
directory, retaining the existing AppDir and Windows paths. Installed native
targets have no build-tree RPATH. Headers/CMake exports are separate from
versioned shared libraries.

System shared-library dependencies are calculated by RPM's dependency scanner
or `dpkg-shlibdeps`. QML imports, Qt platform/image plugins, fonts and SDK build
dependencies are declared explicitly. Vendor notices for QSchematic, GPDS,
tinyxml2, miniyaml and Tabler accompany Studio. Zstandard is linked statically,
so its installed distribution copyright/licence notice accompanies S7 as well.
Shared Qt/hardware libraries remain owned by their distribution packages.

The output includes `SHA256SUMS`, `source-files.sha256` and `build-info.json`.
These record artifact hashes, source revision/working-tree inventory, compiler
and installation settings, distribution identity and linked dependency source
package identities, including the static Zstandard archive's owner. Source
inventories include the QSchematic submodule; GPDS's pinned version is recorded
separately. A working-tree build is not represented as an unchanged release tag.
This inventory does not replace corresponding source distribution when packages
are published. No packages are uploaded by these helpers.

## GS-X development package check, 2026-12-14

Fedora 45 RPMs and Ubuntu 26.04 DEBs were built from the development tree
based on `c62932f0131d`, at the internal package version 0.2.1. Both builds
recorded the same source inventory (`b4cd8dc711c6fea5d2e0bf834d70845eba61485fd839ef5c66fb2ea85a4d3023`)
and all six package checksums verified. Each install case ran in a separate
container with synthetic media.

| Install case | Fedora 45 x86-64 | Ubuntu 26.04 amd64 |
| --- | --- | --- |
| Fresh, including installed GS-A1, GS-V1, BR-V and SDK | 33/33 passed | 33/33 passed |
| Studio Run on Xvfb | 480 stereo frames matched byte for byte | 480 stereo frames matched byte for byte |
| Minimal, without recommended media libraries | 20/20 passed | 20/20 passed |
| Upgrade from v0.2.0, with superseded package names removed | 30/30 passed | 30/30 passed |

The installed GS-V1 suite exercised the saved camera diagram with raw test
frames, including metadata capture, replay and a pixel comparison. Offline
validation created no output. The tests covered source stalls, cancellation,
missing S7 plugins and missing GStreamer elements. The minimal packages
reported missing GStreamer and FFmpeg libraries. A separately staged main
build without the GStreamer adapters validated the audio diagram offline
and reported `hardware backend unavailable: gstreamer` when run.

The installed Studio smoke uses the Run menu with the older Ubuntu
`xdotool` version, which sent Alt+F5 when asked to send F5. The 0.3.0 release
candidate still needs its own package and hardware runs.

## Three-package check, 0.2.1, 2026-12-05

Built with `tools/linux/build_native_packages.sh`: natively on the Fedora 45 VM
(GCC 16.2.1) and in an Ubuntu 26.04.1 container (GCC 15.2.0, via
`build_native_container.sh`). Installed with `tools/linux/check_native_install.sh`
in fresh `fedora:45` (podman) and `ubuntu:26.04` (Docker) containers; the
upgrade case started from the v0.2.0 release packages.

| Check | Fedora 45 x86-64 | Ubuntu 26.04 amd64 |
| --- | --- | --- |
| Packages and sizes | `s7` 5.9 MB, `s7-studio` 4.3 MB, `s7-devel` 0.1 MB | `s7` 9.3 MB, `s7-studio` 5.8 MB, `s7-dev` 0.1 MB |
| FFmpeg and GStreamer only recommended (package metadata) | Yes; no media library in `Requires` | Yes; no media library in `Depends` |
| `fresh`: all packages, installed checks incl. GS-A1, BR-V, Studio, SDK consumer | 28/28 passed | 28/28 passed |
| `minimal`: `s7` without recommended packages; 6 plugins load, failures name `libavcodec` and `libgstapp` | 14/14 passed | 14/14 passed |
| `upgrade`: six v0.2.0 packages → three 0.2.1 packages, replaced names removed | 25/25 passed | 25/25 passed |

On Ubuntu, apt leaves `s7-libs` and `s7-hardware` in the `rc` state (removed,
configuration files remain) after the upgrade, as for any removed package. No
desktop rendering, physical device or Ubuntu 26.10 run is claimed.

## Initial verification, 2026-11-17

| Check | Fedora 45 x86-64 | Ubuntu 26.04 amd64 |
| --- | --- | --- |
| Release build, Studio, three public hardware providers, LZ4/static Zstandard | Passed | Passed |
| Core, hardware adapters, configured plugin discovery and installed-SDK/plugin regressions | 17/17 passed | 17/17 passed |
| Native package set generated | Six RPMs | Six DEBs |
| Fresh dnf/apt installation of runtime/core without Qt | Passed; 5/5 installed checks | Passed; 5/5 installed checks |
| Full installed suite including external SDK build | 23/23 passed | 23/23 passed |
| Package removal with separately stored runtime state preserved | Passed | Passed (including purge) |

Both SDK packages explicitly depend on the compiler, CMake and `make`; the
external consumer succeeds without installing extra build tools by hand.

The user manually checked desktop rendering on 2026-11-16 and reported that it
looked fine. This provides manual rendering evidence alongside the automated
package behavior checks above.

No native Ubuntu 26.10 package run, version-upgrade check or physical device run
is claimed by this package verification pass.
