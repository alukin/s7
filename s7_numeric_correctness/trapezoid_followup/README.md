# Implicit trapezoid rounding-cycle follow-up

Baseline f07f67f40d871e45d2094f547fe9aff17c42cc44. This experiment tests whether a narrow period-two rounding cycle can yield a valid discrete endpoint under the existing componentwise tolerance. The [nonlinear comparison report](../REPORT.md) records the original physical-accuracy results.

The [sampling-frequency study](../separatrix_followup/README.md) independently encloses the real-arithmetic trapezoid trajectory and confirms the continuing false rotation.

## Regression and candidate

The production smoke test uses an F64 decay whose derivative evaluates \(-2((x+128)-128)\) in two rounded operations. In real arithmetic its fixed-point multiplier is −1/8, and the exact implicit trapezoid multiplier is 7/9. At the selected initial value the rounded derivative induces a cycle that reaches the iteration cap. The next smaller representable initial value succeeds. The regression tests the diagnostic, rollback of the derivative and state outputs, and retry at the same completed-step boundary. It also checks a wide exact two-cycle \(T(x)=-x\), where the midpoint solves the discrete equation but would bypass the scope of this recovery rule. The existing stiff-decay test covers a genuinely divergent Picard iteration.

The experimental runtime takes an extra derivative replay only after 64 failed corrections. Every participating F64 state must return bit for bit to its trial value from two iterations earlier. The componentwise midpoint must be within the existing tolerance of both endpoints. The midpoint is then substituted into the original discrete equations and all component residuals must pass the same tolerance. The checked midpoint is staged for the next publication. A failed midpoint check restores the original trial before generating the diagnostic. The prototype is scoped to all-F64 trapezoid stages and checks the discrete endpoint.

## Results

The baseline rejected the saved pendulum fixture on its first runtime call and restored both integrator and derivative outputs on retry. The prototype published `0x1.dcaf01ee18c2ep+5` and `0x1.0ff4769de4ebap-3`, the binary64 roundings of the independently solved implicit endpoint. The velocity equation residual divided by its component scale was 1.1732×10⁻¹⁵, below the existing 1.7764×10⁻¹⁵ threshold. Outward-rounded Arb evaluation and the real-map contraction factor bound the endpoint's infinity-norm distance to the implicit solution by 3.734×10⁻¹⁵. The minimal fixture with its velocity lowered by one ULP produced identical publications in the two builds. [Endpoint and rollback evidence](minimal-fixture.json)

| Replay | Baseline completed | Prototype completed | Runtime failures, baseline → prototype | Validation rejections |
| --- | ---: | ---: | ---: | ---: |
| 276 pendulum configurations | 208 | 209 | 26 → 25 | 42 |
| 36 fault-sensitivity configurations | 28 | 32 | 8 → 4 | 0 |

Every sample published by both builds is bit-identical. In the sensitivity runs, all four recovered completions occur at 10 Hz. At 5 Hz the first failure moves from publication count 397 to 482 in both declaration orders. At 11 Hz the cycle is too wide for recovery, and both declaration orders stop at the original boundary. The 10 Hz below-separatrix pilot completes 1,001 publications. It records 11 positive odd-π band changes, versus zero for the analytic solution, and the certified maximum sampled angle error is 64.5294 rad. The replay commands below generate `pendulum.json` and `sensitivity.json` in the ignored output directory. [Matrix totals and angle certificate](summary.json)

The evidence supports this rule as a narrow recovery from rounding cycles. The production working change is the baseline regression. The separate prototype also checks the accepted midpoint, the passing neighbor, the wide exact cycle and the divergent decay. Both Linux Release builds passed the trapezoid, coupled integration and step rollback smoke tests. Validation covered correctness on this host. [Baseline tests](baseline-ctest.txt) · [Prototype tests](prototype-ctest.txt) · [Experimental patch](prototype.patch)

## Reproduce

From the repository root, after configuring the usual headless baseline build and using the scientific Python dependencies in [requirements.txt](../requirements.txt).

    cmake --build s7l2/build-numeric-research --target s7observe s7core_trapezoid_smoke s7core_step_rollback_smoke s7core_coupled_integration_smoke
    ctest --test-dir s7l2/build-numeric-research --no-tests=error --output-on-failure -R '^s7core_(trapezoid_smoke|step_rollback_smoke|coupled_integration_smoke)$'
    bash s7_numeric_correctness/build-trace.sh s7l2 s7l2/build-numeric-research

The patch is relative to the checkout with the new baseline regression. Apply it in a disposable source tree. The existing research runners generate the original pendulum sweep and fault input files if needed.

    experiment=$(mktemp -d)
    git archive f07f67f40d871e45d2094f547fe9aff17c42cc44 | tar -xf - -C "$experiment"
    cp s7l2/s7core/tests/trapezoid_smoke.cpp "$experiment/s7l2/s7core/tests/trapezoid_smoke.cpp"
    prototype_patch="$PWD/s7_numeric_correctness/trapezoid_followup/prototype.patch"
    git -C "$experiment" apply "$prototype_patch"
    cmake -S "$experiment/s7l2" -B "$experiment/build" -G Ninja -DS7_BUILD_STUDIO=OFF -DCMAKE_BUILD_TYPE=Release
    cmake --build "$experiment/build" --parallel 5 --target s7observe s7core_trapezoid_smoke s7core_step_rollback_smoke s7core_coupled_integration_smoke
    ctest --test-dir "$experiment/build" --no-tests=error --output-on-failure -R '^s7core_(trapezoid_smoke|step_rollback_smoke|coupled_integration_smoke)$'
    bash s7_numeric_correctness/build-trace.sh "$experiment/s7l2" "$experiment/build"
    python3 s7_numeric_correctness/trapezoid_followup/compare.py --trace "$experiment/build/s7-research-trace" --out s7_numeric_correctness/out/trapezoid-followup
