# S7 Sample Rate Model

Status: inference/validation half implemented and mandatory (section 7). Written to settle the open rate/`dt` questions raised while planning numerical-modeling validation tests, before any such test work proceeds.

## 1. The problem

`dt` (the discretization interval) has no formal status in S7 today:

- `s7::Schema` has no schema-wide `dt`/rate field.
- An integrator's `dt` is an ordinary element parameter (`ParameterSpec{name:"dt", type:"real", ...}` — no different in the metadata system from a `Gain`'s `factor`), independently settable per element, with nothing checking two integrators in the same schema agree.
- A `sample_rate` concept *does* already exist, but only at the network-stream boundary: `S7_Network_Wire_Protocol_v1.md`/`S7_Net_Element_Contract.md` give `NetSource`/`NetSink` a `sample_rate` parameter expressed as a **rational number**, `{numerator, denominator}` elements per second — derived from the diagram's `dt` (*"a graph steps once per model-time step... with a model-time step (`dt` in the diagram, seconds) every stream is uniformly sampled: `sample_rate` is `1/dt` in exact form"*). Nothing computes or checks an equivalent value for a purely local (non-networked) wire.
- Today's only cross-element consistency mechanism is Studio's UI: `.s7diagram`'s top-level `dt` is rewritten into every element's own `dt`/`sample_rate_hz` parameter by `MainWindow::updateSchemaDiscretizationParams`, a Qt-only convention with no core/compiler enforcement and no effect outside Studio's own editing session.

So nothing in S7 can answer "what is the sample rate at this wire" except by manually tracing `dt` parameters by hand — and nothing stops two connected elements from silently disagreeing.

## 2. Precedent in comparable systems

