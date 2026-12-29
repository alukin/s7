# S7 (s7l2)

S7 is an open-source tool for researchers, scientists and engineers working
with signals, dynamic systems and distributed computation. It grows out of long
practical engineering experience and is inspired by MIT Professor William McC.
Siebert's *Circuits, Signals, and Systems*. The
[project introduction](../README.md) presents that inspiration, Skovoroda's
epigraph and acknowledgments with original book and paper references.
This page covers the C++ reference implementation, building and running it.

**Current source version: 0.3.1.** See the [0.3.1 release notes](docs/RELEASE_0.3.1_NOTES.md)
for parameter and sampling-rate sweeps, binary128 support and candidate
qualification. The published Linux and Windows downloads are in the
[0.3.0 preview release](https://github.com/alukin/s7/releases/tag/v0.3.0).

Use the [installation guide](docs/INSTALL.md) to choose a package, install
or extract it, and run a first diagram.

See the [complete examples index](examples/README.md) for all bundled diagrams
and their experiment guides. See [Studio screenshots](../screenshots/README.md)
for bundled examples with diagrams, recorded Scope results, Live
Oscilloscope views and spectrum analysis.

The current source includes [mathematical block symbols](docs/DIAGRAM_SYMBOLS.md),
separate forward/backward Euler elements and expanded offline integrator help.

S7 is a platform for constructing, executing, and observing distributed causal systems: a schema of elements and connections is validated, compiled into an executable graph, and stepped by a headless runtime. Studio is an optional GUI client.

The project is in pre-MVP development. Backward compatibility of APIs, file formats, and protocols is not maintained yet.

Local experiments run on **Studio's embedded node**, built from the headless
node's code (ADR-030): draw a model, choose initial conditions and a rate, run
it, and inspect plots or recordings. A separate service is unnecessary for
local runs. Headless execution, device-paced sound and SDR workflows, and
distributed graphs have their own explicit owners and qualification
records. See the [0.3.1 qualification ledger](docs/RELEASE_0.3.1_WORKPLAN.md)
and [numerical results index](docs/NUMERICAL_RESULTS_INDEX.md) for the
tested numerical and sweep configurations.

Documentation map: `docs/INDEX.md`; the language-neutral documentation (model, architecture, protocols) is in `../doc/README.md`. Unsolved problems and open design decisions: `docs/OPEN_PROBLEMS.md`.

## Repository layout

| Module | Content |
|---|---|
| `s7core/` | Element model, built-in elements, schema (incl. nested schemas with exposed ports), validation, compiler, `NodeRuntime`, element registry and metadata, schema-library loader |
| `s7io/` | File source/sink elements (compact binary, gnuplot text) |
| `s7hardware/` | Public hardware I/O SDK, explicit device-paced run owner, external providers and `s7hw` runner |
| `s7audio/` | Independent PortAudio and native PipeWire sound sources/sinks |
| `s7sdr/` | Common SDR sources/sinks and optional public SoapySDR provider |
| `s7gstreamer/` | Separately built GStreamer audio and whole-frame video adapters for saved graphs |
| `s7video/` | Separately built packed-frame processing, FFmpeg codec elements and frame recording tools |
| `s7transport/` | Transport abstraction: in-memory backend and Boost.Beast WebSocket/TLS backend, wire format v1 and lossless stream protocol |
| `s7net/` | `NetSink` / `NetSource` elements bound to the runtime transport endpoint |
| `s7observe/` | Read-only output sampling (`ObservationService`) |
| `s7runtime/` | Headless runtime executable: JSON schema loader, plugin loader, node identity, control-plane MVP |
| `s7noise/` | Example plugin: white and pink noise sources |
| `s7spectral/` | Reference third-party plugin (FFT), built out of tree against the installed SDK by `ctest -R s7spectral_sdk_smoke` |
| `s7studio/` | Qt6 Studio: diagram editor, element library, embedded node (the headless node's code, ADR-030), observation viewers (Scope, Phase Portrait, 3D trajectory) on Qt Graphs and Qt Quick 3D, headless node discovery |
| `s7ctl/` | CLI: check a diagram offline, deploy it to its nodes, read a node's deployed configuration and stream status, recover a stream |
| `s7tests/` | Numerical/reference and diagram-runner tests; module smoke tests live in `<module>/tests/`; the two-node integration driver currently lives in `tools/` |
| `external/` | Vendor code (QSchematic) — do not modify |

## Implemented

- Element model with exactly typed ports: 27 signal types (integers I8–U128 including 12-bit, F16–F128, complex floating and integer types including 12-bit I/Q for SDR), stored natively (C++26), inferred from connections, converted only by an explicit `Convert` element; generic arithmetic, filter, integrator, oscillator, file I/O and network elements. Parameters are checked against each element's declaration.
- Validation before execution: port indices and types, single driver per input, every input connected, cycles must contain causal memory.
- Compilation to an executable graph with instance UUIDs; elements with direct feedthrough (stateful or not) run in causal order; causal-memory elements (`Delay`, `PreviousValue`) publish their outputs one step later.
- Nested schemas as elements with exposed inputs/outputs; schema-backed element libraries (`.json`, `.s7library`, `.gz`).
- Element registry with metadata; C ABI plugins loaded at startup.
- Runtime JSON schema loading, WebSocket server/client with mTLS, certificate-bound node identity, control protocol (`../doc/S7_Control_Protocol_MVP.md`): node information and peers, deployment prepare/commit/abort/list authorized by the pinned Studio certificate, chunked configuration transfer, stream status and recovery; the active deployment survives restarts.
- Lossless typed data streams between nodes (`../doc/S7_Network_Wire_Protocol_v1.md`): exactly once and in order while both processes run, backpressure, faults reported and recoverable, each stream bound to its producer and consumer nodes, timestamp profiles.
- Diagrams deployed across nodes: elements placed on nodes, explicit network boundaries between them (`NetSink` / `NetSource`, `NetFrameSink` / `NetFrameSource`, `NetArraySink` / `NetArraySource`, paired by `stream_id`), each node running its part (Studio Run > Deploy to Nodes, `s7ctl deploy`). Studio's Insert Network Boundary and `s7ctl insert-boundaries` place a pair on a wire between nodes; deployment never inserts one.
- Conformance data for other implementations of both protocols (`s7transport/tests/fixtures/`, `s7runtime/tests/fixtures/`), with a second wire decoder in Python.
- Studio diagram editing with mathematical primitive symbols, element library, parameter dialogs, local runs with recorded Scope, Live Oscilloscope, Phase Portrait and 3D trajectory views, diagram/schema/library files, headless node discovery with certificate-based trust.

## Not implemented yet

- Snapshots/restore, dynamic probe subscriptions, remote observation streams.
- `NetRuntime`, general dynamic/multi-rate distributed scheduling, coherence domains.
- `SOURCE_TIME` on streams (needs source elements that know their acquisition time), relaying streams through other nodes.
- Recovering stream data across a process crash (a crash faults the stream; recovery continues without the lost data).

Simulation follows an **analog-computer approach**: explicit networks of local
integrators and function/state blocks. Independent RK4 and other solvers are
allowed as test references. See [simulation semantics](docs/SIMULATION_MODEL.md).
The [integrator guide](docs/INTEGRATORS.md) explains separate forward/backward
Euler blocks, trapezoidal integration, explicit delay realizations and s/z plane
mappings, with [Siebert and MIT references](docs/INTEGRATOR_REFERENCES.md).
Initial single-rate distributed static scheduling is implemented; see its
[contract, verification and limits](docs/DISTRIBUTED_CAUSAL_SCHEDULE.md).

## Build

Install dependencies with `tools/install_deps_ubuntu.sh` (Ubuntu 26.04 LTS or
26.10) or `tools/install_deps_fedora.sh` (Fedora 45). The default includes Studio,
its GUI test tools, audio/SoapySDR providers, FFTW and frame-compression libraries.
Use `--no-studio` for headless development; see the
[dependency guide](docs/BUILD_DEPENDENCIES.md) for other options and validation.
Windows binaries are cross-built on Linux
([Windows build guide](docs/WINDOWS_BUILD.md)).

The Windows portable build includes PortAudio sound elements and excludes SDR;
Linux retains sound and SDR. The [packaging workflow](tools/release/README.md)
describes how the release artifacts are assembled.

For native Fedora RPMs and Ubuntu DEBs, see the
[native Linux packaging guide](docs/NATIVE_LINUX_PACKAGES.md). The
headless `s7` package includes runtime, hardware and media tools, and
analysis plugins. Studio and the development SDK are separate packages.

```bash
cmake -S . -B build                       # add -DS7_BUILD_STUDIO=OFF to skip Qt
cmake --build build --parallel 2

# Optional: build and run tests
cmake --build build --target build-tests --parallel 2
ctest --test-dir build --output-on-failure
```

The normal build excludes test binaries. Build `build-tests` before running CTest,
or build an individual test with `cmake --build build --target <test-target>`.

Sanitizer and strict-warning builds use their own build directory:
`cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DS7_SANITIZE=address,undefined`
(or `-DS7_SANITIZE=thread`), and `-DS7_WARNINGS_AS_ERRORS=ON` turns project
warnings into errors (GCC/Clang `-Wall -Wextra -Wpedantic`, on every first-party
target and test).

Sound and SDR integration has a separate [hardware I/O guide](docs/HARDWARE_IO.md).
Backend switches `S7_PORTAUDIO`, `S7_PIPEWIRE`, `S7_SOAPYSDR` accept `AUTO` (default),
`ON` (required), or `OFF` (no dependency). `build_for_linux` explicitly enables
all three. Use `--no-hardware` for a simulation-only build. Loading element
plugins and checking schemas do not activate hardware. Use an explicit
`s7hw --run` or **Run** in Studio for its supported local device profiles.
The [hardware I/O guide](docs/HARDWARE_IO.md) describes rate domains, device
ownership and the separate SDR transmit entry point.

Or use the scripts in the project root (`--help` on each): `./build_for_linux [--release] [--no-studio] [--no-hardware] [--test]` and `./run_on_linux [<program> [args...]]` (program `s7studio`, `s7runtime` or `s7ctl`).

Windows binaries are cross-built on Linux with Clang and tested under Wine: `./build_for_windows [--test] [--package]` and `./run_on_wine [<program> [args...]]`; details in `docs/WINDOWS_BUILD.md`.

## Run

```bash
./build/s7runtime/s7runtime --help
./build/s7runtime/s7runtime --schema s7runtime/examples/schema_oscillator_gnuplot.json
./build/s7runtime/s7runtime --schema s7runtime/examples/schema_minimal.json --serve-seconds 10
./build/s7runtime/s7runtime --plugin-dir build/s7noise --library s7runtime/examples/schema_library_demo.json --schema <schema.json>
./build/s7studio/s7studio
```

Runtime schema examples are in `s7runtime/examples/`. A `simulation` block runs the startup schema for `periods * model_time_rate / frequency_hz` steps. A restored deployment takes precedence over the startup simulation. The schema's `dt` sets the model-time rate when present. Startup falls back to `simulation.sample_rate_hz` or `execution.step_rate_hz`.

### Local parameter and sampling-rate sweeps

```bash
./build/s7runtime/s7runtime simulate --schema examples/sweeps/first-order-pid.s7diagram \
  --duration 12 --sweep 'controller:kp=[0.6,1.2,1.8]' --sweep 'controller:ki=[1,2,3]' \
  --sweep-file pid.s7sweep

./build/s7runtime/s7runtime simulate --schema examples/sweeps/oscillator-rate.s7diagram \
  --diagram-sweep --duration 2 --sweep-file oscillator-rate.s7sweep
```

In Studio, choose **File → Open Sweep Results…** for time traces, 2D
response curves, or 3D response surfaces. The compact file retains the
parameter settings, model rates and native typed samples for all runs.
For exchange with external tools, use CSV output:

```bash
./build/s7runtime/s7runtime simulate --schema examples/control/first_order_pid.s7diagram \
  --steps 12000 --sweep 'controller:kp=[0.6,1.2,1.8]' > pid.csv
python3 tools/analyze_sweep.py pid.csv --signal output --reference reference \
  --window 6.001 12 --metric rmse --view curve --x controller:kp --plot pid.png
```

`simulate` runs a finite local graph with the built-in elements and any schema
libraries passed with `--library`. It uses the schema's `dt` or the graph's
common rate. Choose `--duration` in seconds or `--steps` for a fixed count.
Use `--rates '[10,20,40]'` for a rate axis, or `--dt` for a single outer
time step. Use `--set` for a fixed override or repeat `--sweep` for a
Cartesian grid. `--diagram-sweep` reads saved axes. Override addresses
are `element:parameter`, with paths such as `subsystem/gain:factor` for
children of embedded schemas. A wire continues to drive a connected input
when a fixed input setting is overridden.

Saved probes supply column names. Repeat `--probe element:port` to select
outputs explicitly, including flattened paths such as `subsystem/gain:0`.
CSV rows include the run number, completed step, model time in seconds, and
the parameter values supplied for that run. Supported scalar probe types
include signed and unsigned integers and F16, F32, F64, F128 and their complex forms, with separate
real and imaginary columns for complex probes. If a run fails, the command
exits nonzero and rows already written remain in the output. Check the exit
status before analyzing a sweep. See the [sweep experiments](examples/sweeps/README.md)
for plots and estimators. The analysis tool uses standard-library Python for
CSV summaries and Matplotlib for plot files. Installed packages place it under
`share/s7/tools/`.

For a wired signal, set **RecordingSink → format** to `csv` to record one
F64, C64, F128 or C128 signal. The file starts with `#` metadata lines for the rate and
signal type, followed by a CSV header and zero-based sample indices. Use
`RecordedSource` with `format: "csv"` to replay it.

For a source build dedicated to local experiments, configure and build with:

```bash
cmake -S . -B build-local -DS7_LOCAL_ONLY=ON
cmake --build build-local --target s7runtime --parallel
```

This profile needs the S7 compiler, Boost.JSON and zlib. It builds the local
runtime and core SDK without Qt, OpenSSL, transport or hardware backends.

### Runtime service

While serving (`--serve-forever` or `--serve-seconds`), a clock-paced startup graph steps at `execution.step_rate_hz` (also set by `--step-rate <hz>`). A completed device simulation leaves the node serving and waiting for a new deployment. A deployed diagram with a model-time step `dt` uses a UTC grid, with one step every `dt` and the same start time on all nodes. SIGINT and SIGTERM stop stepping. For two local nodes discovered by Studio, see [Local headless nodes](docs/LOCAL_HEADLESS_NODES_DEMO.md).

Nodes expect NTP-synchronized clocks: a node reports its clock state in `NODE_INFO`, and diagrams are deployed only to nodes whose worst-case clock error is within their bound (`"clock": { "max_error_ms": 250 }` in the node's schema; `"assume_synchronized": true` for tests).

Runtime state (node identity, peer cache, active deployment) is stored in the directory given by `--state-dir` (default `~/.s7runtime/default-node`, for single-node development); each node needs its own, and the runtime locks it while running. With a TLS certificate, the node UUID comes from its SAN URI `spiffe://s7/node/<node_uuid>`.

## License

The runtime and the plugin SDK (`s7core`, `s7io`, `s7observe`, `s7net`, `s7transport`, `s7runtime`, `s7noise`, `s7hardware`, `s7audio`, `s7sdr`) are LGPL-3.0-or-later; Studio and `s7ctl` are GPL-3.0-or-later with a permission to load plugins under any licence; tests and tools are GPL-3.0-or-later. Examples are CC0-1.0, `s7spectral` is MIT-0, and documentation is CC-BY-4.0. See [`../LICENSING.md`](../LICENSING.md).
