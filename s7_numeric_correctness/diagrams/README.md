# Studio demonstrations

Open a diagram in S7 Studio, press Run, then open the two named Scope viewers. The graph's first publication is its initial state. A saved 25-second run at 80 Hz publishes 2,000 states, ending at reference time 24.9875 s. The full comparison sweeps take one additional runtime step to include the horizon itself. The analytic overlays and sampled errors are in the [figure gallery](../figures/README.md).

| Diagram | Saved run and initial state | Viewers and expected behavior | Try |
| --- | --- | --- | --- |
| [Pendulum below the separatrix](pendulum_below.s7diagram) | 25 s at 40 Hz, q=0, v=√(4−2×10⁻⁵) | Euler states and Cromer states. Inspect when a trajectory crosses π or reverses. The analytic trajectory librates. | Try 80 Hz and compare the first reversal. |
| [Pendulum above the separatrix](pendulum_above.s7diagram) | 25 s at 80 Hz, q=0, v=√(4+2×10⁻⁵) | Cromer states and trapezoid states. The reference rotates. Compare the sign and timing of crossings. | Try 160 Hz and compare the unwrapped angle. |
| [Lifted pendulum invariants](pendulum_invariants.s7diagram) | 25 s at 80 Hz, q=0, v=√(4−2×10⁻⁵), s=0, c=1 | Gauss states and trapezoid states. Compare q and v with s and c. The gallery shows energy and lift consistency. | Double the rate and compare angle consistency near the first turn. |
| [Stuart–Landau oscillator](stuart_landau_cycle.s7diagram) | 10 s at 160 Hz, x=⅛, y=0, a=b=2, ω=2π in F64 | Euler states and Gauss states. Inspect growth from radius ⅛ toward the unit cycle and the accumulated phase difference. | Change initial x to 2 in both methods to start outside the unit cycle. |
| [Hardening Duffing oscillator](duffing_hardening.s7diagram) | 20 s at 80 Hz, q=1, v=0, α=β=1 | Cromer states and Gauss states. Check crossing times and oscillation envelopes. | Change both initial positions to 2 and compare the periods. |
| [Logistic growth](logistic_growth.s7diagram) | 8 s at 4 Hz, x=⅛, r=4 | Euler states and Gauss states. In exact arithmetic the trajectory approaches 1 monotonically. | Try 2 Hz to see the effect of increasing rh from 1 to 2. |

The dedicated trapezoid abort is in the research fixtures directory and is intentionally absent from these demonstrations. The Scope labels include the method name. Comparisons against the exact solutions are generated headlessly from the saved functional schemas.
