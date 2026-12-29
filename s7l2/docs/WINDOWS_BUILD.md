# Building S7 for Windows

The Windows 0.3.1 build profile includes PortAudio sound elements and excludes SDR
elements/providers (`S7_BUILD_SDR=OFF`, `S7_PORTAUDIO=ON`, `S7_PIPEWIRE=OFF`,
`S7_SOAPYSDR=OFF`). Linux retains sound and SDR. The Windows artifact remains a
portable folder/ZIP built by the existing cross-build workflow. The earlier
hardware research records broader feasibility;
the release profile selects sound only.

S7 builds 64-bit Windows binaries on Linux (Ubuntu 26.04 or Fedora 45): Clang 22
cross-compiles for MinGW-w64 (UCRT) against libstdc++ and MSYS2 UCRT64 dependencies, including nghttp2 for the network transport.
Regression tests run under Wine; the target is Windows 10 or later. Cross-builds
and Wine tests need no Windows machine; native device/desktop qualification uses
Windows.
See the [0.3.1 release evidence](RELEASE_0.3.1_WORKPLAN.md#published-release-9e36387)
for Wine, relocation and F128 recording checks.

In short, from the project root: `./build_for_windows --test` (fetches the sysroot on the first run, builds in `build-win/`, runs the tests), `./run_on_wine s7studio`, and `./build_for_windows --package` for `dist/s7-windows/`. The rest of this page is what these scripts do.

## Setup (once)

```bash
tools/install_deps_ubuntu.sh --windows      # clang-22, lld-22, llvm-22, wine, zstd (and the Linux build's deps)
tools/windows/fetch_msys2_sysroot.py        # ~150 MB into ~/.cache/s7/msys2-ucrt64
```

The fetch script downloads the MSYS2 UCRT64 packages S7 needs (mingw-w64 CRT and headers, GCC's libstdc++ and runtime DLLs, Boost, OpenSSL, zlib, Qt6 with Qt Quick, Qt Graphs and Qt Quick 3D, FFTW) and everything they depend on, checks their SHA-256 sums against the repository database and unpacks them into one sysroot. Studio uses double-precision FFTW for spectrum analysis; the separate `s7spectral` plugin uses single precision. `--no-studio` skips Qt; FFTW is skipped only when both `--no-studio` and `--no-spectral` are selected. Another directory can be given as an argument (then pass `-DS7_MINGW_SYSROOT=<dir>` to CMake). MSYS2 is a rolling distribution: rerunning the script updates the sysroot to the packages it ships now.

The sysroot now also includes PortAudio, LZ4 and Zstandard. The wrapper refreshes
an existing sysroot when required sound/compression development files are absent.
On Fedora 45, `sudo dnf install clang22 llvm22 lld22 wine zstd` supplies the
versioned tools alongside Clang 23. The wrapper uses Fedora's host Qt tools
under `/usr/lib64/qt6`; native Studio development dependencies supply those tools.

## Build and test

```bash
cmake -S . -B build-win -G Ninja --toolchain cmake/toolchains/x86_64-w64-mingw32-clang.cmake \
  -DS7_BUILD_SDR=OFF -DS7_PORTAUDIO=ON -DS7_PIPEWIRE=OFF
cmake --build build-win

# Optional: build and run tests under Wine
cmake --build build-win --target build-tests --parallel
ctest --test-dir build-win --output-on-failure
```

Release builds retain assertions in test executables through the project's `s7_add_test_executable` helper. Configure the package build with `-B build-win-release -DCMAKE_BUILD_TYPE=Release` and build `build-tests` before running CTest.

`-DS7_BUILD_STUDIO=OFF` builds without Qt. The toolchain file's cache variables: `S7_MINGW_SYSROOT` (the sysroot), `S7_LLVM_SUFFIX` (`-22`: the tools are `clang++-22`, `llvm-objdump-22`, ...), `S7_QT_HOST_PATH` (`/usr`: the host Qt whose moc, uic and rcc generate code for the Windows Qt).

ctest runs every test program under Wine through `build-win/wine-run.sh`, which puts the build's DLL directories and the sysroot's `bin/` on `WINEPATH`. The Wine prefix is `build-win/wine-prefix`, created on the first run. The shell-script tests get the runner as `S7_RUN` (see `S7_SCRIPT_TEST_ENV` in `CMakeLists.txt`). To run a program by hand: `build-win/wine-run.sh build-win/s7runtime/s7runtime.exe --help`.

The wrapper defaults to two compile/test jobs; change this with `S7_BUILD_JOBS`.
`./run_on_wine --release s7hw --check examples/hardware/portaudio_playback.json`
checks the sound graph without opening a device. `--package` also builds the
separate spectral/wavelet plugins against the installed SDK. These numerical
analysis plugins are independent of SDR device support and remain included.

## Package

```bash
tools/windows/package.sh build-win-release dist/s7-windows
```

The directory holds `s7runtime.exe`, `s7ctl.exe`, `s7studio.exe`, `libs7core.dll`, `plugins/libs7noise.dll`, Qt's `platforms/` and `styles/` plugins, the QML modules Studio's viewers import (`qml/`: QtQml, QtQuick, QtGraphs, QtQuick3D, without the submodules they do not use) with a `qt.conf` pointing Qt at them, `examples/`, and every DLL these import from the sysroot (found with `llvm-objdump`); the build's own modules are stripped. Copy or zip it to a Windows machine. Start the programs in that directory (Explorer does for `s7studio.exe`), so that they find `./plugins`.

The bundle also contains `s7hw.exe`, `libs7hardware.dll`, `libs7audio.dll`,
`libportaudio.dll`, `plugins/libs7audio-elements.dll`, analysis plugins and
PortAudio examples under `share/s7/examples/hardware`. SDR libraries/plugins
and the SDR receive example are omitted. `build-profile.json` records provider
options. For a relocated check with no build/sysroot DLL search path:

```sh
python3 tools/windows/smoke_package.py dist/s7-windows /tmp/s7-windows-installed-check
```

The check uses an isolated Wine prefix and verifies sound-element discovery,
SDR rejection, offline sound graphs and existing Studio/analysis workflows.
It does not open a sound device or qualify native Windows audio/desktop rendering.

On Windows:

- The default state directory is `%USERPROFILE%\.s7runtime\default-node`; `~/.s7/plugins` is `%USERPROFILE%\.s7\plugins`. There is no `/opt/s7/plugins`. Plugins are `libs7*.dll` or `s7*.dll`.
- Windows reports no error bound for its clock, so a node never counts as NTP-synchronized (`read_kernel_sync`): give its schema `"clock": { "assume_synchronized": true }` to deploy diagrams across nodes.
- Ctrl+C stops `s7runtime` cleanly; Windows has no SIGTERM.

## How the port works

Platform code is behind `s7core/include/s7/platform.hpp` (POSIX and Windows implementations in `s7core/src/platform.cpp`): crash-safe file replacement (`write_file_atomically`: `FlushFileBuffers` and `MoveFileExW` on Windows, which has no directory sync), the state-directory lock (`FileLock`: a file opened without sharing on Windows, `flock` on POSIX), the home directory, and loading plugins (`LoadLibraryExW` with the plugin's directory on the DLL search path, so a plugin finds the DLLs next to it). Elsewhere `#if defined(_WIN32)` covers the clock state (`s7transport/src/clock_sync.cpp`) and a test's interface lookup.

Why each piece of the toolchain is as it is:

- **Clang, not MinGW GCC.** Ubuntu's MinGW GCC is 13; S7 needs GCC 15 or Clang 22. Clang uses the libstdc++ 16 of the MSYS2 sysroot (not libc++, which has no `<stdfloat>`) and lld. Clang's driver does not link winpthreads, which libstdc++ calls from inline code, so the toolchain file adds `-lpthread`.
- **`__float128` across the Clang/GCC boundary.** On Win64 both compilers pass `__float128` arguments by reference, but Clang returns a `__float128` in XMM0 while GCC returns it through a hidden pointer. Code that GCC compiled therefore cannot simply be called with Clang's convention:
  - libquadmath (the F128 math: `sinq`, `ldexpq`, ...): `s7/float_types.hpp` declares those functions with GCC's convention spelled out.
  - libgcc's soft-float routines that return `__float128` (`__addtf3`, `__extenddftf2`, `__floatditf`, ...), which Clang calls for every F128 operation: `s7core/src/windows_f128_abi.cpp` replaces them in every module that links s7core (the `s7_f128_abi` library), forwarding to libgcc with GCC's convention. Routines that return anything else (comparisons, conversions from F128) are compatible.
  `s7core_signal_types_smoke` exercises each of these at run time; it is the test that fails if a new GCC or Clang changes either convention.
- **DLLs.** MinGW exports every symbol of a DLL that marks none for export, so `libs7core.dll` and plugins need no export macros; the `s7_f128_abi` symbols are excluded (`--exclude-symbols`), each module keeps its own. Boost is linked as DLLs so that the executables, `libs7core.dll` and plugins share one Boost.JSON.
- **Qt.** MSYS2's Qt is a native Windows build: its moc, uic and rcc are Windows programs. `CMakeLists.txt` points the `Qt6::moc`/`uic`/`rcc` targets at the host Qt's tools (Ubuntu's Qt 6.10 generates code for MSYS2's Qt 6.11; `QT_NO_PACKAGE_VERSION_CHECK`). Studio's QML scenes are plain Qt resources (rcc), so no other host Qt tool is needed. Under Wine the Studio tests use the offscreen platform and Qt's null RHI (`QSG_RHI_BACKEND=null`) with no display: Qt Quick, Qt Graphs and Qt Quick 3D otherwise render through Direct3D 11 in wined3d, which opens real windows that can hang on a desktop and crashes under Xvfb. They check behavior, not pixels; check the viewers' rendering on Windows itself.
- **UTF-8 arguments and paths.** Every executable of the tree embeds `cmake/windows/s7.manifest` (`cmake/WindowsManifest.cmake`), whose `activeCodePage` is UTF-8. On Windows 10 1903 and later, `argv`, narrow `fopen`/`ifstream` and the narrow-to-`std::filesystem::path` conversion are then UTF-8 as on Linux; without it, a path outside the ANSI code page was best-fit replaced and one inside it was refused by `std::filesystem` (GitHub issue #29). Older Windows ignores the setting. `s7core_utf8_arguments` checks it with a Cyrillic, Latin-1 and CJK argument. A new program needs nothing: the manifest is added to every executable target after configuration.
- **Wine.** `wine-run.sh` disables `winedbg`, so a crashing test fails instead of waiting in the debugger. Windows programs write `\r\n` to stdout; the shell-script tests strip the `\r` before matching lines.
- **Headless Wine environment.** Headless tests use a separate `wine-prefix-headless` by default. Fedora 45 Wine filters `QT_*` variables from the Unix environment, so the wrapper sets `QT_QPA_PLATFORM=offscreen` inside that test prefix's Windows environment. Interactive runs keep their own prefix. The Windows bundle includes Qt's offscreen platform plugin for installed-package checks as well as the normal Windows platform plugin.
- **Offscreen fonts.** Qt's offscreen font database uses an explicit DejaVu font directory. The headless wrapper and installed-package check configure `QT_QPA_FONTDIR` inside their isolated Wine prefixes using the host's Fedora/Ubuntu DejaVu directory. This keeps coefficients and summing signs visible in rendering regressions. Normal Windows desktop runs use their Windows fonts.
- **Compiler ABI.** Windows builds require Clang 22. Clang 23 changes the F128 calling convention and cannot use the current Clang 22/libgcc adapter; configuration rejects it. Build third-party Windows plugins with the same compiler as the installed SDK.
- **Casts across DLLs.** MinGW gives each executable and DLL its own copy of an inline class's vtable, while optimized Clang turns `dynamic_cast` to a `final` class into one vtable-pointer comparison. A cast in one module of an object made in another then fails, only in optimized builds: in the first `v0.2.0-rc1` Windows Release build (`332a170`, before the tag moved) the schedule planner kept nested-schema ports and every feedback deployment was refused. `s7core` therefore passes `-fno-assume-unique-vtables` as a public compile option on Windows Clang, so every module that links it, SDK plugins included, keeps exact casts.
- **Portable viewer dependencies.** The bundle includes Qt's SVG icon plugins and, when present, Qt 6.12's `QtGraphs2D` implementation module. Its plugin and `Qt6Graphs2DImpl.dll` are required by the 2D viewers even though the application imports `QtGraphs`.
- **Third-party plugins.** `s7spectral_sdk_smoke` builds s7spectral against the installed SDK with the same toolchain file; a plugin built out of tree for Windows does the same (`--toolchain ... -Ds7core_DIR=<sdk>/lib/cmake/s7core`, since a cross build finds packages only inside the sysroot).

## Sound-only build verification, 2026-11-17

Observed host: Fedora 45, Clang 22.1.8 and Wine 11.21. The exact MSYS2 package
inventory is included in the portable bundle's `build-profile.json`; deployed
binary hashes and dependency archive identities are under `licenses/`.

| Check | Result |
| --- | --- |
| Release Studio/runtime/CLI/sound build; PortAudio ON, SDR/PipeWire/SoapySDR OFF | Passed |
| Complete configured Windows CTest suite under Wine | 112/112 passed |
| Relocated portable bundle with no build/sysroot DLL search path | 21/21 checks passed |
| Windows installed hardware SDK and external fake provider | Passed within CTest |
| Linux focused core/hardware/plugin/SDK regressions, SDR retained | 17/17 passed |
| Windows ZIP binary hashes versus the tested portable folder | All 101 PE files matched |

The DLL loader searches the plugin's directory and the application's default
DLL directories. A dedicated regression loads a nested plugin whose additional
dependency is beside the executable. Build-directory test fixtures stage their
external dependencies beside the plugin. The relocated check confirms that
AudioSource is available in Studio and that SdrSource is rejected.

Wine's offscreen Qt tests use DejaVu fonts. The two short Studio control tests
run separately from GUI tests in their shared Wine prefix. These are test-host
settings; the portable application uses the normal Windows platform plugin and
Windows fonts. No physical sound stream was opened, and native Windows audio
or desktop/GPU qualification is not claimed. The local preview retains the
current project version; it does not publish the next release.
