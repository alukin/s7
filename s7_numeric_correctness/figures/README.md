# Nonlinear comparison figures

Physical reference time is the publication index divided by the step rate. The S7 observation timestamp is one step later for these causal-memory outputs. Error curves display a floor of 10⁻¹⁶ where an F64 subtraction vanishes.

| Figure | Reading the figure | Exports |
| --- | --- | --- |
| Pendulum near the saddle | The analytic libration turns before π. The analytic rotation crosses π with positive velocity. Arrows indicate increasing time. | [PNG](01-pendulum-portrait.png) · [SVG](01-pendulum-portrait.svg) |
| Angle and error | The 20 Hz below-threshold launch shows a false crossing for direct trapezoid. The dotted dark marker gives the first sampled negative analytic velocity. | [PNG](02-pendulum-angle.png) · [SVG](02-pendulum-angle.svg) |
| Regime and cost | The map distinguishes false crossings, validation rejection and solver failure. Cost uses seven Release repetitions of completed S7 runs. | [PNG](03-pendulum-regime-cost.png) · [SVG](03-pendulum-regime-cost.svg) |
| Pendulum invariants | Lifted energy and unit-circle conservation can be much tighter than the consistency of the integrated angle. | [PNG](04-pendulum-invariants.png) · [SVG](04-pendulum-invariants.svg) |
| Stuart–Landau cycle | Phase-plane and radial overlays use the analytic cycle and transient. The last panel includes observation quadrature in the balance defect. | [PNG](05-stuart-landau.png) · [SVG](05-stuart-landau.svg) |
| Duffing and logistic | Duffing plots paired downward-crossing drift and sampled energy error for amplitude 1. Logistic cells show rh and mark the outcome for Euler from x₀=⅛. | [PNG](06-duffing-logistic.png) · [SVG](06-duffing-logistic.svg) |

[Result files and replay commands](../REPORT.md) · [Studio demonstrations](../diagrams/README.md) · [Known numerical limitations](../KNOWN_NUMERICAL_LIMITATIONS.md)
