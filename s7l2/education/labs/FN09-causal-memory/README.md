# FN09 — Where must the memory go?

**30 minutes · Prerequisites: [FN01](../FN01-unit-delay/README.md), [FN03](../FN03-initial-conditions/README.md).**

**Your question:** a feedback loop needs one sample of memory. Does it matter
where the memory sits, and what happens without it?

## The two loops

Both use a = 0.5 and a constant input u = 1 V from the first step.

| Loop | Elements | Difference equation | First values (V) |
| --- | --- | --- | --- |
| Memory in the feedback path | `sum_a`, `memory_a` (Delay), `gain_a` | y[n] = u[n] + 0.5 y[n−1], y[−1] = 0 | 1, 1.5, 1.75, 1.875 |
| Memory before the loop | `delayed_input` (Delay), `sum_b`, `memory_b`, `gain_b` | w[n] = u[n−1] + 0.5 w[n−1], u[−1] = w[−1] = 0 | 0, 1, 1.5, 1.75 |

The second loop computes the same sequence one sample later: delaying the
input delays the whole response. Both settle at u/(1 − a) = 2 V.

## Predict, then run

Open [fn09_causal_memory.s7diagram](fn09_causal_memory.s7diagram), predict both columns above, and
run **12 s at 1 Hz**. The Scope shows `feedback_delay` (y) and `input_delay` (w).

## Remove the memory

Delete `memory_a` and wire `sum_a` straight into `gain_a`. Run: Studio
refuses the diagram and names the loop. The graph now says y = u + 0.5·y, an
equation for y rather than a rule computing y from earlier values. An
algebraic loop is refused, not solved (see the
[element contract](../../../docs/ELEMENT_DEV_GUIDE.md#element-contract): a
cycle needs causal memory). Solving it by hand, y = u/(1 − a) is a different,
memoryless system with no transient. Undo the edit.

## Independent reference

- **Sequences:** y[n] = (1 − aⁿ⁺¹)/(1 − a) and w[n] = y[n−1] (w[0] = 0),
  the geometric sums, not a step-by-step recurrence. Every saved sample must
  agree within 1e−15.
- **Failure case:** the test removes `memory_a` exactly as above and
  requires the production validator to refuse the graph.

```bash
cmake --build build --target s7tests_education_physics
ctest --test-dir build -R '^s7tests_education_physics$' --output-on-failure -V
```

Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

## MIT material

[MIT 6.003 lecture 2: Discrete-time (DT) systems](https://ocw.mit.edu/courses/6-003-signals-and-systems-fall-2011/resources/mit6_003f11_lec02/)
introduces delays, feedback and cyclic systems;
[lecture 3: Feedback, poles, and fundamental modes](https://ocw.mit.edu/courses/6-003-signals-and-systems-fall-2011/resources/mit6_003f11_lec03/)
continues with modes. This original S7 experiment illustrates the topic; it
does not reproduce an MIT problem. Diagrams/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [FN08](../FN08-energy-drift/README.md). Next: [FN10](../FN10-continuous-discrete/README.md).
[Return to the learning route](../../index.md).
