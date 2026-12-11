# ARCHITECTURAL_DECISIONS.md

# S7 Architectural Decisions

## Purpose

This document records major architectural decisions made during the design and evolution of S7.

The purpose of this document is:

- to preserve design rationale;
- to avoid repeating past discussions;
- to explain why specific architectural choices were made;
- to provide guidance for future development.

This document follows an ADR-like (Architectural Decision Record) style.

------------------------------------------------------------------------

# ADR-001

## Title

Causality Is The Primary Organizing Principle

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

Many computational systems are organized around:

- time
- events
- processes
- scheduling

During development it became clear that these concepts are secondary.

The true semantic structure of a system is determined by causal relationships.

------------------------------------------------------------------------

## Decision

S7 adopts causality as its primary organizing principle.

Connections define causality.

Time is not fundamental to the computational model.

------------------------------------------------------------------------

## Consequences

Positive:

- simpler formal model;
- supports distributed execution;
- avoids dependence on global clocks.

Negative:

- requires careful reasoning about coherence;
- differs from many conventional frameworks.

------------------------------------------------------------------------

# ADR-002

## Title

Coherence Domains Are First-Class Concepts

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

Many target applications involve:

- SDR
- phased arrays
- acoustic arrays
- synchronized sensors

Global time is often insufficient for describing relationships between signals.

------------------------------------------------------------------------

## Decision

Introduce Coherence Domains as an explicit architectural concept.

Coherence Domains define contexts in which phase and temporal relationships may be established.

------------------------------------------------------------------------

## Consequences

Positive:

- supports SDR applications naturally;
- supports distributed sensing;
- aligns with physical systems.

Negative:

- introduces additional conceptual complexity.

------------------------------------------------------------------------

# ADR-003

## Title

Schema Is Element

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

Hierarchical composition is required.

Special treatment of Schemas would complicate the model.

------------------------------------------------------------------------

## Decision

A Schema is a composite Element.

Schemas may contain:

- Elements
- Schemas

without limitation.

------------------------------------------------------------------------

## Consequences

Positive:

- recursive composition;
- uniform model;
- simplified tooling.

Negative:

- recursive validation becomes necessary.

------------------------------------------------------------------------

# ADR-004

## Title

Schema Is The Unit Of Deployment

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

Deployment metadata often applies to groups of Elements rather than individual Elements.

In this context, node assignment means assignment to runtime instances (deployment nodes), not directly to physical hosts.

Multiple runtime instances may be deployed on a single host.

Examples:

- node assignment;
- execution constraints;
- resource requirements.

------------------------------------------------------------------------

## Decision

The smallest deployable architectural unit is a Schema.

------------------------------------------------------------------------

## Consequences

Positive:

- simpler deployment model;
- natural mapping to processes and nodes;
- supports multi-instance deployment on one host for isolation and scaling.

Negative:

- fine-grained deployment requires schema decomposition.

------------------------------------------------------------------------

# ADR-005

## Title

State Belongs Only To Element Instances

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

Discussion revealed ambiguity regarding Schema State.

The concept introduced unnecessary complexity.

------------------------------------------------------------------------

## Decision

State belongs exclusively to Element Instances.

Schemas define structure.

Schemas do not possess state.

------------------------------------------------------------------------

## Consequences

Positive:

- cleaner formal model;
- simpler runtime architecture;
- clearer ownership rules.

Negative:

- snapshots must be represented as collections of Element states.

------------------------------------------------------------------------

# ADR-006

## Title

step() Replaces tick()

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

The term:

`tick()`

implies a global clock.

S7 intentionally avoids making global time fundamental.

------------------------------------------------------------------------

## Decision

The preferred evaluation method name becomes:

`step()`

------------------------------------------------------------------------

## Rationale

A step represents a local causal transition:

`(State, Inputs) → (State', Outputs)`

------------------------------------------------------------------------

## Consequences

Positive:

- avoids implicit time semantics;
- aligns with Formal Model.

Negative:

- requires migration of legacy code.

------------------------------------------------------------------------

# ADR-007

## Title

Connections Define Causality

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

The role of Scheduler was examined.

A distinction emerged between:

- semantic causality;
- execution strategy.

------------------------------------------------------------------------

## Decision

Connections define causality.

Schedulers enforce causality.

Schedulers do not create causality.

------------------------------------------------------------------------

## Consequences

Positive:

- execution strategy becomes replaceable;
- semantics remain independent of implementation.

------------------------------------------------------------------------

# ADR-008

## Title

Cycles Require Causal Memory

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

Feedback loops are required for dynamic systems.

Unrestricted cycles lead to algebraic loops.

------------------------------------------------------------------------

## Decision

A cycle is valid only if it contains at least one Causal Memory Element.

Examples:

Valid:

`Adder → Delay → Adder`

Invalid:

`Adder → Gain → Adder`

------------------------------------------------------------------------

## Consequences

Positive:

- well-defined execution semantics;
- predictable behavior.

Negative:

- cycle validation required.

------------------------------------------------------------------------

# ADR-009

## Title

Schema Validation Precedes Execution

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

Invalid graphs should never reach Runtime execution.

------------------------------------------------------------------------

## Decision

Every Schema must pass validation before compilation and execution.

Validation includes:

- type checking;
- connection checking;
- cycle checking;
- metadata checking.

------------------------------------------------------------------------

## Consequences

Positive:

- simpler Runtime;
- earlier error detection.

Negative:

- additional compilation stage required.

------------------------------------------------------------------------

# ADR-010

## Title

Executable Graph Is A Runtime Artifact

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

Runtime execution requires a representation optimized for scheduling and traversal.

------------------------------------------------------------------------

## Decision

Schema Definitions are compiled into Executable Graphs.

Executable Graphs are Runtime artifacts.

They are not part of the Formal Model.

------------------------------------------------------------------------

## Consequences

Positive:

- runtime optimization opportunities;
- implementation flexibility.

------------------------------------------------------------------------

# ADR-011

## Title

Observation Is Independent From Computation

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

Previous architectures embedded observation elements into computational graphs.

This created semantic coupling.

------------------------------------------------------------------------

## Decision

Observation becomes an independent subsystem.

Observation consumes information but never participates in computation.

------------------------------------------------------------------------

## Consequences

Positive:

- cleaner architecture;
- dynamic observation;
- easier tooling.

