# S7 — Instructions for AI Coding Agents

This file is the canonical, tool-neutral engineering guidance for AI coding agents working on S7. It applies to Codex, Claude Code, and other agents. Tool-specific entry points (for example, `CLAUDE.md`) should refer to this file rather than duplicate its contents.

## Mission and scope

S7 is an open-source system for describing, executing, and observing causal computational graphs, including numerical simulation, digital signal processing, and distributed streaming computations. Keep the computational model independent of any particular GUI, transport, or deployment mechanism.

The project is evolving. Do not assume that an architectural aspiration is already implemented. Distinguish the specification, the current implementation, and proposed changes.

## Read before editing

1. Read this file and the repository README.
2. Locate and read the relevant formal-model, architecture, protocol, and architectural-decision documents under `doc/` (or their current locations).
3. Inspect the affected implementation and tests before proposing a change. Follow the actual repository structure; do not invent paths or APIs.
4. Check the working tree (`git status`) and preserve unrelated user changes.
5. For educational example work, read `s7l2/education/README.md`,
   `COURSE_MAP.md`, `SOURCES.md`, `LAB_STANDARD.md` and
   `IMPLEMENTATION_PLAN.md`. A planned lab or existing diagram is not
   evidence of a qualified teaching exercise.

If documents disagree with code, report the discrepancy. Do not silently treat the implementation as a new specification or rewrite the specification to justify existing behavior.

## Architectural invariants

- **Causality is fundamental.** Separate logical dependencies and logical steps from physical time, threads, and network scheduling.
- **State is explicit and instance-owned.** Do not introduce hidden shared state or accidental coupling between instances.
- **Feedback requires causal memory.** Combinational cycles, including self-loops, must not be accepted merely because graph traversal succeeds. Verify the exact formal contract before changing validation.
- **Preserve evaluation semantics.** Distinguish current inputs, previously published outputs, staged state updates, and committed state. Do not introduce order-dependent behavior inadvertently.
- **Types and conversions are explicit.** Do not add implicit signal conversions or rate changes unless the model explicitly authorizes them.
- **Rate-dependent parameters are recomputed for every run.** Keep element parameters physical (seconds, Hz, time constants). An element whose behavior depends on the step derives its step size, increments, sample counts or coefficients in `Element::adopt_rate`, which runs at validation, before every run, with its domain's rate. Do not add `dt`/`sample_rate_hz` parameters or fix coefficients at one rate when they can be computed; only files, streams and devices declare a rate. See [doc/S7_Sample_Rate_Model.md](doc/S7_Sample_Rate_Model.md) section 8 and [the element guide](s7l2/docs/ELEMENT_DEV_GUIDE.md#rate-dependent-parameters-adopt_rate).
- **Headless core first.** Keep runtime and computational semantics independent of Studio/Qt and visualization.
- **Observation is not computation.** Probes, plotting, and file output must not silently change model results or scheduling guarantees.
- **Distributed boundaries are explicit.** Preserve stream identity, ordering, failure visibility, and the separation of control plane from data plane. Do not infer cross-stream causality from packet arrival order.
- **No invented guarantees.** Do not describe delivery as durable, deployment as atomic, or execution as bitwise deterministic unless implementation and tests support those guarantees.

## Implementation practices

- Follow the existing language standards, build system, formatting, naming, and error-handling conventions in each subproject. Do not downgrade the C++ standard or introduce dependencies casually.
- In C++, prefer RAII, clear ownership, standard-library facilities, and predictable lifetime management. Avoid unnecessary heap allocations in hot paths, but measure before optimizing.
- Prefer small, reviewable patches. Avoid unrelated refactors, broad formatting changes, and speculative abstractions.
- Keep public APIs, serialized schemas, and wire protocols backward compatible unless a breaking change is explicitly approved.
- Treat input data, configuration, and network messages as untrusted; preserve validation and authentication boundaries.
- Never add secrets, private keys, credentials, or generated build artifacts to the repository.

## Reusable development automation

Treat repeated development procedures as project assets, not disposable command transcripts. When a workflow is likely to recur (or the same multi-step command sequence is repeated), **proactively create or improve a small reusable script** as part of the relevant change, provided its benefit justifies maintenance. Do not create a wrapper for a trivial one-off command.

