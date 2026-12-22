# SF08 independent review for S7 0.4.0

**Recommendation — GO for compiler development within the declared subset.** The maintainer owns the SF09 decision. I found no blocking contradiction or unresolved critical reproduction failure. The evidence supports using the pinned interpreter and independent oracles as references. Compiler equivalence remains to be demonstrated.

Reviewer: ChatGPT (Codex), independent review session, 2026-12-22. No authorship of the reviewed changes. The reference checkout remained unchanged. The maintainer subsequently recorded the [SF09 GO decision](SCIENTIFIC_FOUNDATIONS_EVIDENCE.md#sf09-compiler-entry-assessment).

- Tested source: [06f755328bd03255f2a27ca5c227f3ef56dc1830](https://github.com/alukin/s7/tree/06f755328bd03255f2a27ca5c227f3ef56dc1830), clean detached checkout.
- Packet: [adba9b7eefa36617d746c2bcd41174390a89c71d](https://github.com/alukin/s7/tree/adba9b7eefa36617d746c2bcd41174390a89c71d). Only EVIDENCE and DIFFERENTIAL differ from the source tree. I reviewed those and the packet versions of doc/S7_Formal_Model.md and s7l2/docs/SCIENTIFIC_FOUNDATIONS_PREDICTIONS.md.
- Debian 13 x86-64, Linux 6.18.64, GCC C++ 15.3.0-8 with matching libstdc++, C compiler GCC 14.2, Boost 1.83, CMake 4.5.1, Ninja 1.13.2, Python 3.12.16 and mpmath 1.3.0. Release, Studio disabled, GNU C++26, `-O3 -DNDEBUG`. The C++ test targets re-enable assertions with `-UNDEBUG`. CMake reported LZ4 unavailable. No live provider or physical device used.

## Reproduction record

| Run | Passed | Failed | Skipped |
|---|---:|---:|---:|
| Clean critical set, 21 distinct CTests | 21 | 0 | 0 |
| Disposable runtime with intentional publication leak, two direct invocations | 0 | 2 expected | 0 |
| Restored and rebuilt disposable runtime | 2 | 0 | 0 |
| Same clean critical set repeated after restoration | 21 | 0 | 0 |

No requested critical check pending. The 228-test result belongs to the author. I selected the union of the SF04, SF06 and SF07 commands plus nested schema bindings, array nesting and array rollback. I did not repeat the entire suite, bench measurements or SDK matrices. The two manual BR-A exports are additional checks. No untracked or tracked changes remained in either source tree.

| File or check | Expected | Observed | Smallest action |
|---|---|---|---|
| Formal model, lines 485–497 | Only external inputs and old publications are known before direct evaluation | Proof is sound under its assumptions. One sentence can suggest all inputs to memories are already known. | Clarify the wording as detailed below. |
| local_conformance_ab / ba | Exact reads, candidates and five publications in each order | Both direct peers and delays matched. LR and RL branch cases, invalid order, restart and isolation passed. | Retain both fixtures. |
| runtime.cpp:672–676 | Suppressing only activation zero's restore must expose the first bad read | AB step 2 B read 0 instead of 1. BA step 1 A read −1 instead of 0. Both exited 1. Source restored byte for byte, both exited 0. | No code fix. Preserve the negative control. |
| nested_flattening, nested_schema_bindings, causal_order, core, step_rollback and array tests | Preserve inline trace, reject invalid paths and restore supported fault boundaries | Mixed direct/delayed paths, nested and inline checks, validation, failure and retry cases passed. | Keep rollback claims scoped. |
| coupled_integration_smoke.cpp:99–119 and trapezoid_smoke | Trials leave the published derivative intact and advance the independent counter once per step | Both methods passed isolation, failure and supported retry checks. | No change. |
| LC scope wiring | v should identify voltage if interpreted physically | Scope reads y. Prediction sheet and harness correctly distinguish x and y. | Relabel in a later fixture revision. Preserve SF08 hash. |
| gauss_predictions_smoke.cpp | Positive LC lag and RC bias at coarse rates, correct signs and error intervals | All matched. Sign reversal produced wrong states at step 2 and RC power +1 W at step 1. | No threshold changes. |
| gauss_saved_profiles | Two 10,000-step profiles and exact 1,001-sample prefixes including residuals | Both matched. Model time 10,000,000,000 ns, physical time 9,999,000,000 ns. | Keep both time labels. |
| s7hardware/tests/audio_capture_replay.py | 11 exact indexed F32 outputs L[n−1] − R[n]/2, L[−1]=0.25 | Both independent exports matched all values and the SF07 hash, with zero playback frames. | Retain the synthetic label. |

## Numerical results

The following order intervals come from independent stage solves and endpoint error propagation. The lower endpoint uses the lower coarse gap divided by the upper fine gap, and conversely for the upper endpoint.

| Observable and rates (Hz) | Ideal order | Measured | Allowed interval (rounded) |
|---|---:|---:|---:|
| LC phase 5 → 10 | 3.997420 | 3.997420 | 3.997291–3.997549 |
| LC phase 10 → 20 | 3.999356 | 3.999356 | 3.995240–4.003482 |
| RC voltage 5 → 10 | 4.002574 | 4.002574 | 4.002399–4.002749 |
| RC voltage 10 → 20 | 4.000644 | 4.000746 | 3.995055–4.006254 |

The 20 Hz RC case has the largest normalized residual, 0.940688 ≤ 1. Its voltage bias was 3.19364664e−9 V against ideal 3.19387315e−9 V. The 2.2651e−13 V difference fits B₂₀ = 1.202e−11 V and explains the small order shift. At 1 kHz and 1 s the measured lag was 2.84268e−15 rad and the bias 1.23367e−15 V. Do not use that pair as evidence for or against fourth order.

| Saved run | Final publication | Discrete maximum / RMS | Continuous maximum / RMS | Max normalized residual |
|---|---|---|---|---:|
| LC | (−0.8396151305609, −0.5431817674896) | 3.427e−15 / 1.693e−15 | 1.257e−14 / 8.098e−15 | 8.389e−5 |
| RC | 4.544535239978e−5 V | 1.588e−15 / 3.147e−16 V | 2.063e−15 / 4.927e−16 V | 6.267e−5 |

LC normalized energy drift peaked at 5.8865e−15 and phase error against the rotation at 2.3481e−15 rad. RC remained positive and decreasing. Final capacitor power was −2.06528e−9 W with zero measured balance error. All 28 LC/RC summary lines agreed across my two runs. The packet's reported results agree to the precision shown.

The 48 kHz BR-A exports had SHA-256 8c7e4ea053133b27f95735d92970e8a351a2f079962137f38113fa770440c0d4. Their values were 0.375, 0.4375, −1, 0.5, −0.125, 0.5, −0.25, 0.125, 0.75, −0.75, 0. This verifies digital processing on the fixture. Accepted H8 evidence remains limited to its historical preview profiles. Independent experimental LC/RC accuracy, analog gain, phase, absolute timing and general hardware behavior remain unvalidated.

## What the proof establishes

**SF02–03 · doc/S7_Formal_Model.md, lines 318–343 and 381–567.** I expected a proof conditional on successful execution. The document separates existence from uniqueness. Finite acyclicity supplies an evaluation order. It takes defined initialization, one compatible driver or fixed boundary value per required input, terminating reachable transitions, resources and a successful commit to turn this into an actual prefix. Validation alone cannot guarantee completion.

At fixed index n the external inputs and old memory publications are known. Induct on direct graph depth. Every direct instance, including each stateful feedthrough instance, gets a unique tuple, hence unique output and private continuation given deterministic arithmetic. Only then are the inputs *to* all memories known. Staging them against immutable publications makes their update order irrelevant. Induction from the common initial state gives equal (current output, next state) pairs and hence equal boundary traces. Reordering within an expression, uncontrolled shared effects and observing intermediate writes would require additional contracts.

**Small clarification.** In the uniqueness paragraph, “external and memory input values” could be read as inputs to memories, which may still depend on direct results. Write “external inputs and current memory publications.” The following induction already uses the correct premise. No semantic change is needed.

**Composition.** Leaf identity, initial state, rates, effective drivers and probe names must survive finite expansion. Removing a typed forwarding alias preserves the leaf input tuple and direct partial order. A second path through a delay cannot legalize a direct cycle. I checked the recursion in s7l2/s7core/src/flatten.cpp, the SchemaPort elision and source resolution in compiler.cpp:161–201, and mixed-path tests in tests/nested_flattening_smoke.cpp:126–205. This argument requires ordinary alias semantics without hidden state or rate conversion.

**Scope.** The conclusion is conditional on a fixed one-domain activation sequence. A coupled block needs deterministic accepted endpoints, held inputs, isolated trials and restored outputs. Root uniqueness and solver termination do not follow. Published-output rollback does not undo arbitrary private state, external effects, or prior domain commits. Distributed nodes need fixed delivered histories. Global order, progress, recovery and network delivery guarantees remain separate.

## Independent oracles

**SF04 · s7l2/s7core/tests/local_conformance_smoke.cpp:126–176.** With z = a + ib, the update is z' = (1 − i)z. Starting at 1 gives the following exact oracle. Reads are in activation order.

| Step | Visible (A,B) | AB reads | BA reads | Staged (A,B) |
|---|---|---|---|---|
| 1 | (1,0) | (0,1) | (1,0) | (1,−1) |
| 2 | (1,−1) | (−1,1) | (1,−1) | (0,−2) |
| 3 | (0,−2) | (−2,0) | (0,−2) | (−2,−2) |
| 4 | (−2,−2) | (−2,−2) | (−2,−2) | (−4,0) |
| 5 | (−4,0) | (0,−4) | (−4,0) | (−4,4) |

The directly connected fixture exposes a restoration leak that precomputed arithmetic feeding delays can mask. The test checks actual activation identities, input values, candidates and boundary values. Restart means reconstruction from initialization.

**SF05 · s7l2/docs/SCIENTIFIC_FOUNDATIONS_PREDICTIONS.md.** With current into the positive capacitor terminal, C dv/dt = i and L di/dt = −v. In units of 1 F, 1 H, 1 V and 1 A the saved first and second Gauss integrators encode `x = v/V*` and `y = −i/I*`. The zero-minus-y adder drives x, and x drives y. Thus x + iy = exp(it) from (1,0), current initially decreases and energy is (x² + y²)/2 J. The channel named v in examples/2int_osc_gauss.s7diagram:121–122,165–174,201–203 taps w3, hence y. The harness reads both states directly. Keep the pinned bytes. Relabel that channel to `−i/I*` in a future versioned fixture to avoid misleading users.

For RC, C dv/dt = (vs − v)/R. The zero source enters the positive adder slot, state the negative slot. With unit R,C and v(0)=1 V, v = exp(−t) V. The derivative probe gives capacitor power C v dv/dt = −v²/R, while the resistor absorbs v²/R. The saved state and source are output port 0, as are derivative and both LC coordinates. All four LC, RC and BR-A input hashes match the packet.

**Discrete maps.** For mode z = hλ, solving the two Gauss stage equations with unit base gives mean stage value 1/(1 − z/2 + z²/12). Adding z times this mean gives G(z) = (1 + z/2 + z²/12)/(1 − z/2 + z²/12). My calculation solves the two-by-two system directly at 60 decimal digits. G(ih) is a unit rotation with angle θ = 2 atan2(h/2,1 − h²/12). G(−h) = r is strictly between zero and one. The discrete states are exp(inθ) and rⁿ. The effective time constant is −h/log r. Both h − θ and h + log r start at h⁵/720, giving fourth order at fixed duration.

**Budgets.** At h ≤ 0.2 the stage inverse infinity norm is at most 1.187275. In runtime.cpp:306–329 the accepted residual times h is bounded by 3e−13 + 32ε for magnitude ≤ 2. The bound closes since (1.01 + (1/2 + √3/6)(3e−13 + 32ε)) / (1 − 0.2(1/2 + √3/6)) < 1.21. Including √2 for LC gives 5.157e−13 per step. Adding 128ε per lane in Euclidean norm gives a total below 5.56e−13. The rounding allowance is a conservative engineering estimate for these short, bounded F64 paths, conditional on ordinary rounding. It is not a certification for arbitrary optimized arithmetic. Nonexpansion permits linear accumulation Bₙ = 6e−13 n + 2e−14, below 6.001e−9 through 10,000 intervals. The numerical predictions were unchanged from 27d6421.

A state perturbation B gives relative energy drift ≤ 2B + B² before evaluation slack and angular deviation ≤ asin(B) < 2B here. Sampling well below a half-turn prevents branch ambiguity. The RC time-constant function −T/log x increases on (0,1), so the endpoint interval maps in the stated order. The power test independently checks the derivative. The differential document correctly adds the two individual budgets, using the difference of squares for power. A pairwise check cannot substitute for comparison against the independent maps.

**Indexing.** In s7l2/s7tests/gauss_predictions_smoke.cpp:89–112,201–264,344–363 the first runtime step enters trace slot zero. The harness checks kh in nanoseconds and compares slot n to time nh. The 1 s endpoints require steps 6, 11, 21 and 1001. At 1 kHz the ideal 1 s lag and bias are 1.38889e−15 rad and 5.10944e−16 V versus B₁₀₀₀ = 6.0002e−10. This rate supports alignment, signs and discrete agreement. It cannot resolve the convergence order reliably.

## Reproduction appendix

The shell blocks collect the executed checkout, setup, build, review and verification commands by purpose. Initial Git lookups predated the push. A fresh fetch resolved both pins. The toolchain was extracted locally without changing system packages. CODEX_PROXY_CERT is the environment CA bundle. The disposable rebuild reuses copied unchanged objects and Ninja's actual compile and link commands. It recompiles runtime.cpp from the disposable clone, relinks the copied library and checks its resolution with ldd. The reviewer retained the expanded commands, logs, JUnit and replay data separately. Save each script below under its heading before running the commands. Run in an empty scratch directory with Bash. The dependency probe at the end of deps.sh returns grep status 1 when no missing libraries match.

### commands

```bash
export GIT_SSL_CAINFO="$CODEX_PROXY_CERT"
git clone -n https://github.com/alukin/s7.git src
cd src
git fetch origin
git checkout --detach 06f755328bd03255f2a27ca5c227f3ef56dc1830
git status --porcelain
git rev-parse 'adba9b7^{commit}'
for p in doc/S7_Formal_Model.md s7l2/docs/SCIENTIFIC_FOUNDATIONS_{PREDICTIONS,EVIDENCE,DIFFERENTIAL}.md; do git show adba9b7:$p > ../${p##*/}; done
cd ..
pip install cmake ninja
bash deps.sh
source env.sh
cmake -S src/s7l2 -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DS7_BUILD_STUDIO=OFF > conf 2>&1
bash build.sh > log 2>&1
ln -s "$PWD/sys/usr/lib/gcc/x86_64-linux-gnu/15/libstdc++.so" sys/usr/lib/x86_64-linux-gnu/libstdc++.so.6
python oracle.py > oracle.log
bash audit.sh > audit.log
bash clean.sh > tests.log 2>&1
bash replay.sh > replay.log 2>&1
bash mutation.sh > mutation.log 2>&1
bash clean.sh > final.log 2>&1
cmp src/s7l2/s7core/src/runtime.cpp disposable/s7l2/s7core/src/runtime.cpp
git -C src status --porcelain
git -C disposable status --porcelain
diff <(grep -E '^(210|211): (LC|RC)' tests.log) <(grep -E '^(210|211): (LC|RC)' final.log)
```

### deps.sh

```bash
mkdir -p deb sys
getdeb(){
 local f=deb/${1##*/}
 curl --cacert "$CODEX_PROXY_CERT" -fLsS --retry 2 "https://deb.debian.org/debian/pool/main/$1" -o "$f" && dpkg-deb -x "$f" sys
}
for pkg in g++-15-x86-64-linux-gnu gcc-15-x86-64-linux-gnu cpp-15-x86-64-linux-gnu libstdc++-15-dev libgcc-15-dev; do getdeb g/gcc-15/${pkg}_15.3.0-8_amd64.deb & done
for pkg in libboost1.83-dev libboost-json1.83-dev libboost-json1.83.0 libboost-container1.83-dev libboost-container1.83.0 libboost-system1.83-dev libboost-system1.83.0; do getdeb b/boost1.83/${pkg}_1.83.0-4.2_amd64.deb & done
wait
ls -lh deb
sys/usr/bin/x86_64-linux-gnu-g++-15 --version
ldd sys/usr/libexec/gcc/x86_64-linux-gnu/15/cc1plus | grep -E 'not found|GLIBC'
```

### env.sh

```bash
export CXX="$PWD/sys/usr/bin/x86_64-linux-gnu-g++-15"
export CMAKE_PREFIX_PATH="$PWD/sys/usr"
export LD_LIBRARY_PATH="$PWD/sys/usr/lib/x86_64-linux-gnu"
export PYTHONDONTWRITEBYTECODE=1
```

### build.sh

```bash
source env.sh
cmake --build build --parallel 4 --target s7core_local_conformance_smoke s7core_smoke s7core_array_memory_smoke s7core_nested_flattening_smoke s7core_causal_order_smoke s7core_step_rollback_smoke s7core_trapezoid_smoke s7core_coupled_integration_smoke s7core_integrators_smoke s7core_sampling_state_space_smoke s7observe_smoke s7tests_gauss_predictions_smoke s7tests_linear_examples_smoke s7tests_symplectic_oscillator_smoke s7tests_education_physics s7hw
```

### clean.sh

```bash
set -eu
source env.sh
cmake --build build --parallel 4 --target s7core_nested_schema_bindings_smoke s7core_array_nested_smoke s7core_array_rollback_smoke
ctest --test-dir build --no-tests=error --output-on-failure -V --output-junit critical.xml -R '^(s7core_(local_conformance_(ab|ba)|smoke|array_(memory|nested|rollback)_smoke|nested_(schema_bindings|flattening)_smoke|causal_order_smoke|step_rollback_smoke|trapezoid_smoke|coupled_integration_smoke|integrators_smoke|sampling_state_space_smoke)|s7observe_smoke|s7tests_(gauss_(predictions_smoke|saved_profiles)|education_physics|linear_examples_smoke|symplectic_oscillator_smoke)|s7hardware_audio_capture_replay)$'
```

### replay.sh

```bash
set -eu
source env.sh
root=$PWD
lab=$root/src/s7l2/examples/hardware/br-a
for i in 1 2; do
 mkdir "audio$i"
 (cd "audio$i" && "$root/build/s7hw" --run "$lab/capture.s7diagram" --replay-audio "$lab/stereo.json" --frames 11)
done
sha256sum audio{1,2}/processed.dat
cmp audio{1,2}/processed.dat
python - <<'PY'
from pathlib import Path
import json
s=json.loads(Path("src/s7l2/examples/hardware/br-a/stereo.json").read_bytes())
v=[x for c in s['chunks'] for x in c['samples']]
expected=[(n,(v[2*n-2] if n else 0.25)-v[2*n+1]/2) for n in range(11)]
actual=[(int(n),float(x)) for n,x in (line.split() for line in Path("audio1/processed.dat").read_text().splitlines() if not line.startswith("#"))]
assert actual==expected
print(actual)
PY
```

### mutation.sh

```bash
set -eu
source env.sh
git clone -q --no-hardlinks src disposable
file=s7l2/s7core/src/runtime.cpp
cmp src/$file disposable/$file
mkdir -p mutant
cp -a build/s7core mutant/
ninja -C build -t commands s7core | grep ' -c .*/runtime.cpp$' | sed "s|$PWD/src/|$PWD/disposable/|g" > mutant/rebuild
ninja -C build -t commands s7core | tail -2 >> mutant/rebuild
export LD_LIBRARY_PATH="$PWD/mutant/s7core:$LD_LIBRARY_PATH"
rebuild_and_run(){
 (cd mutant && bash -e rebuild)
 ldd mutant/s7core/s7core_local_conformance_smoke | grep "$PWD/mutant/s7core/libs7core"
 for order in AB BA; do
  rc=0
  mutant/s7core/s7core_local_conformance_smoke "$order" > "$1-$order.log" 2>&1 || rc=$?
  echo "$1 $order exit=$rc"
  tail -2 "$1-$order.log"
  test "$rc" = "$2"
 done
}
sed -i '676s/^            copy_value/            if (element_index != 0) copy_value/' disposable/$file
git -C disposable diff
rebuild_and_run leak 1
git -C disposable restore "$file"
cmp src/$file disposable/$file
git -C disposable status --porcelain
rebuild_and_run restored 0
```

### audit.sh

```bash
set -eu
source env.sh
uname -smr
head -1 /etc/os-release
"$CXX" --version | head -1
cmake --version | head -1
ninja --version
python -V
python -c 'import mpmath; print(mpmath.__version__)'
git --version
git -C src rev-parse HEAD 'adba9b7^{commit}'
git -C src status --porcelain
git -C src diff --stat HEAD adba9b7
sha256sum src/s7l2/examples/{2int_osc_gauss.s7diagram,linear/rc_discharge_gauss.s7diagram,hardware/br-a/{capture.s7diagram,stereo.json}}
git -C src diff --exit-code 27d6421 adba9b7 -- s7l2/docs/SCIENTIFIC_FOUNDATIONS_PREDICTIONS.md
```

### oracle.py

```python
import mpmath as m
from pathlib import Path
import json
m.mp.dps=60
for diagram in ('2int_osc_gauss','linear/rc_discharge_gauss'):
 d=json.loads(Path('src/s7l2/examples/'+diagram+'.s7diagram').read_text())
 print(diagram,d['dt'],d['studio_run'],d['schema'])
for order in ((0,1),(1,0)):
 for leak in (False,True):
  x=[1,0]
  for k in range(1,6):
   old=x[:]
   reads=[]
   for i in order:
    other=(x if leak else old)[1-i]
    reads.append(other)
    x[i]+=(-1)**i*other
   print(order,leak,k,old,reads,x)
eps=m.mpf(2)**-52
a=1/(1-(m.mpf(1)/2+m.sqrt(3)/6)/5)
iteration=m.sqrt(2)*a*(m.mpf('3e-13')+32*eps)
rounding=m.sqrt(2)*128*eps
print("inverse, iteration, rounding, sum",*[m.nstr(x,12) for x in (a,iteration,rounding,iteration+rounding)])
for f in (5,10,20,1000):
 h=m.mpf(1)/f
 A=m.matrix([[m.mpf(1)/4,m.mpf(1)/4-m.sqrt(3)/6],[m.mpf(1)/4+m.sqrt(3)/6,m.mpf(1)/4]])
 def mode(z):
  stages=m.lu_solve(m.eye(2)-z*A,m.matrix([1,1]))
  return 1+z*sum(stages)/2
 u,r=mode(m.j*h),mode(-h)
 D=1-f*m.arg(u),r**f-m.exp(-1)
 B=m.mpf('6e-13')*f+m.mpf('2e-14')
 print('Hz, phase lag, voltage bias, tau excess, B',f,*[m.nstr(x,12) for x in (*D,-h/m.log(r)-1,B)])
 if f in (10,20):
  for p,q,w in zip(prev,D,[2,1]):
   print("order, lower, upper",*[m.nstr(m.log((p+s*w*last)/(q-s*w*B),2),12) for s in (0,-1,1)])
 prev,last=D,B
 if f==1000:
  print("n=9999",m.nstr(u**9999,17),m.nstr(r**9999,17))
```