Negative:

- separate Observation infrastructure required.

------------------------------------------------------------------------

# ADR-012

## Title

Probe Is Not A Functional Graph Element

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

Probes were originally considered computational elements.

Further analysis showed they belong to observation infrastructure.

------------------------------------------------------------------------

## Decision

Probes are Observation concepts.

They are not Elements.

They are not part of the Functional Graph.

------------------------------------------------------------------------

## Consequences

Positive:

- preserves semantic purity;
- supports dynamic attachment.

------------------------------------------------------------------------

# ADR-013

## Title

Observation Is Read-Only

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

Observation systems must not affect execution semantics.

------------------------------------------------------------------------

## Decision

Observation may:

- inspect;
- record;
- stream.

Observation may not:

- modify state;
- modify causality;
- modify scheduling.

------------------------------------------------------------------------

## Consequences

Positive:

- reproducibility;
- predictable behavior.

------------------------------------------------------------------------

# ADR-014

## Title

Headless First Runtime

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

Target systems include:

- SDR devices;
- embedded Linux systems;
- remote nodes;
- distributed deployments.

GUI availability cannot be assumed.

------------------------------------------------------------------------

## Decision

All Runtime functionality must be available without Studio.

Studio becomes a Runtime client.

------------------------------------------------------------------------

## Consequences

Positive:

- embedded deployment;
- automation;
- remote operation;
- allows multiple headless runtime instances on one host.

------------------------------------------------------------------------

# ADR-015

## Title

Explicit Network Boundaries

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

Distributed systems often hide communication details.

This complicates reasoning about behavior.

------------------------------------------------------------------------

## Decision

Network communication remains visible.

NetSource and NetSink are explicit Functional Graph Elements.

------------------------------------------------------------------------

## Consequences

Positive:

- easier debugging;
- clearer semantics;
- predictable deployment behavior.

------------------------------------------------------------------------

# ADR-016

## Title

Deployment Is Independent From Computation

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

Functional semantics should not depend on execution location.

------------------------------------------------------------------------

## Decision

Deployment is represented separately from the Functional Graph.

Deployment affects location, not meaning.

------------------------------------------------------------------------

## Consequences

Positive:

- portability;
- easier scaling;
- cleaner architecture.

------------------------------------------------------------------------

# ADR-017

## Title

Metadata-Driven Architecture

------------------------------------------------------------------------

## Status

Proposed

------------------------------------------------------------------------

## Context

Future Runtime, Studio and Observation systems require structured information about Elements.

Modern C++ offers:

- templates;
- constexpr;
- attributes;
- future reflection capabilities.

------------------------------------------------------------------------

## Decision

S7 should evolve toward a metadata-driven architecture.

The exact implementation mechanism remains open.

Possible implementations:

- templates;
- macros;
- generated metadata;
- C++ reflection.

------------------------------------------------------------------------

## Consequences

Positive:

- simpler Element development;
- powerful tooling;
- reduced boilerplate.

Negative:

- metadata model remains to be designed.

------------------------------------------------------------------------

# ADR-018

## Title

No Dedicated DSL At Current Stage

------------------------------------------------------------------------

## Status

Accepted

------------------------------------------------------------------------

## Context

A dedicated language could eventually describe Elements and Schemas.

Such development would significantly increase project complexity.

------------------------------------------------------------------------

## Decision

S7 will use modern C++ as its implementation language.

No dedicated DSL will be introduced at this stage.

------------------------------------------------------------------------

## Consequences

Positive:

- focus remains on Runtime architecture;
- lower maintenance burden;
- faster progress.

Negative:

- some abstractions remain tied to C++.

------------------------------------------------------------------------

# ADR-019

## Title

Layered Licensing: LGPL Runtime, GPL Applications

------------------------------------------------------------------------

## Status

Accepted (2026-10-21, by the maintainer)

------------------------------------------------------------------------

## Context

S7 was distributed under GPL version 2 only. Studio uses Qt Graphs and
Qt Quick 3D, which are available only under GPL version 3 or a commercial
license, so GPL-2.0-only Studio binaries could not be distributed compliantly.

Element plugins are loaded into the runtime and Studio processes and link
`s7core`. Plugins of hardware or instrument vendors may not be free software,
and applications may want to embed the headless runtime.

Documentation, example models and protocol fixtures are copied into other
people's work and other implementations.

------------------------------------------------------------------------

## Decision

- The runtime and the plugin SDK (`s7core`, `s7io`, `s7observe`, `s7net`,
  `s7transport`, `s7runtime`, `s7noise`) are LGPL-3.0-or-later.
- Studio and `s7ctl` are GPL-3.0-or-later with an additional permission under
  GPLv3 section 7 to be combined with plugins that use only the plugin
  interface.
- Other code (tests, tools, `s7py`) is GPL-3.0-or-later.
- Documentation is CC-BY-4.0; example models and conformance fixtures are
  CC0-1.0; the reference plugin `s7spectral` is MIT-0.
- Every file states its license in SPDX form, checked with REUSE.

`LICENSING.md` at the repository root is the authoritative description.

------------------------------------------------------------------------

## Consequences

Positive:

- Studio binaries can be distributed with Qt Graphs and Qt Quick 3D;
- plugins and applications embedding the runtime may use any license;
- protocol specifications, examples and fixtures can be reused freely.

Negative:

- the LGPL runtime must not depend on GPL-only code, including Qt modules
  that are GPL-only;
- moving code between the runtime and Studio can change its license.

------------------------------------------------------------------------

# ADR-020

## Title

Independent Control and Data Listeners with Explicit Data Security Profiles

## Status

Accepted 2026-10-23 by the maintainer; required before the 0.1.0 preview.

## Context

Headless implementations in Python and other languages should be able to
implement authenticated control independently of bulk data. Loopback and
explicitly trusted LAN deployments on constrained devices need a data path
without mandatory payload encryption. No Raspberry Pi performance result is
claimed; throughput and CPU cost must be measured on the target device.

## Decision

Support independent `/control` and `/data` listeners within one runtime and
transport. In split mode control requires mTLS client certificates and retains
certificate role/pinned-fingerprint mutation authorization. A control client
opens no implicit data connection. Shared listeners remain available.