- **Discover before writing:** inspect existing `s7l2/tools/`, `s7py/tools/`, education generators, packaging scripts, test runners and CI workflows. Reuse or extend the closest supported entry point instead of creating parallel variants.
- **Keep mechanics in scripts:** use Codex skills for task selection and engineering judgment; use checked-in scripts for deterministic build/test, diagram normalization and validation, experiment orchestration, fixtures, capture, and report generation. Do not copy large shell snippets into agent instructions.
- **Make scripts portable and predictable:** prefer Python's standard library for structured work and a small shell script for command glue. Resolve paths relative to the script/repository, accept configurable build and artifact paths, provide `--help`, reject invalid input, propagate exit codes, and avoid hardcoded hostnames, private devices, credentials or developer-specific directories. Use clear arguments rather than editing the script between runs.
- **Preserve safety:** never silently install dependencies, request root privileges, overwrite tracked input, deploy software, transmit RF, change system audio routing or operate physical hardware. Require explicit opt-in for side effects; provide a `--dry-run` mode for consequential mutations; use temporary directories and clean up processes/resources. Do not commit secrets, raw private captures or generated build artifacts.
- **Verify the script:** test the normal case, invalid/failure path, and `--help` (and `--dry-run` if present). When it wraps an existing test, confirm it actually executes that test rather than reporting false success. Document one copy-paste invocation near the relevant component and wire it into CI only when justified.
- **Report reuse:** name the new or improved script, why it is reusable, the exact commands/tests executed, and any environmental assumptions. If a recurring task remains manual, state why no safe reusable script was appropriate.

For the focused procedure, use the repository skill `$s7-development-scripts` in `.agents/skills/s7-development-scripts/SKILL.md`.

## AI development toolchain

Before inventing a new validation or benchmarking command, check `tools/ai/README.md` and existing `s7l2/tools/` utilities. For diagram changes, use `tools/ai/validate_diagram.py` to check the saved diagram and non-presentation invariants, then use Studio/GUI validation separately. For an inner development loop, `tools/ai/select_tests.py` provides conservative test recommendations; it does **not** replace full regression or release gates. Use `task_handoff.py` for nontrivial agent handoffs, `env_probe.py` to pin non-sensitive test environments and `benchmark.py` to record actual controlled AI development results. For high-risk causal, numerical, security and protocol changes, consider an independent evidence-driven review rather than relying on the implementing agent's self-assessment. Never infer token savings or claim screenshots were inspected without evidence. GUI tests and captures remain local-only under `s7l2/docs/STUDIO_GUI_TESTING.md`.

## Working procedure

1. **Understand:** state the goal, affected components, existing behavior, and relevant specification.
2. **Plan:** identify invariants, risks, and the smallest viable change. For substantial changes, present the plan before editing.
3. **Implement:** modify only necessary files and add or update focused tests.
4. **Verify:** run relevant builds, tests, and static checks when available. For runtime or protocol changes, include negative and failure-path tests.
5. **Report:** summarize changes, exact commands executed, results, and remaining limitations. Clearly label anything not tested.

Ask for an architectural decision before changing causal semantics, state-transition behavior, protocol contracts, or the meaning of a deployment. Do not silently resolve an ambiguity by choosing whichever implementation is easiest.

## Testing priorities

- Graph validation: type errors, missing connections, illegal cycles, self-loops, and nested schemas where supported.
- Causal execution: publication/evaluation/commit order, independent element state, and scheduling-order independence where guaranteed.
- Numerical behavior: reference solutions, convergence with step size, long-run invariant or energy drift, and meaningful tolerances rather than plots alone.
- Teaching labs: execute the exact saved diagram headlessly, check against an independent oracle, verify source attribution and a negative/failure case, and record the intended Studio interaction under the educational lab-status contract.
- Distributed behavior: sequencing, reconnect/replay, backpressure, node failure, revision transitions, and recovery according to the documented contract.
- Cross-language behavior: shared fixtures and conformance between C++ and Python implementations for their supported common subset.
- Build and memory safety: run existing CI-equivalent checks and sanitizers when practical; never claim a test passed without executing it.

For floating-point results, distinguish bitwise reproducibility from numerical equivalence. Record tolerances and why they are appropriate.

## Documentation and communication

- Update the relevant documentation and tests when externally observable behavior changes.
- Record important design tradeoffs in the project's architectural-decision mechanism, if one exists.
- Cite concrete file paths and line numbers in audit findings. Separate confirmed defects, specification ambiguities, missing tests, and optional improvements.
- Be candid about uncertainty and incomplete verification. Do not fabricate benchmark results, test outcomes, or implementation details.
- Default to concise technical explanations, with explicit assumptions and actionable next steps.

## Agent interoperability

`AGENTS.md` is the source of truth for agent instructions. For Claude Code, a root `CLAUDE.md` may contain:

```markdown
# S7 agent instructions

@AGENTS.md
```

Keep tool-specific files minimal. Place temporary task plans and session notes outside this file; keep durable architectural decisions in project documentation.