**GNU Radio** (a block/flowgraph signal-processing system closely analogous to S7) enforces rate consistency at the *ratio* level, not the absolute-Hz level. A rate-changing block (decimator, interpolator, rational resampler) declares a relative rate to the scheduler — for a rational resampler with interpolation `L` and decimation `M`, the output rate is `L/M` times the input rate, with `L`/`M` kept small and coprime for efficiency ([Rational Resampler](https://wiki.gnuradio.org/index.php/Rational_Resampler)). The scheduler uses this ratio for buffer bookkeeping; it does not independently verify that an absolute `samp_rate` variable used elsewhere in the flowgraph (e.g. to compute a filter's cutoff) actually matches — that remains the flowgraph author's responsibility, conventionally centralized in one shared variable in GNU Radio Companion. Separately, hardware source blocks (e.g. an uhd/USRP source) emit **stream tags** — `rx_time`, and in several releases `rx_rate`/`rx_freq` — carrying the actual, hardware-reported rate/time/frequency at the point they are set, which propagate downstream to any block that cares ([gr-uhd usrp_source header, 3.7.x](https://www.gnuradio.org/doc/doxygen-3.7.2/usrp__source_8h_source.html); the exact tag set has drifted across releases — [3.10.x's header](https://www.gnuradio.org/doc/doxygen/usrp__source_8h_source.html) documents only `rx_time` in that comment, unconfirmed whether `rx_rate` was dropped or just under-documented there). The durable idea, not the exact tag list, is what matters: a hardware source's actual rate is runtime-reported truth, separate from and potentially overriding a flowgraph's design-time assumption.

**Simulink** goes further toward exactly what was asked for here — *"know a rate of samples... on each wire."* Its **Sample Time Colors** display (Format menu) colors every block and line by its resolved sample time: black for continuous, magenta for constant, then a distinct color per successively slower discrete rate; a block whose contents mix rates (a subsystem, a Mux/Demux carrying signals of different rates) gets a distinct "hybrid" color instead of being forced into one. Sample times are a real, queryable, resolved property (`Simulink.BlockDiagram.getSampleTimes`), not a convention. Crossing between rates in multitasking execution requires an explicit **Rate Transition** block, with direction-dependent, specified behavior: a zero-order hold when moving from a faster task to a slower one, a unit delay when moving from a slower task to a faster one (protecting data integrity against task preemption). Simulink *can* insert these automatically (a model configuration option), which S7 should not copy — see section 4.

Sources: [Specify Sample Time](https://www.mathworks.com/help/simulink/ug/how-to-specify-the-sample-time.html), [RTE Rate Transition](https://opal-rt.atlassian.net/wiki/spaces/PRD/pages/144018223/RTE+Rate+Transition), [Convert Sample and Frame Rates Using Rate Conversion Blocks](https://www.mathworks.com/help/dsp/ug/convert-sample-and-frame-rates-in-simulink-using-rate-conversion-blocks.html).

## 3. Design: rate as an inferred port property, mirroring the existing type system

S7 already has exactly the right shaped mechanism for a different property — `SignalType` — and it should be extended, not duplicated, for rate:

- **`Rate`**: a rational number, `{numerator, denominator}` samples per second — reusing, verbatim, the representation the wire protocol already chose for stream descriptors (section 1), not inventing a second one and not using a float (a float would reintroduce exactly the drift/equality problems rational arithmetic was chosen to avoid at the network boundary).
- **`RateVariable`** (mirrors `TypeVariable` in `s7core/include/s7/type_inference.hpp`): a name, an optional pinned `Rate` (from a parameter, or from a hardware element's physically fixed rate), otherwise inferred from connections.
- **`PortRateRule`** (mirrors `PortTypeRule`'s `Fixed`/`Variable`/`ComponentOf`/`ComplexOf` kinds): `Fixed` (a literal rate — a hardware source/sink), `Variable` (this port shares the element's one rate variable — the default for nearly every existing element: `Gain`, `Adder`, `Multiply`, `Delay`, `PreviousValue`, `IirFilter`, `FirFilter`, the integrators, `Constant`, `AnalogOscillator` all have exactly one rate across every port, i.e. GNU Radio's "relative rate = 1"), and a new kind, `RatioOf` (this port's rate is the variable's rate times a declared rational ratio — what a rate-changing element uses).
- **`RateResolver::resolve(schema)`** (mirrors `TypeResolver::resolve`): a unification pass giving every port a resolved `Rate`. Connected ports must resolve equal **unless** an element between them declares a `RatioOf` relationship (a rate-changing element sits exactly there) — exactly as `S7_Net_Element_Contract.md` already states for type, generalized to rate: *"nothing resamples implicitly; use an explicit rate-changing element."* A variable left with no seed is a validation error ("rate undetermined"), not a silent default — unlike type inference's "defaults to F64" rule, because guessing a rate is far more dangerous than guessing a numeric type, and no one needs that silent behavior for this to still cover the common case (section 5). A conflict (two connected ports forced to different rates, no rate-changing element between them) is a validation error naming the element and port, exactly like a type conflict today.
- **Seeds**: a hardware I/O element pins its rate the way a fixed-type port pins its `SignalType` today; an optional schema-level `Rate` field (promoting `.s7diagram`'s Studio-only top-level `dt` into `s7::Schema` itself, where the resolver can actually see it) seeds every otherwise-unconstrained variable. This replaces Studio's `updateSchemaDiscretizationParams` UI rewrite with one real mechanism the compiler runs — shared by Studio and any headless tooling, instead of two hand-written copies that can drift (as flagged in `s7l2/docs/OPEN_PROBLEMS.md`).
- **The rate-changing element** (`Resample`, name not final) is the already-tracked `DEVELOPMENT_PLAN.md` Phase 5 item, now given a precise shape: it declares an input `Variable` rule and an output `RatioOf` rule (or vice versa), with Simulink's Rate Transition semantics as the behavioral template — direction-dependent (hold going to a slower rate, delay/buffer going to a faster one), not a single generic interpolation formula, and parametrized by an explicit rational ratio, never inferred from context.

## 4. Deliberate divergence from Simulink: no automatic insertion

Simulink can auto-insert Rate Transition blocks (*"Automatically handle rate transition for data transfer"*). S7 should not adopt this. It already has an established, stronger rule for the directly analogous type-system problem — `S7_Net_Element_Contract.md`: *"nothing converts implicitly (use `Convert` before a `NetSink` or after a `NetSource`)"* — and `AGENTS.md`'s own guardrails: *"prefer explicit errors around schema/type mismatches over silent coercion."* A rate mismatch between two connected ports should be a validation error naming the element, full stop; the rate-changing element must be placed explicitly by whoever builds the schema, never inserted silently on the model's behalf.

## 5. Clock domains: generalizing what already exists, not inventing a second concept

The wire protocol already has the right discipline for this, just scoped to the network boundary: three timestamp roles (`MODEL_TIME`, `SOURCE_TIME`, `PROCESSING_TIME`), each tied to a declared clock domain (`NODE_INFO.clock_domains`), with an explicit rule — *"Receivers MUST NOT directly compare timestamps from different domains unless configuration explicitly declares a conversion/synchronization relationship."* A hardware element's rate boundary is structurally the same situation as a network peer's clock boundary — its rate is tied to its own physical clock, generally not synchronized with the model's simulated time — so a rate-changing element crossing into/out of a hardware domain should carry (or be checkable against) a clock-domain declaration, rather than inventing a parallel "rate domain" concept distinct from the clock domains the protocol already has. `S7_Terminology.md` currently defines none of "sample rate," "clock domain," or "model time" despite the wire protocol using all three extensively — this should be fixed alongside whichever of this document's pieces get implemented, not left undefined.

## 6. Scoping: inference and validation now, execution and scheduling later

`S7_Architectural_Decisions.md` ADR-007 ("Connections Define Causality") already establishes the needed separation for exactly this kind of question: *"Connections define causality. Schedulers enforce causality. Schedulers do not create causality... execution strategy becomes replaceable; semantics remain independent of implementation."* Section 3's resolver is semantic/structural — what rate relationship exists at each port — and is fully specifiable without first solving how a genuinely multi-rate graph actually *executes*: whether `NodeRuntime::step()` runs at the fastest rate domain's pace and skips slower-domain elements on some steps, whether independently-clocked rate domains get their own schedulers closer to GNU Radio's per-block asynchronous model, or whether a hardware-rate element behaves like `NetSource`/`NetSink` with its own internal buffering thread decoupled from the local step loop. That execution question is real and hard, and is explicitly **out of scope** for this document — it belongs with `DEVELOPMENT_PLAN.md` Phase 5's existing "distributed scheduling and coherence domains" item, broadened to cover local multi-rate execution, not just the network case.

**The degenerate case needs none of that.** Every stage currently planned in `s7l2/docs/VISUAL_NUMERICAL_TESTS_PLAN.md` has no hardware elements and no rate-changing elements — so the resolver, run on any of those schemas, has exactly one rate variable for the whole connected graph, and `NodeRuntime::step()`'s existing single global tick is exactly correct once that is *confirmed*, not merely assumed. Section 3's design is therefore necessary and sufficient to unblock that work, without requiring the harder execution-model question to be answered first.

## 7. Status and what this changes

**Section 3's resolver implemented and mandatory (2026-10-14).** It exists in `s7core`: `Rate` (`s7core/include/s7/rate.hpp`), `Element::declared_rate()` (overridden by `EulerIntegratorT`/`TrapezoidIntegratorT`/`AnalogOscillatorT`), `Schema::rate()`/`set_rate()` (the schema-level seed), and `RateResolver::resolve()` (`s7core/include/s7/rate_inference.hpp`), tested by `s7core_rate_inference_smoke`, and is wired into `Validator::validate()`/`Compiler::compile()` as a mandatory gate (`s7core/src/validation.cpp`) — a rate conflict, or no element/seed pinning a connected set of elements, is a hard validation error, not an opt-in check. It covers the degenerate case this document's section 6 already identified as necessary and sufficient for `VISUAL_NUMERICAL_TESTS_PLAN.md`: one rate per element, shared by every one of its ports — true of every element that exists today. The `PortRateRule::RatioOf` kind (an element with input/output ports at different, explicitly related rates — what the not-yet-existing rate-changing element needs) is not yet built; nothing needs it until that element exists.

Making the gate mandatory immediately failed every existing schema/test with no rate-pinning element and no seed (most of them); this was treated as real fallout to fix, not a reason to loosen the gate. The fix: a side-effect-free `"dt"` field (seconds) on both of `s7core`'s JSON schema-loading paths (`s7runtime`'s own format and the schema-library format), falling back to `s7runtime`'s existing `execution.step_rate_hz`/`simulation.sample_rate_hz` when a schema already sets one of those for its own reasons; a deployed graph (which may not carry an `"execution"`/`"simulation"` block) is seeded directly in C++ from the diagram's own `dt`, already threaded through as `NodePart::model_time_step_ns`; every other affected schema (mostly C++ test schemas with no stake in what rate they run at) got an explicit, arbitrary seed. Full list in `s7l2/docs/OPEN_PROBLEMS.md`'s "Rate/`dt` has no formal model" entry. Studio's local schema runner (`s7studio/src/local_runtime_v2.hpp`, `s7studio/src/local_schema_runner.cpp`) now reads the same `"dt"` seed and, in the interactive run path, is seeded directly from the run's own authoritative `dt` (2026-10-15) — fixed after the mandatory gate was found to have silently broken `s7studio_smoke`, since Studio needs Qt6 and had not actually been built when the gate first landed.

**Nested schemas (2026-10-31).** A nested schema steps once per parent step, so all of its internal rates must equal the rate of the parent connected set it belongs to. A nested schema with an explicit `set_rate` already declared that rate to the parent and checked its internal elements against it. One without its own rate declared nothing, so an internal element pinned to another rate (for example a 1 kHz integrator inside a 100 Hz graph) went undetected. The compiler now gives such a nested schema the rate the parent resolved for it, and the nested compilation rejects any internal element that declares a different rate. This is detection only: the parent rate is not propagated as a seed, so a nested schema still needs its own rate or internal pins for its own validation, as before. `Schema::set_rate` also stores the reduced form and rejects a zero rate, because rates compare field-wise. *Superseded 2026-10-31 by [ADR-024](S7_Architectural_Decisions.md#adr-024):* every nested schema is flattened into its parent, so its internal elements take part in the parent's rate inference and rate domains directly. A nested schema's own rate, when it differs from the seed around it, is declared by its exposed ports (pinning the sets they join, as before) and seeds its elements.

It supersedes the ad hoc "propagate one `dt` value by hand" approach in `VISUAL_NUMERICAL_TESTS_PLAN.md` section 1.3 as the target design, and consolidates the dt-propagation-duplication and rate/resample entries already in `s7l2/docs/OPEN_PROBLEMS.md`.

## 8. Model time and element rate classification (2026-10-31)

Accepted as [ADR-022](S7_Architectural_Decisions.md#adr-022). The status column says what is implemented now; the rest is decided and scheduled in the 0.2.0 work plan, not yet built.

### 8.1 One model-time rate per run

The run's step (`dt`, set by the user in Studio's run dialog, by a deployment's diagram, or by a headless configuration) defines the model-time rate. It is the single source of truth. Every element's rate, whether declared, seeded by the schema or inferred from its connections, must equal the rate of the domain it runs in, and the main domain runs at the model-time rate. A mismatch stops the run before its first step with an error that names the element and both rates. Nothing is resampled or reinterpreted implicitly.

Rates are exact rationals (`Rate`) end to end. Nanoseconds appear only where time is reported or real time is paced, rounded once from absolute model time (`Rate::step_time_ns`), so a step that is not a whole number of nanoseconds (44.1 kHz) neither drifts nor creates a false conflict.

A [sampling-rate sweep](../s7l2/examples/sweeps/README.md) starts an
independent run for each exact model-time rate. A duration-based sweep
executes `floor(duration × rate)` complete steps per run. With opt-in
timing alignment, eligible element times are snapped to the nearest sample
of the element's resolved rate, and each adjustment is reported. Rate-pinned
elements keep their design rate.

### 8.2 Element classification

| Class | What its rate means | Examples | Rule |
|---|---|---|---|
| **Rate-following** | A step size; no meaning of its own in a single-rate domain. | Integrators (`dt`); generators, oscillators, `PWM`, `FrequencyMeter` (`sample_rate_hz`); `Biquad`, `AnalogPrototypeFilter` (coefficients computed from physical frequencies in `adopt_rate`) | Takes the rate of its domain. Created from a document, it declares no rate and adopts the resolved one; a stored `dt`/`sample_rate_hz` is a legacy field. Built in C++ with an explicit rate, it remains a pin. |
| **Rate-authoritative** | Fixed by the outside world. | File sources and sinks, replayed recordings, network streams; sound and other hardware devices (0.3.0) | Declares its rate. The run does not adopt it; a different run rate is an error suggesting a `Resampler`. |
| **Rate-designed** | Built into other parameters that have no rate field. | `FirFilter` taps, `IirFilter` coefficients | Records the rate it was designed for. At another rate it recalculates its parameters exactly where its document keeps the design intent; otherwise it refuses to run. Raw coefficients cannot be recalculated. |
| **Rate-changing** | Connects two rates explicitly. | `Resampler` | The only element whose input and output rates may differ. Splits the graph into rate domains. |

Durations are given in time units (seconds), never in samples. A rate-following element converts them to samples for its domain's rate and refuses to run if the result is not a whole number of samples. Documents that stored sample counts (`start_sample`, `sweep_samples`, `bit_samples`, `period_samples`) are converted on load using the rate they were written at.

An explicitly opted-in simulation sweep may align off-grid element times to the nearest valid sample in each run, with ties rounding later. The adjustment uses the element's resolved domain rate and its valid sample-count range. Each adjusted run reports the requested and effective times. The diagram retains the requested values.

Recalculation is derived each time a graph is compiled. The document keeps the design and is not rewritten when the run rate changes, so repeated changes cannot drift.

### 8.3 Rate domains and the Resampler

A rate domain holds every element that runs at one rate; a graph has one domain per distinct resolved rate, and only a `Resampler` that changes the rate links two of them (a `Resampler` between equal rates is an ordinary element of one domain). Rate inference does not join a `Resampler`'s input connection, so its two sides resolve separately. During run step k (model time k/R), each domain takes every sample at or before that time, floor(k·A/R) + 1 in total, counted exactly in 256-bit integers; domains step in an order that puts each `Resampler`'s input domain first. Each domain runs its own publication, causal-memory staging and rollback phases, so a single-rate graph steps exactly as before. A domain whose rate differs from the model-time rate must be joined to a model-rate domain through `Resampler`s; a graph with several domains needs a model time to be scheduled. Validation therefore refuses a graph whose rate domains are not all connected through `Resampler`s, and a runtime with several domains refuses to step until its model-time rate is set. A nested schema is flattened into its parent (ADR-024); one with a rate of its own pins that rate at its ports, so its elements belong to the domains their resolved rates select.

Two limits apply to graphs with several domains. If a step faults partway, domains that already completed their samples in that step stay advanced; retrying does not repeat them, because each domain counts its own samples, but ADR-021's all-or-nothing guarantee holds per domain step, not per run step, and a retry is exact only as far as ADR-029 states. Observers record once per run step, so a faster domain is observed at the run's rate.

The `Resampler`:

- may declare its output rate (`output_rate_hz`), which pins its output domain: a decimation or interpolation stage whose following elements all follow that rate (added 2026-11-29); without it the output domain takes its rate from its other elements or the run;
- passes values through unchanged when its input and output rates are equal;
- interpolates with order 0 (sample and hold, the default), 1 (linear) or 2 (quadratic);
- stays causal: orders 1 and 2 interpolate between received samples and therefore delay the output by about one input period, rather than extrapolating;
- when it lowers the rate, first applies a linear-phase anti-aliasing low-pass filter (Kaiser-windowed sinc), whose group delay adds to that documented latency.

For F128 and C128, the Resampler rounds the interpolation fraction and its
complement independently from the exact rational sample position. It designs
and applies the anti-aliasing filter in binary128. A quoted decimal
`stopband_attenuation_db` retains binary128 precision in a saved diagram.
The numeric `output_rate_hz` uses the same rational-rate conversion as other
rate declarations.

Feedback that crosses rate domains is rejected for now; signals flow one way between domains. A loop that crosses rates needs its own analysis of causal memory at the boundary and is an open research question.

A round trip such as 48 → 192 → 48 kHz (oversampling) makes the per-rate domains depend on each other in a cycle although no signal flows back. Then, and only then, each rate is divided by round-trip depth ([ADR-033](S7_Architectural_Decisions.md#adr-033)): an element's depth is the largest number of rate-changing `Resampler`s on any path that reaches it, and the graph has one domain per rate and depth, stepped in order of depth. Domains of one rate may be joined directly (a shared `Constant`, a stereo sink fed before and after the round trip), so the runtime then takes samples of all domains in time order, and at equal times in domain order. A cycle of connections through a `Resampler` is still feedback and is refused.

### 8.4 Not covered: hardware clock domains

The [0.3.0 hardware runner](../s7l2/docs/HARDWARE_IO.md) supports named
device-paced audio and SDR profiles. The graph keeps an exact nominal
rate and the provider reports available device readbacks and timing
provenance. Devices on separate oscillators drift independently.
Choosing a shared time reference, tracking drift and aligning samples
across hosts belong to [0.5.0 coherence work](../s7l2/docs/RELEASE_0.5.0.md).

### 8.5 Implementation status

| Part | Status |
|---|---|
| Resolved rates kept in the compiled graph; model time checked against every one; `NodeRuntime::graph_rate()` | Implemented |
| Rational model-time rate for deployments, stream rates and real-time pacing; network stream elements declare their rate | Implemented |
| Rate-following elements adopting their domain's rate (`Element::adopt_rate`, at validation); Studio no longer rewriting `dt`/`sample_rate_hz` | Implemented |
| Durations in time units with loader migration | Implemented |
| Independent sampling-rate sweeps with per-run sample counts | Implemented in Studio and `s7runtime simulate` |
| Design rate for `FirFilter`/`IirFilter`, recorded from a document's saved dt (`record_design_rates`) and when a filter is added | Implemented |
| Rate domains and the `Resampler` (orders 0/1/2, anti-aliasing, pass-through at equal rates) | Implemented |
| Studio: run dialog drives every rate, legacy rate fields hidden, Resampler in the palette, mismatch errors suggest it | Implemented |
| Rate round trips divided by round-trip depth, samples interleaved in time order (ADR-033) | Implemented (2026-12-08) |
| Device-paced audio and SDR, nominal rate and available device readback | Implemented for the named 0.3.0 profiles |
| Feedback across rate domains; alignment of independent hardware clocks | Research |