Data defaults to `mtls`. An operator may explicitly select `trusted_plaintext`
for loopback or a trusted LAN. Both local node policy and committed deployment
endpoints declare that choice. Plaintext data uses claimed node UUIDs and
relies on network trust; control authentication does not authenticate that
separate socket. It provides no cryptographic confidentiality, packet integrity
or proof of peer identity. Do not add per-packet cryptography to this mode or
automatically fall back from an encrypted connection.

Listener advertisement and configuration are language-neutral. The binary
wire format, explicit graph boundaries, per-stream sequencing, ACK/RESUME,
backpressure and restart-fault semantics remain unchanged. Local observation
continues to use memory. Networked observation APIs are separate work.

## Consequences

Implementations can keep control on mTLS while choosing encrypted or trusted
plaintext data. A plaintext data listener never accepts control operations.
Deployments must describe separate endpoints and their security profiles;
applications must display plaintext as a network-trust policy rather than
certificate-authenticated data. See the [configuration and interoperability
guide](../s7l2/docs/SPLIT_TRANSPORT.md).

------------------------------------------------------------------------

# ADR-021

## Title

All-or-Nothing Publication of a Faulting Runtime Step

## Status

Accepted 2026-10-31 by the maintainer.

## Context

`NodeRuntime::step()` already restored every published output when a
direct-feedthrough element or a coupled trapezoid trial threw. A fault in a
causal-memory element restored only that element's outputs. The direct outputs
of the failed step and the memory outputs published at its start stayed
visible while the step count did not advance. The values staged by the memory
elements that had already run were then discarded, so the next step repeated
one step's state instead of continuing it.

## Decision

A step that throws in any phase publishes nothing. Direct outputs and the
memory outputs published at the start of the step return to their pre-step
values. The step count does not advance. The values staged by the previous
successful step are kept and published by the next successful step. Memory
elements stage into a second buffer that becomes current only after every
memory element and coupled trial has succeeded.

