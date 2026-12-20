# S7 scientific foundations: applicability and sources

SF01 · 20 December 2026 · [Work plan](../s7l2/docs/SCIENTIFIC_FOUNDATIONS_PLAN.md#sf01--chatgpt--establish-the-scientific-context) · [Evidence record](../s7l2/docs/SCIENTIFIC_FOUNDATIONS_EVIDENCE.md)

Use these results to define the supported local execution model and to design
independent checks for the oscillator and decay examples. Each source entry
identifies the material consulted. The [applicability table](#applicability)
records S7-specific judgments. The [SF02 handoff](#sf02-handoff) records the
claims that still need definitions, proof or measurement.

## Applicability

| Topic | Established result and assumptions | S7 applicability and limits |
| --- | --- | --- |
| [Discrete difference equations](#siebert-discrete-time-realizations) | For a specified recurrence, the required initial history and prescribed inputs determine successive values when each update is single-valued. Delay, accumulator, gain and adder networks realize the linear cases in Siebert. | Use an explicit recurrence as the oracle for initialized `Delay`, forward Euler and the A/B feedback fixture. S7 assigns publication and update phases under its own [causal-memory contract](S7_Formal_Model.md#causal-memory). The recurrence index acquires physical units through the model's sample-rate contract. |
| [State-space descriptions](#kalman-state-transitions) | With an admissible input and initial state, the transition determines future state and composes over successive intervals. Kalman's finite-dimensional linear results require the assumptions of his linear model. | Model private element state, its transition and the observation map separately. For the linear physical fixtures, use the state equations and initial conditions to derive an independent trace. Arbitrary plugins, minimal state realizations and physical parameter identification lie outside this use. |
| [Synchronous reactive execution](#halbwachs-et-al-lustre) and [hierarchical dependencies](#zhou-and-lee-causality-interfaces) | Lustre defines streams on logical clocks, an initialized previous-value pattern and a structural check for cyclic definitions. Zhou and Lee describe how input-to-output token dependencies compose across actor boundaries. | Use the analogy for an initialized memory feeding a same-step DAG and for retaining dependency information through [ADR-024 flattening](S7_Architectural_Decisions.md#adr-024). S7's explicit memory stages, per-domain activation, element effects and exception behavior require the local S7 argument. Lustre's clock calculus and the dataflow liveness theorems have additional premises. |
| [Denotational semantics](#scott-and-strachey-denotation-and-recursion) | A denotation describes behavior independently of the implementation. For the continuous maps on ordered domains considered by Scott and Strachey, the least fixed point describes recursion and can represent partial behavior. | Give the saved graph a meaning against which runtime traces can be compared. For the current local subset, use the validated DAG and initialized step recurrence to establish uniqueness. Instantaneous algebraic cycles remain invalid under the S7 contract. Numerical solver convergence is a separate question about a particular iteration. |
| [Kahn process networks](#kahn-stream-denotation), [bounded scheduling](#parks-bounded-scheduling), and [execution requirements](#geilen-and-basten-execution-requirements) | Continuous deterministic stream functions have a least network solution in prefix order. The operational correspondence uses fair, maximal execution with blocking reads and nonblocking writes in the ideal model. Fixed capacities can introduce write blocking. | Use stream histories to distinguish value agreement from progress. A proof for S7's bounded logs, waits, faults, recovery and feedback needs explicit transport and scheduling hypotheses. See [bounded buffers and feedback](#bounded-buffers-and-feedback). |
| [Synchronous dataflow](#lee-and-messerschmitt-synchronous-dataflow) | With known fixed token counts per firing, a periodic schedule needs a positive repetition vector satisfying the buffer balance equations and an admissible firing order from the given initial tokens. | Rate consistency and feedback initialization are separate checks. A uniform rate or a delay somewhere in a multirate graph alone is insufficient for progress. S7's [rate domains and `Resampler`](S7_Sample_Rate_Model.md#83-rate-domains-and-the-resampler) follow their own activation rules. |
| [Distributed event order](#lamport-partial-event-order) | Process-local order and send-before-receive, closed under transitivity, give a partial order. Logical clocks can respect this order. | Represent causality across explicit boundaries. A clock comparison alone cannot establish a dependency, physical skew bound or arrival deadline. The local step proof and the deployment wait-graph check have different premises. |
| [Bond graphs](#paynter-bond-graphs) and [port-Hamiltonian systems](#van-der-schaft-and-maschke-physical-power-balance) | An oriented effort/flow pair accounts for power. With a power-conserving interconnection and specified storage and dissipation laws, the change in stored energy equals supplied power minus dissipation. | Derive energy and dissipation checks for the ideal LC and positive-resistance RC examples. This requires physical variables, signs, constitutive laws and a stated boundary. An S7 signal port carries a value and has no generic power pairing. Circuit topology and computational dependency are separate objects. |
| [Numerical analysis](#numerical-methods) | Method-specific stability maps and error estimates apply to a specified differential equation, step size, arithmetic and solution of any implicit stages. Convergence estimates require the stated regularity and stability hypotheses over the comparison interval. | Use the linear oscillator and decay as separate checks of the numerical map and the continuous prediction. Compare energy, phase and decay separately. Record solver residuals, roundoff and sample alignment. The numerical results grant no physical accuracy outside a measured and calibrated profile. |

## Bounded buffers and feedback

Kahn's equations specify the least output histories for a given input history.
The operational claim applies to fair, maximal executions of the ideal
network. A least history may be empty or finite, so the semantic result and
the production of every expected token are distinct obligations. Parks shows
how finite capacity introduces artificial deadlock through blocked writes.
Geilen and Basten further distinguish local stalls from global deadlock and
identify why waiting for global deadlock can leave an otherwise productive
output incomplete. Their bounded-execution result uses an explicit scheduling
and buffer-growth strategy for bounded, effective networks. See [Kahn §3](#kahn-stream-denotation),
[Parks §§4.1–4.3](#parks-bounded-scheduling) and [Geilen and Basten §§3.3–5](#geilen-and-basten-execution-requirements).

For a small illustration, connect two deterministic processes by two opposing
FIFOs. Each process repeatedly sends two tokens before reading two tokens.
With both FIFOs empty and capacity one, each process sends its first token
and blocks on the second. Neither reaches its read. With capacity two the
first two sends on each side can finish and the reads can proceed. This
example concerns progress under a resource bound. It leaves each process's
rule and token order fixed.

S7's scalar stream contract keeps a finite send log, waits for consumption
acknowledgements and reports a fault when a configured wait expires. The
receiver can also fault on starvation. Reconnect replay has an explicit
retention and stream-state contract. A valid initialized model may therefore
have a correct committed prefix and still stop on a transport fault. Use the
[wire contract §12.1](S7_Network_Wire_Protocol_v1.md#121-resolutions) and the
[distributed schedule contract](../s7l2/docs/DISTRIBUTED_CAUSAL_SCHEDULE.md#initial-boundaries)
to state the conditions for any distributed claim. A queue can hold already
produced tokens. Initial model values come from the saved model's initialized
state. The local schedule result can be stated independently of the distributed
progress and recovery questions.

## Annotated bibliography

### Siebert: discrete-time realizations

William McC. Siebert, *Circuits, Signals, and Systems*, MIT Press, 1985,
§7.2, pp. 212–218, especially Figs. 7.2-1 and 7.2-4. The initialized
accumulator is the recurrence `y[n+1] = y[n] + x[n]`. His delay realization
also shows why a difference equation needs the required starting samples.
Use the indexed state equations for `Delay` and the forward-Euler network.
S7 model timestamps and the first observable publication are specified by
[the simulation contract](../s7l2/docs/SIMULATION_MODEL.md#local-model-time-and-finite-runs).
[MIT-hosted chapter](https://introcontrol.mit.edu/_static/spring25/extras/siebert7.pdf) · [Edition record](https://doi.org/10.7551/mitpress/1839.001.0001)

### Kalman: state transitions

R. E. Kalman, “Mathematical Description of Linear Dynamical Systems,”
*J. SIAM Control* 1(2), 152–192, 1963. §2, Definition 1 and the transition
axioms, pp. 154–155, give the initialized transition, composition and
input-history causality. The same section gives differential state and output
equations under additional finite-dimensional linear continuous-time
assumptions. This supports separating the state, input and output spaces in
SF02 and using a linear continuous state model in SF05. It supplies no
implementation-specific memory or scheduling assumptions.
[Article scan](https://people.duke.edu/~hpgavin/SystemID/References/Kalman-JSIAM-1963.pdf#page=3) · [DOI](https://doi.org/10.1137/0301010)

### Halbwachs et al.: Lustre

Nicolas Halbwachs, Paul Caspi, Pascal Raymond and Daniel Pilaud, “The
Synchronous Data Flow Programming Language LUSTRE,” *Proceedings of the
IEEE* 79(9), 1305–1320, 1991. §§I.B and II.A–B describe the synchronous
hypothesis and clocked flows. On p. 1307, `pre` shifts a flow and leaves the
initial value undefined, while `->` supplies the chosen first value. §III.A,
p. 1310, checks clock consistency, uninitialized use and cycles without `pre`.
An explicitly initialized single-clock delay is the relevant analogue to S7
memory. The logical instant abstracts computation duration. It supplies no
bound for device deadlines or cross-node timing.
[Article](https://homepage.cs.uiowa.edu/~tinelli/classes/181/Spring08/Papers/Halb91.pdf#page=3) · [DOI](https://doi.org/10.1109/5.97300)

### Zhou and Lee: causality interfaces

Ye Zhou and Edward A. Lee, “A Causality Interface for Deadlock Analysis in
Dataflow,” *EMSOFT 2006*, 44–52. Consulted the Berkeley report
UCB/EECS-2006-51, §§2–4, particularly the feedback composition in Fig. 1 and
the serial and parallel dependency composition in §§3–4. The interface
tracks how many tokens a particular output can produce as a function of
input availability under the paper's actor and dependency model. This is
precedent for S7's per-path flattened dependencies. S7's instantaneous
cycle rule needs its own argument on the actual flattened ports and execution
domains. The paper's fuller token-liveness machinery stays outside SF02.
[Berkeley report](https://www2.eecs.berkeley.edu/Pubs/TechRpts/2006/Archive/EECS-2006-51.pdf#page=4) · [DOI](https://doi.org/10.1145/1176887.1176895)

### Scott and Strachey: denotation and recursion

Dana Scott and Christopher Strachey, *Toward a Mathematical Semantics for
Computer Languages*, Oxford PRG-6, 1971. §§1–3 develop state transformers,
partiality in recursion and the least fixed point construction. PDF pp. 25
and 31 illustrate the partial-function interpretation and the continuous-map
fixed point on a complete lattice. This establishes a way to distinguish a
graph's denotation from evaluation machinery. A fixed-point result transfers
only after defining the domain, order and continuity conditions. A numerical
iteration's norm, stopping rule and convergence belong to a different analysis.
[Oxford report](https://www.cs.ox.ac.uk/files/3228/PRG06.pdf#page=25)

### Kahn: stream denotation

Gilles Kahn, “The Semantics of a Simple Language for Parallel Programming,”
*IFIP Congress 1974*, pp. 471–475. §1 defines FIFO communication with a
blocking read on a chosen channel and a nonblocking send. §§2–3 use prefix
order and continuous history maps, and §3, Property 1, constructs the least
solution by iterating from the empty histories. Kahn explicitly leaves the
implementation correspondence outside this paper. Use that distinction when
comparing S7 trace semantics to an actual bounded runtime.
[Original proceedings scan](https://www.cs.columbia.edu/~sedwards/papers/kahn1974semantics.pdf) · [Searchable text](https://perso.ensta.fr/~chapoutot/various/kahn_networks.pdf)

### Parks: bounded scheduling

Thomas M. Parks, *Bounded Scheduling of Process Networks*, UC Berkeley
PhD dissertation, UCB/ERL-95-105, 1995. §§4.1–4.3, pp. 45–49, introduce
write blocking induced by channel limits, distinguish true from artificial
deadlock, and study increasing buffer capacities when progress requires it.
These results explain why merely imposing a finite buffer can prevent
progress. S7 has configured budgets and explicit faults, so the capacity-growth
strategy stays outside the current contract. Read this result with the
fairness and output-completeness correction below.
[Berkeley dissertation](https://ptolemy.berkeley.edu/publications/papers/95/parksThesis/thesis.pdf#page=59)

### Geilen and Basten: execution requirements

Marc Geilen and Twan Basten, “Requirements on the Execution of Kahn Process
Networks,” *ESOP 2003*, LNCS 2618, 319–334. §3.3, Theorem 1, states the
operational correspondence for fair, maximal executions. §4 distinguishes
channel bounds and local deadlocks. §5, Definitions 12–13 and Theorems 2–3,
separates bounded memory from output completeness and states the strategy
for bounded, effective networks. Here effectiveness requires a fair, maximal
execution in which every token written on an internal channel is eventually
read. The theorem depends on resolving artificial local deadlocks by
increasing capacity. Use it to delimit the Kahn analogy, with S7's actual
wait, fault and recovery behavior specified independently.
[Author manuscript](https://tbasten.estue.nl/papers/esop03.pdf) · [DOI](https://doi.org/10.1007/3-540-36575-3_22)

### Lee and Messerschmitt: synchronous dataflow

Edward A. Lee and David G. Messerschmitt, “Synchronous Data Flow,”
*Proceedings of the IEEE* 75(9), 1235–1245, 1987. §IV.A–D, pp. 1239–1240,
gives the signed production/consumption matrix, the positive repetition
vector and the runnable-actor check from initialized buffers. Fig. 10 gives
rate-consistent graphs whose initial tokens are insufficient for a schedule.
Use this to keep rate consistency separate from feedback liveness. A firing's
fixed token counts and FIFO availability are premises of the result. Apply
S7's documented activation rules and feedback restrictions to its resamplers.
[Article scan](https://cs.ijs.si/papa/courses/02_LeeSynchronousDataflow.pdf#page=5) · [DOI](https://doi.org/10.1109/PROC.1987.13876)

### Lamport: partial event order

Leslie Lamport, “Time, Clocks, and the Ordering of Events in a Distributed
System,” *Communications of the ACM* 21(7), 558–565, 1978. “The Partial
Ordering” and “Logical Clocks,” pp. 558–560, give local event ordering,
message precedence and the one-way clock condition. This supplies a vocabulary
for separating message dependencies from measured time. The S7 stream
contract determines which value crosses a boundary. Capacity, skew,
synchronization and completion each require their own conditions.
[Author copy](https://lamport.org/pubs/time-clocks.pdf) · [DOI](https://doi.org/10.1145/359545.359563)

### Paynter: bond graphs

Henry M. Paynter, with the assistance of Peter Briggs, *Analysis and Design
of Engineering Systems*, MIT Press, 1961. Part V, the effort/flow discussion
preceding §§F–G and the power-bond diagrams (PDF pp. 78–79), describes splitting
interactions into oriented power exchanges and representing power as an
effort–flow product. For S7's physical fixtures, use this to name the direction
of voltage/current or force/velocity and separate storage from dissipation.
Bond-graph causal assignment describes constitutive effort/flow relations.
S7's graph dependencies describe evaluation of a particular realization.
[Digitized class notes](https://dirac.ruc.dk/~heine/paynter/analysis_and_design_of_engineering_systems_henry_m_paynter.pdf#page=78) · [Catalogue](https://onlinebooks.library.upenn.edu/webbin/book/lookupid?key=ha005135763)

### Van der Schaft and Maschke: physical power balance

Arjan J. van der Schaft and Bernhard M. Maschke, “Port-Hamiltonian Systems on
Graphs,” *SIAM Journal on Control and Optimization* 51(2), 906–937, 2013.
§2.3 describes the power-conserving relation. §3, Eq. (13), p. 915, gives the
balance between stored energy, dissipation and boundary power. §6.2 applies the construction
to circuits with Kirchhoff laws and storage and resistor constitutive relations.
For an isolated ideal LC model the supplied and dissipated terms are zero.
For unforced passive RC decay, the resistor's absorbed power is nonnegative.
These are physical reference conditions. Preservation by a discrete method
requires a separate numerical argument and a real experiment requires a
calibrated measurement.
[Published article PDF](https://people.math.ethz.ch/~hiptmair/Seminars/PHS_24/SHM13.pdf#page=10) · [DOI](https://doi.org/10.1137/110840091)

### Numerical methods

Dennis Freeman and Sanjoy Mahajan, MIT 6.003, “Discrete Approximation of
Continuous-Time Systems,” Fall 2011, PDF pp. 35–39. For a fixed step `h` and
a linear mode with rate `s`, trapezoid maps it to `(1 + hs/2)/(1 − hs/2)`.
For `s = iω` this has unit modulus and phase advance `2 atan(ωh/2)`. It
explains why energy and phase need different checks. The derivation concerns
an ideal discrete formula. S7's [implicit trapezoid iteration](../s7l2/docs/TRAPEZOID_INTEGRATION.md#solver-and-supported-envelope)
can terminate at its tolerance or report nonconvergence in its supported
envelope. The sampled and implicit modes have different input semantics.
[MIT lecture](https://web.mit.edu/6.003/F11/www/handouts/lec07.pdf#page=36)

J. C. Butcher, *Implicit Runge–Kutta methods*, author tutorial, PDF pp. 1
and 10. The first page gives the two-stage Gauss tableau. The classification
on PDF p. 10 gives the classical order `2s` for `s` Gauss stages. Ernst
Hairer and Christian Lubich, “Numerical Solution of Ordinary Differential
Equations,” author manuscript for *The Princeton Companion to Applied
Mathematics*, §§2.2–2.3, 3.2 and 4.3–4.4, separates propagated local errors from
the global error at a fixed physical horizon and gives the diagonal Padé
stability function for Gauss collocation. Use the fourth-order Gauss formula
and the linear Padé map for the selected smooth finite-dimensional oscillator
and RC cases, with stage equations solved to the required accuracy. The
two-stage Gauss stability function is `(1 + z/2 + z²/12)/(1 − z/2 + z²/12)`,
where `z = hs`. For an imaginary mode, numerator and denominator are complex
conjugates, so its ideal multiplier has unit modulus. An independent
analytical trajectory checks the continuous model. S7's bounded
Newton solve, roundoff and publication phase enter the error budget separately.
[Butcher tutorial](https://www.math.auckland.ac.nz/~butcher/ODE-book-2008/Tutorials/IRK.pdf#page=10) · [Hairer and Lubich manuscript](https://www.unige.ch/~hairer/preprints/pcam-ode.pdf#page=4)

## SF02 handoff

- **Local execution.** Define typed inputs and outputs, initial private state,
  explicit activation and a successful commit. Distinguish direct-feedthrough
  values from staged next outputs. State the candidate schedule-independence
  claim for deterministic single-valued transitions with fixed inputs,
  activations and arithmetic, stable reads and no unmodeled shared effects.
  SF03 supplies the local argument for existence, uniqueness and admissible
  ordering. SF04 checks the stated traces and failure behavior.
- **Physical model.** Specify the closed or driven boundary, variables, units,
  orientation and constitutive laws before reading a diagram as an LC or RC
  circuit. Treat the physical law, discrete realization and sampled observation
  as three separate claims. SF05 supplies the independent prediction sheets.
- **Observation and time.** Record which observable or state is compared and
  which mathematical sample it represents. For the existing causal-memory
  fixtures, S7 publication `k = 1` carries the initial state, even though the
  observation timestamp labels the first completed step. Use `(k−1)h` for
  the physical state sample when that is the chosen realization. Compare
  energy, phase and dissipation with independently specified tolerances.
  [Simulation contract](../s7l2/docs/SIMULATION_MODEL.md#local-model-time-and-finite-runs)

The open research questions about spectra, the nature of physical time and
what finite observation can distinguish belong to the
[optional research track](../s7l2/docs/SCIENTIFIC_FOUNDATIONS_PLAN.md#optional-fundamental-research).
A distributed progress theorem and a general power-preserving interpretation
of S7 diagrams require additional assumptions. The sources above give
restricted results and precedents for the current scientific verification.
