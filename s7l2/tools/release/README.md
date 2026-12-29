# Release artifacts

The 0.3.1 candidate workflow builds artifacts in three forms.

1. The existing Linux portable tarball, built with `tools/linux/package.sh`.
2. Native Fedora RPMs and Ubuntu DEBs, built and verified separately on each
   target distribution using the [native packaging workflow](../../docs/NATIVE_LINUX_PACKAGES.md).
3. The existing Windows portable ZIP, cross-built with Clang 22/MinGW and the
   MSYS2 UCRT64 sysroot. Windows includes PortAudio sound elements and excludes
   SDR; Linux retains sound and SDR. Numerical spectral/wavelet plugins remain
   available on both platforms.

Build and qualify the artifacts from one pinned commit. The collection command
accepts both portable builds and repeated native package directories. For the
0.3.1 source, collect the artifacts from the pinned checkout.

```sh
tools/release/make_release.sh 0.3.1 dist/release-0.3.1 \
  --linux-build build-release --windows-build build-win-release \
  --native-packages dist/native/fedora45 \
  --native-packages dist/native/ubuntu26.04
```

The resulting directory contains `s7studio-VERSION-linux-x86_64.tar.gz`,
`s7studio-VERSION-windows-x86_64.zip` and `native/<distribution>/` with RPM/DEB
files, existing provenance/checksums and verification records. Its top-level
`SHA256SUMS` covers both archives and all native binary packages. Relative output
directories are supported. An existing native output directory is rejected to
avoid mixing stale packages into a new collection.

The script collects local files and checksums for review. Record the commit and
verification results in the [0.3.1 work plan](../../docs/RELEASE_0.3.1_WORKPLAN.md)
before publishing the regular release. Use the
[release notes](../../docs/RELEASE_0.3.1_NOTES.md) for the release description.

## Numerical evidence for 0.3.1

On Linux, build the headless Release targets and the study trace executable using the
[research build instructions](../../../s7_numeric_correctness/README.md).
With the research Python dependencies available, run the focused check:

```sh
python3 -B tools/release/check_numerics.py --build-dir build-numeric-research \
  --mode quick --output /tmp/s7-031-quick
```

The output path must be new and outside the checkout. The command writes
`summary.json`, CTest logs, and raw traces. `--mode baseline` requires the
clean B0 worktree and records all five historical Gauss cases. Build the
`build-tests` target before `--mode full`, which runs the full configured
CTest suite and the numerical and sweep checks. Use `--mode gauss` for
the five F64 cases, the stiff endpoint and the focused regressions.
`--mode width` captures both harmonic widths at every planned rate and
checks that the duration sweep matches fresh standalone runs byte for byte.
`--mode nonlinear` scores the lifted pendulums, Duffing and Stuart–Landau
trajectories in both widths, the F128 stiff endpoint and the logistic controls.
`--mode sweeps` compares the six saved parameter sweeps with fresh runs and
reverse enumeration and saves recordings for Studio verification. See
the [0.3.1 work plan](../../docs/RELEASE_0.3.1_WORKPLAN.md) for the complete
qualification gates and the [results index](../../docs/NUMERICAL_RESULTS_INDEX.md)
for executed numerical checks.

## F128 registry inventory

Build and run the inventory check in a full headless or Studio build.
The tool registers core, I/O and network elements, including bundled schema
elements. The matrix records declared modes and small F128 and C128 array
factory specimens. Its reviews distinguish verified behavior from gaps and
pending tests.

```sh
cmake --build build-numeric-research --target s7_f128_registry
ctest --test-dir build-numeric-research -R '^s7_f128_registry_inventory$'
python3 -B tools/release/check_f128_registry.py --registry build-numeric-research/s7_f128_registry --refresh
```

Use `--refresh` after an intentional registry change. A changed declaration
returns its modes to review. Update [F128_COVERAGE.json](../../docs/F128_COVERAGE.json)
with the required widths, arithmetic or storage path, and test IDs for
each reviewed mode. Fixed-width roles also need a contract reference.
Use `--qualify --ctest-report <report.xml>` with CTest JUnit reports from the
candidate. Qualification fails for pending reviews, known gaps or missing
passing evidence. The normal inventory test checks registry drift while
the work is in progress.