The guarantee covers published outputs and staged values only. Private element
state (for example a filter's delay line or a nested schema's runtime) and
external side effects that advanced before the fault are not rolled back.
Since [ADR-024](#adr-024) a nested schema in a graph is flattened, so its
elements are covered like any other; only a standalone `Schema` keeps a
private runtime.

## Consequences

After a fault, observers see the last completed step, and a retried step
continues exactly where the failed one began for elements whose state is their
published output. Each causal-memory output carries one more staging buffer;
no extra copy is made per step. `s7core_step_rollback_smoke` checks faults in
direct elements and in the first and last memory elements, on the first step
and on consecutive steps, against an unfaulted run.

------------------------------------------------------------------------

# ADR-022

## Title

One Model-Time Rate per Run, Classified Element Rates and Explicit Resampling

## Status

Accepted 2026-10-31 by the maintainer. Implemented 2026-10-31 except the items listed as research; see the [sample rate model, section 8](S7_Sample_Rate_Model.md#8-model-time-and-element-rate-classification-2026-10-31).

## Context

Model time was set in three ways that did not agree. Studio overwrote every element's `dt` and `sample_rate_hz` with the run's step before each run. Deployments rounded `dt` to whole nanoseconds, which cannot represent 44.1 kHz and conflicted with elements declaring it exactly. Setting model time checked only elements that declared a rate, not rates seeded by the schema. Durations were stored as sample counts, and filter coefficients silently changed meaning at a new rate.

## Decision

The run's step is the single source of truth for model time. It is an exact rational rate end to end; nanoseconds are only rounded once, from absolute time, for reporting and real-time pacing. Every element's resolved rate must equal the rate of its domain, and the main domain runs at the model-time rate. A mismatch stops the run and suggests a `Resampler`.

Elements are classified by what their rate means. Rate-following elements take their domain's rate. Rate-authoritative elements (files, recordings, streams, hardware) keep theirs and are checked. Rate-designed elements record their design rate and recalculate their parameters at compile time where their design intent allows, otherwise they refuse to run. Durations are always in time units. Documents are not rewritten when the run rate changes.

A different rate requires an explicit `Resampler`, which S7 never inserts. It passes values through at equal rates, interpolates causally with order 0 (default), 1 or 2, and filters against aliasing when it lowers the rate. It splits the graph into rate domains that step on an exact rational schedule. Feedback across rate domains is rejected until it has been researched.

## Consequences

A run either has one consistent model time or does not start. Changing `dt` in the run dialog never edits the design. A file, stream or device at another rate needs a visible resampling step, with a documented latency. Existing documents keep loading: stored sample counts are converted using the rate they were written at, and stored `dt`/`sample_rate_hz` values of rate-following elements become legacy fields. Rate-following elements built in C++ with an explicit rate remain pins for now; the 0.2.0 work plan includes reviewing such tests. Hardware clock domains, drift and networked audio are 0.3.0 research. In a graph with several rate domains, ADR-021's all-or-nothing rule holds per domain step: a fault partway through a run step leaves domains that already completed that step advanced, and retrying does not repeat them. Within the faulting domain, the retry is exact only as far as ADR-021 reaches: a Resampler, like any element with private state, has already advanced when a later element of its domain step fails, so the retry cannot be exact ([ADR-029](#adr-029)).

------------------------------------------------------------------------

# ADR-023

## Title

SDR Sample Formats: CU8 Converts Normalized Only, 12-Bit I/Q Is CI12, Types Added to the Wire Catalog Are Advertised

## Status

Accepted 2026-10-31 by the maintainer. Implemented 2026-10-31.

## Context

S7's integer and complex integer types exist for SDR I/Q. The common devices deliver: RTL-SDR unsigned 8-bit offset binary whose measured zero is near 127.4, not 128; HackRF signed 8-bit; ADALM-Pluto (AD9361/AD9363), LimeSDR, USRP sc12 and Airspy signed 12-bit, either packed (3 bytes per I/Q pair) or in 16-bit words aligned low (Pluto receive) or high (Pluto transmit). `Convert` in value mode treated CU8 codes as plain unsigned numbers and clipped half their range into signed types. S7 had no complex 12-bit type, so 12-bit I/Q travelled as CI16 at 4/3 of its native width, and normalized CI16 read low-aligned 12-bit data at 1/16 of full scale. The wire protocol required every implementation to transport every listed type, so a new type could not be added without breaking existing nodes.

## Decision

`Convert` refuses value mode to or from CU8: an offset-binary code has no plain numeric value. Normalized CU8 is (c − 128)/128 by convention; DC is removed explicitly in the graph. Signed↔unsigned normalized conversions are refused when the element is created.

CI12 (`0x0207`) is a pair of I12, stored as two 16-bit integers restricted to the 12-bit range and packed on the wire like I12 (in-phase then quadrature, 3 bytes per element). An SDR element publishes samples at its converter's native width (CU8, CI8, CI12, CI16); 12-bit samples are never published as CI16, so normalized conversion gives full scale on every device and CI12 → CI16 normalized gives the high-aligned transmit format.

Every node transports the original v1 catalog (wire ids up to `0x0206`). `NODE_INFO.data_protocol.signal_types` lists every type a node transports; a node that lists none has the original catalog. The deployment client refuses a stream whose type an end does not list, before anything is prepared. Later types are added the same way, without a new packet version.

## Consequences

Diagrams that converted CU8 in value mode, or signed↔unsigned in normalized mode, are now validation errors instead of producing wrong values or failing at the first step; no example in the repository did either. CI12 streams run only between nodes of this version or later, and an older node is refused with a message naming the stream, type and node. CI12 has the same arithmetic as the other complex integer types, saturating or wrapping at 12 bits. The catalog has 27 types, which adds template instantiations and compile time.

------------------------------------------------------------------------

# ADR-024

## Title

A Nested Schema Behaves Exactly Like Its Inlined Contents

## Status

Accepted 2026-10-31 by the maintainer. Implemented 2026-10-31; revised after review the same day to flatten nested schemas with a rate of their own as well.

## Context

A nested schema ran as one element with direct feedthrough and its own private runtime. A feedback loop through it was therefore rejected even when every path inside it crossed causal memory. The everyday case is a plant model packaged as a subsystem, with an integrator from its input to its output, in a control loop. Inlined, that graph is valid. Packaged, it needed an extra outer `Delay`, which added a step of latency and changed the results. "Schema is Element" held for structure but not for behavior. Nested exposed ports also carried only F64 and C64, internal errors surfaced only at compilation, and a fault later in a step could not roll back a nested schema's internal state. Simply declaring such a schema causal memory would be wrong: a causal-memory element publishes what it computed in the previous step, so the schema's outputs would arrive one step late.

## Decision

The compiler and the validator flatten every nested schema of the graph they check, after checking element ids per schema. Each is replaced by its elements under path ids (`plant/integrator`). Each exposed port becomes a typed wire (`SchemaPort`) that validation, type and rate inference and the cycle check treat as an ordinary direct-feedthrough element. The compiler never steps a wire: it binds consumers to the driving output. All checks, scheduling, rate domains and step rollback then apply to the flattened graph. Feedthrough is therefore determined per path, so a loop may close through internal causal memory, and a loop through a direct path is still rejected.

A nested schema keeps a rate of its own when it differs from the rate seeding the schema around it (including when that schema has no seed): its exposed ports declare it, pinning the connected sets they join exactly as the schema element's declared rate did, and it seeds the schema's internal elements. A nested schema without a rate, or with the surrounding seed, simply shares the surrounding seed.

Flattening belongs to one compilation. Documents and deployed diagrams keep their nested schemas. A nested schema is placed on one node as a whole, and each node flattens its own part, so flattening never moves or creates a network boundary. A stream may start or end at a nested schema's exposed port.

A flattened nested schema keeps its id for addressing: its outputs (`NodeRuntime::output_of("plant", j)`, observers and probes) and its instance UUID resolve to the element outputs behind its exposed outputs. Errors name the schema's ports as before ("Input port 0 of 'plant' is unconnected") or the internal element by path.

## Consequences

Graphs that were valid before give bitwise-identical results, since the same operations run on the same values. Graphs with loops through internal causal memory, and implicit-trapezoid derivatives through a nested schema's stateless elements, become valid exactly when their inlined form is. Nested exposed ports accept every signal type, and inference runs across the boundary under the declared port types. Validating a parent now reports errors inside its nested schemas. A fault is rolled back exactly as for the inlined graph (ADR-021): published outputs and staged causal-memory values, now including those inside nested schemas, but not private element state such as a filter's history. The per-instance nested runtime and its copying are gone.

Two rate details follow the inlined form as well. A nested schema whose own rate equals the surrounding seed no longer pins its connected set; its rate only seeds, like the parent's. A nested schema without a rate, in a parent without a seed, does not lend its internal subgraphs that are not connected to its ports the rate the parent resolved for it; they need a seed or a pin as they would inlined.

Only a `Schema` stepped on its own, outside a compiled graph, keeps a private runtime, with F64/C64 exposed ports. Element ids are checked for uniqueness in each schema before flattening; a top-level id containing `/` or `:` that equals a path id is reported as a duplicate. Cycles that cross nodes through streams are still not validated as a whole. That gap predates this decision and is also recorded in the open problems.

------------------------------------------------------------------------

# ADR-025

## Title

Sample-Frame Profile and Bounded Immutable Ownership, Preserving Causal Execution

## Status

**Accepted 2026-11-12 by the maintainer; C++/Python/Java frame services implemented.** Approval
covers the transport-only contract. The maintainer subsequently authorized raw
audio and independent lossless compression; its implemented encoding contract is
in the [C++ service guide](../s7l2/docs/FRAME_TRANSPORT.md). Deployment/capability
integration remains pending. Graph commit/failure/bulk execution, OS audio devices
and perceptual codec policies remain follow-up decisions. The frame contract is
[S7_Sample_Stream_Profile.md](S7_Sample_Stream_Profile.md).

Compatible Python/Java services and shared raw/LZ4/Zstandard fixtures are now
checked against all three implementations; see the
[interoperability guide](S7_Frame_Interoperability.md). This does not enable
runtime deployment or advertise frame capabilities automatically.

The maintainer subsequently requested element-library and Studio integration.
Explicit `NetFrameSource`/`NetFrameSink` scalar adapters now preserve one logical
frame per evaluation and use bounded runtime endpoint batching. Failed domain
samples notify their elements; these boundaries latch a fault and refuse retry
rather than silently advancing consumption/publication. Legacy retry behavior,
causal-memory ordering and completed rate-domain progress remain unchanged.
See [frame elements](../s7l2/docs/FRAME_ELEMENTS.md). Bulk execution, automatic frame
routing/capability negotiation and aggregate deployment admission remain separate.

## Context

Wire v1 already batches numeric values and supports ordered replay. The current
NetSource/NetSink nevertheless call the endpoint for one value per logical step.
Hardware streams also need simultaneous channel layout, frame positions, clock
provenance and source/sink loss information. Faster hardware should not encounter
an architectural limit derived from the current bench's Ethernet speed.

The [initial measurements](../s7l2/docs/performance/transport-2026-11-12/README.md)
establish only verified host transport baselines. They do not qualify device
timing, production graph throughput or a new scheduler. An in-memory scalar-call
comparison also changed actual packetization, demonstrating why API calls,
packets and logical samples must remain distinct.

## Decision

1. Introduce an explicitly advertised `sample_frames_v1` profile using the
   existing v1 framing and a critical SAMPLE_FRAMES extension. A frame contains
   one value per named channel at a declared grid position. Frame rate and packet
   sequence have separate meanings; native types and explicit resampling remain intact.
2. Use bounded immutable owned leases and an explicit borrowed/copy API, with
   whole-frame partial results, cancellation and byte/frame resource quotas.
   Keep consumption ACKs/replay; defer receiver-credit messages until needed by
   evidence. This does not promise zero-copy networking or durable sample replay.
3. Keep strict loss behavior. Unknown source time/counts stay unknown. Use
   an ordered terminal fault marker after the already sealed valid prefix, with
   a reserved bounded slot, then explicit authorized recovery into a new segment.
   This accepted new-profile fault behavior does not change legacy
   scalar stream faults implicitly.
4. Implement the transport service first. Recommend channel-wise scalar ports
   at future frame boundaries. Preserve logical sample evaluation, causal-memory
   publication and rate-domain rules. Review graph commit/failure/lease handling
   separately before any T4 adapter or bulk execution change. A packet/block is
   never silently substituted for a model step.

## Consequences

New profile combinations are admitted only when both nodes advertise support;
unsupported nodes reject deployment. Shared C++/Python/Java fixtures precede
interoperability claims. Metadata, counters, source timing and delivery guarantees
remain explicit. The fault-only packet is a profile-specific exception
to nonempty numeric payload, not a relaxation for legacy wire streams.

Acceptance authorizes transport implementation of the profile document. It does
not claim that support exists or change current runtime behavior by itself.
Implementation and conformance checks must enforce the specified event schemas
and resource accounting before capability advertisement. The audio/compression
[research](S7_Audio_and_Frame_Compression_Research.md) records the follow-up scope.

------------------------------------------------------------------------

# ADR-026

## Explicit hardware boundaries and independent providers

**Status:** Accepted design direction, 2026-11-16. Initial implementation has
mock-backed verification and limited opt-in hardware evidence; broader
device/performance qualification remains pending.

## Context

S7 needs sound and SDR sources/sinks without coupling graph evaluation to a
device callback, changing causal semantics, or requiring access to a private
radio library. Exact nominal rate equality does not qualify independent clocks.

## Decision

1. Keep public sound implementation independent, with both PortAudio and native
   Linux PipeWire providers. Public SDR elements support optional SoapySDR and
   external private/future providers through an installed hardware SDK.
2. Keep private AD936x implementation/dependencies outside public S7. Never
   fetch, copy or bundle them in public builds/packages. Device profiles must
   distinguish stock Pluto connectors from modified Pluto/LibreSDR channel use.
3. Preparation and activation belong to an explicit run owner. Metadata, schema
   loading, compilation and offline validation never open hardware. A block of
   N simultaneous frames remains N ordinary scalar graph evaluations.
4. Preserve exact model rates, explicit formats/conversions, instance-owned
   resources, bounded handoff and whole-frame partial results. Unknown timing,
   native-format, identity and continuity evidence remains unknown.
5. Observed loss faults the boundary; existing failed-domain notifications latch
   irreversible I/O so ordinary retry cannot consume/emit replacement samples.
   Recovery requires a new explicit segment. Output acceptance is not DAC
   presentation; emergency callback output is counted separately.

## Initial scope and consequences

The first run owner admits one hardware boundary and one rate domain. Capture
availability/playback capacity pace scalar execution without another timer.
It rejects multi-boundary/duplex clocks before preparation. Copy transfers ship
first; no buffer-loan API is advertised. Audio playback prefills its admitted
queue; SDR playback prefills one block. Stop/completion abort pending output.
Broader hardware qualification, graceful drain, shared-session duplex, independent-clock matching,
timing anchors and Studio/network-service activation are separate qualifications.
These restrictions add no new wire/deployment semantics.

The [hardware contract](S7_Hardware_IO_Contract.md) specifies the broader target;
the [implementation guide](../s7l2/docs/HARDWARE_IO.md) records actual support.
The [live test report](../s7l2/docs/HARDWARE_IO_LIVE_TESTS.md) records the first
audio/radio experiments and failure-path fixes without changing these semantics.

------------------------------------------------------------------------

# ADR-027

## Explicit stream causality and outgoing-first static deployment schedules

**Status:** Accepted, 2026-11-17. Initial C++ implementation; real-plant loop
qualification remains pending.

## Context

A stream carries values; transport latency does not initialize model state.
A valid flattened graph can nevertheless stall when each serial node reads an
unrelated incoming stream before publishing ready outgoing work. The
[research record](../s7l2/docs/CROSS_NODE_CAUSALITY_RESEARCH.md) cites Lee–Seshia
§6.3 and Ptolemy Dataflow §3.1.2 for initialized feedback, Pino/Bhattacharyya/Lee
§5 for partitioning, and MIT/Stanford teaching material for causal and resource
waits. The [fourth spike](../s7l2/docs/CROSS_NODE_CAUSALITY_PHASE4.md) found that
an outgoing-first static order recovered independent-stream throughput while
retaining less dispatch/wakeup cost than the tested incremental queues.

## Decision

1. A stream is a direct communication boundary, never implicit causal memory.
   Every direct-feedthrough cycle requires explicit memory (`Delay`,
   `PreviousValue`, or an element declaring `Feedthrough::None`), including
   paths through nested schemas. Stateful direct feedthrough is not memory.
2. Before any deployment request, the shared Studio/s7ctl client validates the
   complete flattened graph using registered element factories. It then builds
   a global precedence graph from the actual node fragments, adding each
   generated send-before-receive edge. Eligible sends precede ordinary work;
   receives follow ordinary ready work. Node UUID/flattened element ID resolve
   ties. Each node receives its projection as versioned configuration metadata.
3. Each receiving node checks that the combined serial orders and stream edges
   are acyclic, without loading remote-only plugins. Its compiler checks that
   its requested order contains every real causal element exactly once and
   respects actual local dependencies after nested-port aliases are resolved.
   Unknown, duplicate, missing, memory or misordered entries fail preparation.
4. `NodeRuntime` remains serial. Publication, memory staging, numerical phases,
   model time, clock admission, ACK policy and failure handling do not change.
   No per-step readiness polling, queue or global barrier is introduced.
5. Nodes advertise `causal_schedule_versions: [1]`; absence means unsupported.
   The client refuses a scheduled network deployment to an unsupported node
   before any PREPARE. Configuration digests include the schedule. Existing
   verified-certificate/key-purpose/pin control authorization remains required;
   schedule fields never authorize a mutation.

## Scope and consequences

The initial distributed planner supports one rate domain, with no rate-changing
elements or coupled numerical regions. Rate/type validation stays strict at
node compilation. Where a diagram omits its model rate, structural preflight
checks factories, wiring, types and cycles without inventing a rate; unresolved
timing remains a preparation error. Ordinary local graphs retain their default
compiler order. Explicit schema `causal_order` metadata is an optional checked
compiler input, expressed in real flattened IDs, excluding memory and virtual
schema ports.

This is not a proof of arbitrary bounded-channel liveness, a process-crash
recovery protocol, or global step atomicity. Early network effects remain
outside local rollback (ADR-021). Multi-rate distributed execution, new queue
wakeup/suspension APIs, broader fan-out and real-device timing qualification
remain separate work. See the
[implementation and loop-test guide](../s7l2/docs/DISTRIBUTED_CAUSAL_SCHEDULE.md).

------------------------------------------------------------------------

# ADR-028

## Hardware realizes continuous device settings; S7 accepts and reports them

**Status:** Accepted, 2026-11-25 by the maintainer (decision D4 of the
[simulation and observation performance plan](../s7l2/docs/SIMULATION_OBSERVATION_PERFORMANCE_PLAN.md)).

## Context

The SoapySDR provider refused a stream unless the device read back exactly the
requested sample rate, frequency, bandwidth and gain. Devices realize the
closest value their synthesizers and gain stages allow. On an AD9361,
100.1 MHz reads back as 100,099,998 Hz and 2.4 MS/s as 2,399,998 S/s, so
ordinary requests and the bundled receive example failed. The rejected
difference is about a thousand times smaller than the ±25 ppm crystal
uncertainty of such devices.

## Decision

1. Continuous settings (sample rate, frequency, bandwidth, gain) are accepted
   at the value the device realizes. The provider reports both requested and
   realized values in the stream descriptor (`requested_<setting>` and
   `<setting>` per channel, plus the sample-rate deviation in ppm). Runners
   show them, so nothing changes silently.
2. Model time keeps the nominal (requested) rate. The realized rate is
   reported, not substituted. Using the realized rate as model time would be a
   separate semantic decision.
3. Discrete settings (antenna, gain mode) are not rounding. A readback mismatch
   means the device refused the choice, and preparation fails.
4. An explicit `rate_tolerance_ppm` remains an opt-in strict check of the
   sample rate. No other tolerance options are added.

## Consequences

Out-of-range requests clamped by a driver are accepted and visible in the
report, not refused. Users and tools that need a stricter rate guarantee state
it with `rate_tolerance_ppm`.

------------------------------------------------------------------------

# ADR-029

## A retry after a fault reports when it cannot be exact

**Status:** Accepted, 2026-11-25 by the maintainer (decision D5 of the
[simulation and observation performance plan](../s7l2/docs/SIMULATION_OBSERVATION_PERFORMANCE_PLAN.md)).

## Context

ADR-021 restores published outputs after a failed step, not private element
state. Every element with private state that stepped before the failing
element advances once more when the step is retried. Examples are filters,
oscillators, PWM, sources and the Resampler. Most of these diverge silently;
a Resampler throws on the retry. ADR-022 claimed that a multi-rate retry
continues exactly. The headless runtime retries the same graph after
`RECOVER_STREAM`.

## Decision

1. ADR-022's claim is corrected. Exact retry is limited to what ADR-021
   covers.
2. `NodeRuntime` records each failed step after which a direct-feedthrough
   element with private state (`has_state`) had already stepped or started.
   It is conservative: an element whose state is only its published output
   counts too. Memory elements count as exact when their state is their
   published output. An element that keeps more (a rising-edge
   `ControlledIntegrator`'s previous reset input) declares it with
   `Element::memory_state_is_published() == false`: `NodeRuntime` steps such
   elements after the other memory elements, which leaves results unchanged
   because each published value is restored right after its element steps.
   A fault in another memory element then cannot leave their state advanced.
   A retry is reported as inexact only when a fault still follows one of them.
   `NodeRuntime::retry_exactness()` reports the count and the elements of the
   latest such fault. (Amended 2026-11-28; plugin API v6.)
3. The headless node logs `runtime.execution.retry_inexact elements=...`.
   It reports the count and elements in the optional
   `STREAM_STATUS.execution` member (S7_Control_Protocol_MVP.md).
4. Exact retry for elements with private state is deferred to general state
   snapshots ("Snapshots/restore" on the roadmap), not to a per-element commit
   hook in the plugin ABI.
5. **Amended 2026-11-30 (maintainer, option B): network boundaries keep one
   value per committed step across a retry.** Without it, a retried step
   sent a `NetSink`'s value twice and made a `NetSource` skip one: the
   consumer received `1 2 3 3 4`, or committed `1 2 4 5`. `NodeRuntime` now
   calls `Element::on_step_repeats()` (plugin API v7) on each element the
   failed sample reached, the direct elements that stepped or started and
   the memory elements up to the faulting one, after `on_step_failure()`.
   `NetSink` / `NetArraySink` that sent in the failed attempt do not send
   again; `NetSource` / `NetArraySource` that received give the retry the
   same value. The value already sent stands; if the retry computes a
   different one, item 2 reports the retry as inexact. s7py does the same.
   Rejected: latching the stream as frame boundaries do (recovery would need
   a redeployment) and documenting the duplicate (it breaks the G3 rule that
   no network value is invented).

## Consequences

Nothing changes in how steps execute, and no per-step cost is added. Silent
divergence after recovery becomes visible. Studio local runs and `s7hw`
still end at the first fault.

------------------------------------------------------------------------

# ADR-030

## Studio controls an embedded node built from the headless node's code

**Status:** Accepted, 2026-11-29 by the maintainer ("Studio's own in-process
runner should be a stripped headless node ... We should literally reuse C++ s7
node code in the studio"; to be in place for 0.2.0).

## Context

The Architecture Overview says "S7 Studio is a runtime client. Studio is not
part of runtime execution"; ADR-014 makes all runtime functionality available
without Studio; observation is a runtime service. The implementation
contradicted this:
- `s7runtime` was an executable; its node code (`runtime_service.cpp`,
  `control_plane.cpp`, `plugin_loader.cpp`) was recompiled into each test, and
  Studio compiled its own copy of the plugin loader.
- Studio ran local diagrams in its own runner (`LocalSchemaRunner`,
  `local_runtime_v2.hpp`): another JSON-to-schema builder (three existed, with
  different support for `causal_order`, file I/O elements and rate seeds),
  another stepping loop, and features the node lacked (device-paced runs,
  observation, pause, step limits), while it lacked the node's deployment
  checks, pacing, identity, network transport and stream status.
- A diagram's network boundaries could not behave in a local run as they do
  on a node.

## Decision

1. **One node library.** The node is a library (`s7node`) used by the
   headless executable, the tests and Studio. There is one JSON-to-schema
   builder (s7core `SchemaLibraryLoader`).
2. **Layers.**
   - *Node core*, a C++ API: deploy a node part (stage with the node's
     checks, activate), run it (paced on the model-time grid, as fast as
     possible, or by a device's clock through the plugins' live-run hook),
     pause, resume, stop, step limits, stream status and recovery, and
     observation (below).
   - *Control plane*: the control protocol (S7_Control_Protocol_MVP.md),
     authorization and persistence, an adapter over the core. Only headless
     nodes serve it.
   - *Transport*, chosen when the node is created.
3. **Studio is the editor, control panel and viewer of an embedded node.**
   The embedded node is a node like a headless one, minus the control-protocol
   server: Studio calls the core directly. Run deploys the diagram's local
   part to it through those calls; Deploy sends the parts placed on remote
   nodes over the control protocol. The embedded node checks what it is given
   exactly as a headless node does.
4. **Observation is a node service.** The core reports each committed step to
   in-process observers; Studio's viewers (and their observer wires) are such
   observers. Observation never changes what the node computes. Remote
   observers are not planned for 0.2.0 or 0.3.0: remote signals reach the
   embedded node through `NetSource` elements.
5. **Network boundaries on the embedded node** follow the explicit-boundary
   rule: a boundary is a real network endpoint, never a wire.
   - The embedded node has a node identity (`node_uuid`, from its node
     certificate's `spiffe://s7/node/<uuid>` SAN, as on headless nodes) and
     can be a placement target.
   - A `NetSource` on it connects to its producer: the node of its pair's
     `NetSink` in the deployed diagram, which lists the embedded node among
     its `consumer_nodes`. The connection is checked before the run starts
     (producer reachable over mTLS, the stream active, type and settings
     agreeing); otherwise the run is refused, saying why.
   - The embedded node serves no `/data` listener: a `NetSink` on it has no
     remote consumers and discards its input.
6. **Consequences for 0.2.0.** Studio's own runner and its schema builder
   are removed; Studio's local runs keep their observable behaviour (results,
   viewers, recordings, pause, step limits, device-paced audio and SDR).

## Consequences

- One implementation of deployment checks, pacing, observation and stream
  handling; Studio cannot diverge from headless nodes.
- Headless nodes gain device-paced runs and the observation service.
- Studio needs a node certificate for its embedded node to receive remote
  streams (until then, a `NetSource` on it is refused).
- A listener on the embedded node (so its `NetSink`s can serve remote
  consumers) and remote observers are possible later; neither is planned.

------------------------------------------------------------------------

# ADR-031

## Capture-driven hardware runs and audio playback ownership

**Proposed for review, 2026-12-03.** This extends ADR-026's initial
single-boundary scope. The scalar audio and slower-monitor profiles below
already run in the headless host. The host reports transfer deadlines.
Physical qualification remains open.

| Saved graph | Pacing and ownership |
| --- | --- |
| Scalar capture with downstream processing | Each valid input frame advances one causal step. Slower domains advance through their explicit graph rate boundaries. |
| Equal-rate AudioSource and AudioSink | Select the same backend and device. One provider prepares both endpoints together. Validate both negotiated requests, identical session IDs and a shared nonempty clock ID before activation. Arm playback before starting capture. |
| Capture feeding a slower AudioSink | Admit one output at an integer divisor of the input rate. Count output from its own graph domain starting at tick zero. The endpoints own independent clocks and queues. Sustained drift can produce an xrun. |
| Standalone finite audio playback | Queue capacity paces the producer. Declare the final frame count, prefill, activate and drain the accepted tail. |

The execution owner copies complete frames between bounded device buffers and
the graph. Only this owner steps or observes the runtime. A partial read can
return a valid prefix with a terminal error. Process that prefix once. On a
short write, advance by the accepted count and submit only the remaining
suffix under the original transfer deadline. Stop both endpoints if preparation
or activation fails after ownership has transferred. After a graph fault,
restart with a new run and segment. A physical write already accepted remains
accounted for even if a subsequent step fails.

Use model ticks to order graph work, stream positions for delivered or
accepted frames, and host monotonic time for transfer deadlines. Report
provider timeouts separately from observed host deadline overruns. Physical
latency needs a measured input/output relationship and a qualified clock.
An independently owned RX or TX endpoint may serve its own run. Combining
independent RX and TX clocks in one graph would require a separate decision
on synchronization, buffering and discontinuities.

The [AU02 duplex contract](../s7l2/docs/LOCAL_AUDIO_LOOP_DESIGN.md#10-au02-single-node-duplex-contract)
and [device-free conformance test](../s7l2/s7audio/tests/duplex_smoke.cpp)
cover partial transfers, delayed output, startup, drain and cancellation.
The rejection cases exercise a different negotiated rate, different clocks,
two unknown clocks and different sessions with the same clock. Each must
release both endpoints before either one starts.

------------------------------------------------------------------------

# ADR-032

## Stream start is a cancellable waiting operation

**Accepted by the maintainer, 2026-12-07.** Section 6 of the
[hardware I/O contract](S7_Hardware_IO_Contract.md) makes waiting deadlines
explicit and cancellable, but `Stream::start()` took neither. A GStreamer
`filesrc` opening a FIFO without a writer blocked `s7hw` in `open()`
forever, and SIGINT could not end it.

- `Stream::start(Deadline, std::stop_token)` returns `Ok`, `Timeout`,
  `Cancelled` or a failure status; a backend failure may still throw. Any
  status other than `Ok` stops the stream, which then cannot start again.
- `Descriptor::start_interruptible` states whether start returns by its
  deadline or promptly after cancellation. A provider that cannot interrupt
  its native start reports `Unknown` or `Unsupported`; its late return shows
  in the caller's deadline statistics.
- `hardware::Run` gives every start the run's transfer timeout and records it
  in `RunDeadlines::start`. A run whose start fails reports that status, not
  `Cancelled`.
- The provider ABI becomes v2 (`s7_hardware_provider_v2`). A v1 module is
  refused with a request to rebuild it.
- The GStreamer provider starts its pipeline on a helper thread. At the
  deadline or on cancellation it opens each `filesrc` FIFO for writing
  without blocking and closes it, which ends a waiting `open()`. A start
  that still has not returned after 200 ms is left on its helper thread,
  which stops the pipeline when the start returns. This needs the module to
  stay loaded (`-z nodelete`, Linux only); elsewhere the provider waits.
  A `filesink` waiting in `open()` for a FIFO reader is woken the same way.
- Stopping a GStreamer pipeline is bounded too: a stop that has not finished
  after 500 ms, held by an element blocked in a read or write, is left on its
  helper thread with a pipeline reference. `s7gst-video` uses the same start
  and stop, with `--timeout-ms` as the start deadline.
- `s7hw` ends the process when the backend has not returned 2 s after
  SIGINT or SIGTERM, or at once on a second signal. It prints
  `status=cancelled backend_returned=false`.

Studio runs providers in its own process and cannot exit this way. It relies
on providers whose start is interruptible.

------------------------------------------------------------------------

# ADR-033

## A rate round trip divides a rate into domains by round-trip depth

**Accepted by the maintainer, 2026-12-08.** [ADR-022](#adr-022) gives a
graph one rate domain per distinct rate and refuses domains that depend on
each other in a cycle. Oversampling a nonlinearity (48 → 192 → 48 kHz, found
with the AU06 overdrive lab) is such a cycle at the level of rates, although
no signal flows back: the 48 kHz elements before the first `Resampler` and
those after the second are one domain only because they share a rate.

- **When:** only when the per-rate domains form a cycle. Every graph that
  validated before keeps its domains and its schedule.
- **Feedback stays refused:** if a cycle of connections passes through a
  rate-changing `Resampler`, validation still reports "Feedback across rate
  domains" (section 8.3 of the [sample rate model](S7_Sample_Rate_Model.md)).
- **Round-trip depth:** otherwise every element gets a depth, the largest
  number of rate-changing `Resampler`s on any path of connections that
  reaches it (an element in a loop with causal memory shares the loop's
  depth). The graph has one domain per (rate, depth), ordered by depth.
  Every connection keeps or raises the depth, and a rate change raises it,
  so each domain steps after the domains it reads.
- **Interleaving:** two domains of one rate can be joined by a direct
  connection, for example a shared `Constant` or a two-channel sink fed
  before and after a round trip. A connection holds only its newest sample,
  so when several domains share a rate the runtime takes their samples in
  time order (sample n of a domain at rate r at time n / r, compared
  exactly), and at equal times in domain order. With one domain per rate it
  steps domain by domain as before.
- **Coupled numerical regions** are grouped by domain as well as by rate.

### Alternatives considered

- **One domain per connected part of a rate.** A shared `Constant` or a
  stereo sink joins both sides of a round trip, so the common oversampling
  diagram would still be refused.
- **Always dividing by depth.** It would change the domains of graphs that
  validate today, and with them the step order observers and failures see,
  for no gain.

### Consequences

- AU06 runs its hard clip at 48 kHz and at 192 kHz in one diagram.
- The limits of section 8.3 still apply per domain: a fault partway through
  a run step leaves earlier domains advanced, and observers record once per
  run step.
- Hardware runs still require every domain downstream of capture to be no
  faster than capture, so a 192 kHz stage between audio devices is refused
  there.
- Feedback across rates remains research.

------------------------------------------------------------------------

# ADR-034

## WebSockets over HTTP/2 on independent control and data connections

Accepted 2026-12-11. C++, Python and Java network endpoints use RFC 8441
Extended CONNECT over TCP. Studio and s7ctl use the runtime transport for
control. Peers negotiate `h2` over TLS or use HTTP/2 prior knowledge on
configured plaintext listeners. Each application channel owns its TCP
connection, including when both paths share a listening port. Closing or
backpressuring one channel therefore preserves the other connection.
Deployment keeps the existing mTLS and explicit `trusted_plaintext` policies.
Nodes exchange the existing S7 wire packets and JSON control messages inside
WebSocket frames. Deploy speaking peers together for this wire change.
[HTTP/2 WebSocket specification](https://www.rfc-editor.org/rfc/rfc8441.html)

------------------------------------------------------------------------

# Summary

The current S7 architecture is based on the following accepted principles:

- Causality precedes time.
- Coherence is contextual.
- Schema is Element.
- Schema is the unit of deployment.
- State belongs only to Element instances.
- Connections define causality.
- Cycles require causal memory.
- One model-time rate per run; rates change only through an explicit Resampler.
- A rate round trip divides a rate into domains by round-trip depth.
- SDR samples keep their native format; types added to the wire catalog are advertised by each node.
- A nested schema behaves exactly like its inlined contents.
- Observation is independent.
- Deployment is independent.
- Network boundaries are explicit.
- Headless execution is primary.
- Studio is the editor, control panel and viewer of an embedded node built from the headless node's code.

These decisions form the architectural foundation of S7 2.0 and should be revisited only with strong justification.
