# Reference fixtures for compiler differential tests

Use source revision `06f755328bd03255f2a27ca5c227f3ef56dc1830` for the
reference execution and test code. The independent Gauss predictions and
budgets were frozen at `27d6421`. A candidate compiler uses these fixtures
for operations in its declared supported subset. Gauss regions and
file-backed hardware boundaries serve as pinned references when their
support is added. [0.4.0 scope](RELEASE_0.4.0.md),
[frozen predictions](SCIENTIFIC_FOUNDATIONS_PREDICTIONS.md)

| Fixture | Pin and comparison |
| --- | --- |
| Closed A/B and direct branches | `s7core_local_conformance_ab` and `s7core_local_conformance_ba`, introduced at `64e9746`. Compare both peer reads, both staged values and all five completed publications exactly. For the direct graph compare all three outputs under both branch permutations. Require fresh instances to begin at the same initialization. [Test](../s7core/tests/local_conformance_smoke.cpp), [oracle](SCIENTIFIC_FOUNDATIONS_REVIEW.md#sf04-conformance-handoff) |
| Nested path and failure fixtures | `s7core_nested_flattening_smoke`, `s7core_causal_order_smoke`, `s7core_step_rollback_smoke`, and the cycle and type cases in `s7core_smoke` at the pinned source revision. Match flattened port identity, effective driver, resolved rate, causal predecessor relationships, acceptance category and last completed step. [Nested cases](../s7core/tests/nested_flattening_smoke.cpp), [rollback cases](../s7core/tests/step_rollback_smoke.cpp) |
| LC and RC | `s7tests_gauss_predictions_smoke` and `s7tests_gauss_saved_profiles`. Use the saved diagram hashes in the prediction sheets and the specified port orientations and rates. At 1 kHz compare both initialized traces through `n=9999` with a model timestamp of 10 s and a physical state time of 9.999 s. [Fixture hashes](SCIENTIFIC_FOUNDATIONS_PREDICTIONS.md), [harness](../s7tests/gauss_predictions_smoke.cpp) |
| BR-A offline fixture | `s7hardware_audio_capture_replay`, graph SHA-256 `6e252a62554e6213d87c0282d1227facb565dd8994988c88c1e4690e65deee7e`, input `cddeb95b54e1054ef4bbc88232ef534342f6fdcbd6e59d89e7faa5208e13f8d4`. With 11 admitted F32 frames at 48 kHz compare frame indices and every value of `L[n-1] - R[n]/2` exactly with `L[-1]=0.25`. The same-host reference export is pinned in SF07. [Oracle](../s7hardware/tests/audio_capture_replay.py), [SF07 evidence](SCIENTIFIC_FOUNDATIONS_EVIDENCE.md#sf07-saved-diagram-experiments-and-physical-evidence) |

## Exact execution decisions

Require exact equality for declared port types and shapes, initialization,
indexed source reads, step counts, and integer timestamps and event
positions. Preserve every required same-step dependency. A different
ordering of independent direct nodes is admissible and must preserve the
selected boundary outcomes. At an F64 exact fixture compare the represented
values with the same target arithmetic and controlled floating-point
settings. The BR-A replay also checks channel selection, initial delay,
prefix length and exact numeric results. Byte equality for exports applies
when both sides use the same export format and settings.

For invalid graphs check the failing stage and error category, including
port/type mismatch, missing or multiple drivers, direct cycles, and
explicit orders that omit nodes or violate a dependency. For runtime
faults compare the first failed step, completed prefix and last visible
outputs. Compare restart behavior from fresh initialization. Retry follows
the scoped publication and private-state contracts.
[ADR-021](../../doc/S7_Architectural_Decisions.md#adr-021),
[ADR-029](../../doc/S7_Architectural_Decisions.md#adr-029)

## Approximate observables

Each implementation must meet the independent [SF05 prediction bounds](SCIENTIFIC_FOUNDATIONS_PREDICTIONS.md#error-budgets-and-falsification).
The pairwise budgets below follow by adding the two allowed errors. They
apply to the pinned initial states, rates and time horizon. Set
$B_n=6\times10^{-13}n+2\times10^{-14}$ at physical index $n=k-1$.

| Observable | Individual check against the oracle | Pairwise allowance |
| --- | --- | --- |
| LC normalized state $(x,y)$ | Euclidean difference from the discrete rotation at most $B_n$. | $2B_n$ in the same norm. |
| LC unwrapped phase | Within $2B_n$ of the discrete phase. | $4B_n$ rad. |
| LC normalized energy | Relative drift from initial energy at most $2B_n+B_n^2+16\epsilon$, $\epsilon=2^{-52}$. | Twice that bound for energies normalized by the common initial energy. |
| RC voltage | Absolute difference from $r^n$ at most $B_n$ in units of the initial voltage. | $2V_*B_n$ V. |
| RC capacitor power and decay | Positive, strictly decreasing voltage and negative capacitor power. For normalized voltage $x$ and power $p$, require $|p+x^2|\le16\epsilon$. | Compare signs and monotonicity exactly. For magnitudes compare normalized power within $2B_n(|x_1|+|x_2|)+32\epsilon$. |
| RC effective time constant | At $T=1$ s, use the SF05 interval from $r^N\pm B_N$. | The width of that interval. |

Use the exact discretization gap separately when comparing either
implementation with the continuous trajectory. At 1 kHz the Gauss
discretization gap is below the implementation allowance. Observe order
from the 5, 10 and 20 Hz comparisons. An agreement between the two
implementations leaves the independent oracle checks in force.

Report the first divergence with the source revision and fixture hash,
target and toolchain, arithmetic settings, probe ID and port, type,
completed step and both model and physical time. Include expected and
observed values, the applied tolerance or error category and the last
matching publication. For memory ordering include the first differing
input read and the actual activation order. Preserve the failure with the
smallest reproducible input and commands.
