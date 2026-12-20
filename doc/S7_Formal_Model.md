# S7_FORMAL_MODEL.md

# S7 Formal Model

## Purpose

This document defines the formal computational model of S7.

The purpose of the formal model is to provide a language-independent and implementation-independent description of S7 systems.

All runtime implementations, Studio tools and deployment systems should preserve the semantics defined by this document.

## Execution, physical model and numerical realization

**Execution** gives a diagram its meaning as a graph of typed local
transitions. Its index counts activations. A closed graph can execute from
initialized state alone.

**A physical model** assigns quantities, units and laws to a system. It
specifies the initial conditions, imposed inputs and observables that make a
physical prediction meaningful.

**A numerical realization** specifies how discrete updates approximate a
physical model, and how graph values correspond to samples of its quantities.
This is where a step size, arithmetic policy and observation index enter a
physical interpretation of the graph. A diagram can also specify an entirely
discrete algorithm. See the [scientific foundations sources](S7_Scientific_Foundations_Sources.md).

------------------------------------------------------------------------

# Fundamental Assumptions

The S7 model is based on the following assumptions:

1.  Computation is local.
2.  State is local.
3.  Causality is explicit.
4.  Structure is compositional.
5.  Time is not fundamental.
6.  Coherence is contextual.

------------------------------------------------------------------------

# Primitive Concepts

The formal model is constructed from the following primitive concepts:

- Signal
- State
- Element
- Connection
- Schema

All other concepts are derived.

------------------------------------------------------------------------

# Signal

A Signal is a value that may be transferred between Elements.

The formal model does not prescribe a concrete representation.

Examples include:

- scalar values
- complex values
- vectors
- frames
- events
- user-defined structures

A Signal is treated as an opaque value.

The formal model does not require timestamps.

------------------------------------------------------------------------

# State

State is information preserved by an Element Instance between evaluations.

State is local.

State belongs exclusively to Element Instances.

State never belongs to Schemas.

An instance has a prescribed initial state and owns the values needed to
continue its transitions. This includes any output staged for a later
publication when that value is needed to carry out the next step. Each
instantiation initializes its own state, even when several instances share
one definition. State in this sense is the abstract state of the model.

------------------------------------------------------------------------

# Element

An Element is the fundamental unit of computation.

An Element is defined as:

    E = (I, O, S, T)

where:

    I = Input space

    O = Output space

    S = State space

    T = Evaluation function

------------------------------------------------------------------------

# Evaluation Function

The input and output spaces are the products of the element's typed port
spaces. For an ordinary successful activation of instance $i$ at logical
index $n$, write the evaluation function as a pair of maps:

$$
y_i[n] = G_i(s_i[n],x_i[n]), \qquad
s_i[n+1] = F_i(s_i[n],x_i[n]).
$$

Here $x_i[n]$ is the routed tuple of input values for the activation,
$s_i[n]$ is the state before it, and $y_i[n]$ is the output visible for
index $n$. The joint evaluation function is $T_i(s,x)=(G_i(s,x),F_i(s,x))$.
A `step()` on an element performs the local transition. A step of the graph
organizes the activations and publication of their values. For the one-rate
local case below, each instance has one activation per successful graph
step, starting at $n=0$.

The maps describe successful evaluations on their admitted inputs and
states. Fix the instance parameters and arithmetic semantics when comparing
evaluations. An element that uses information from outside its private state
and input ports needs a contract identifying that information and its effects.

------------------------------------------------------------------------

# Stateless Element

A Stateless Element is an Element whose state space contains exactly one value.

    |S| = 1

Examples:

- Adder
- Gain
- Multiply

------------------------------------------------------------------------

# Stateful Element

A Stateful Element is an Element whose state space contains multiple values.

    |S| > 1

Examples:

- Delay
- Integrator
- Filter
- PLL

------------------------------------------------------------------------

# Connection

A directed Connection takes a value from a particular output port to a
particular input port. A validated wire has matching resolved signal types.
A conversion between types belongs to an element. For a same-rate connection
$(j,p)\to(i,q)$, $x_{i,q}[n]=y_{j,p}[n]$. Several consumers of the same
output read the value published for that index. An open graph can receive a
prescribed input sequence through exposed ports. Every input used by a
closed graph comes from its wiring or its declared configuration.

------------------------------------------------------------------------

# Functional Graph

A Functional Graph is a directed graph:

    G = (V, E)

where:

    V = Element Instances

    E = Connections

The Functional Graph, together with its element definitions, parameters,
initialization, and execution profile, gives the computation to be carried out
for a given input sequence.

------------------------------------------------------------------------

# Causality

A directed path describes possible influence. To determine **same-step**
precedence, consider which inputs can affect outputs in the current
activation. An element with direct feedthrough may use a current input in
$G_i$. An input used only for the next state of a causal-memory element
constrains that update, with its effect on consumers visible at a later
publication. The validated direct-feedthrough graph determines the
same-step order. The declared dependencies apply throughout the supported
execution, including when a particular input has no effect on a particular
step.

------------------------------------------------------------------------

# Structure

Structure is the arrangement of Element Instances and Connections within a Functional Graph.

Structure contains no State.

Structure defines possible causal relationships.

------------------------------------------------------------------------

# Schema

A Schema is a composite Element.

A Schema contains:

    Elements
    Connections
    Schemas

Fundamental invariant:

    Schema ∈ Element

or informally:

    Schema is Element

------------------------------------------------------------------------

# Recursive Composition

Schemas can be nested. To interpret a finite same-node composition, expand
each nested instance with its own qualified identifiers and route its exposed
ports to their declared internal endpoints. Apply the type and rate rules to
the resulting wiring while preserving rate declarations on nested instances.
Exposed ports denote connections and contribute no extra activation, delay or
state. State is owned by the resulting element instances. The dependencies of
a nested schema follow its individual flattened paths, so a path through
initialized memory and a direct path through the same schema can have
different precedence. See [ADR-024](S7_Architectural_Decisions.md#adr-024).

------------------------------------------------------------------------

# Runtime Instance

A Runtime Element Instance is defined as:

    EI = (E, s)

where:

    E = Element Definition

    s ∈ S

is the current State.

------------------------------------------------------------------------

# Runtime System

A Runtime System is:

    R = (G, Σ)

where:

    G = Functional Graph

    Σ = Element states indexed by instance identifier

Note:

State belongs to Elements.

The graph itself has no State.

------------------------------------------------------------------------

# Snapshot

A Snapshot is a mapping:

    Snapshot :
    ElementInstance → State

This is an abstract snapshot of the element states at a chosen boundary.
Observation clients ordinarily capture a projection of published port values
and step metadata. The two views refer to the same run boundary when taken
after the same successful step.

------------------------------------------------------------------------

# Feedback Loops

A Feedback Loop is a cycle in the Functional Graph.

Cycles are permitted.

------------------------------------------------------------------------

# Causal Memory

A Causal Memory Element is an Element without direct feedthrough: its outputs at step n depend only on its State and inputs from steps before n, never on its inputs at step n.

For such an element, write $y_i[n]=P_i(s_i[n])$ for its published value.
Its activation uses $x_i[n]$ to compute $s_i[n+1]$ and stages any next
publication $P_i(s_i[n+1])$. Every read of a memory output in step $n$
sees $P_i(s_i[n])$, including reads made by other memory activations. The
initial output is $P_i(s_i[0])$.

Examples:

- Delay
- PreviousValue
- EulerIntegrator
- TrapezoidIntegrator in its default implicit mode

Keeping State does not make an Element causal memory. An Accumulator (y[n] = y[n-1] + x[n]), a local BackwardEulerIntegrator, a TrapezoidIntegrator in sampled mode or an FIR/IIR filter whose output uses the current input has direct feedthrough: it is a Stateful Element evaluated in causal order together with stateless Elements, and its output is visible downstream in the same step. A feedback loop through such Elements needs an explicit causal-memory Element. A forward-Euler integrator (EulerIntegrator, y[n+1] = y[n] + dt·x[n]) is causal memory.

The local BackwardEulerIntegrator preserves the prescribed initial output on its first call, then applies y[n] = y[n-1] + dt·x[n]. It does not solve an algebraic feedback loop. Linear implicit feedback equations can instead be reduced explicitly to delay/gain/adder realizations; inserting a delay at a different location changes the method. See [the integrator guide and s/z maps](../s7l2/docs/INTEGRATORS.md).

The default implicit TrapezoidIntegrator publishes its current state and stages the next state for the following step, like EulerIntegrator. Coupled implicit integrators compute their next states together by reevaluating only stateless derivative dependencies; this does not permit direct-feedthrough cycles. Sampled mode instead integrates a supplied sequence and uses the current input. See [the TrapezoidIntegrator numerical contract](../s7l2/docs/TRAPEZOID_INTEGRATION.md).

------------------------------------------------------------------------

# Valid Cycles

A cycle is valid if and only if it contains at least one Causal Memory Element.

Valid:

    Adder
      ↓
    Delay
      ↓
    Adder

Invalid:

    Adder
      ↓
    Gain
      ↓
    Adder

because no causal memory exists.

------------------------------------------------------------------------

# Strongly Connected Components

Let:

    SCC(G)

denote the strongly connected components of a Functional Graph.

The cycle condition is satisfied if and only if removing all Causal Memory Elements and their incident connections leaves an acyclic graph. Equivalently, every SCC of that remaining graph must contain exactly one Element and no self-loop. Other graph validity requirements, including types, ports and rates, still apply.

A Causal Memory Element somewhere in an SCC of the original graph is not sufficient: the same SCC can also contain a cycle with no causal memory. For example, a -> b -> a remains invalid even when a -> Delay -> a makes all three Elements strongly connected.

------------------------------------------------------------------------

# Evaluation Semantics

For a validated one-rate local graph of ordinary elements, hold the external
inputs for logical index $n$ fixed during the step. An **admissible schedule**
implements these dependencies and visibility rules:

1. Make the current memory outputs $P_i(s_i[n])$ available, using the
   initialized values at $n=0$.
2. Activate the direct-feedthrough elements, including stateful elements
   with that contract, in a topological order of their same-step
   dependencies. Each element's current output becomes available to its
   downstream consumers during the step.
3. Activate each causal-memory element from the current step's routed
   inputs. Stage its next state and output under the memory visibility rule.
4. On successful completion, commit the step boundary. Observation of that
   boundary sees the outputs for index $n$. The next step starts from the
   successful transition's next states and publishes the staged memory outputs.

For example, if two direct branches depend on a common producer and both feed
a consumer, the producer precedes both branches and the consumer follows
both. Either branch may precede the other when their declared dependencies
and effects allow it. In the memory phase, each activation reads the current
publication, so either order is admissible for the two memories in the
[closed A/B example](#closed-ab-example). The schedule is constrained by
these dependencies and the publication rule even when several orders exist.

The boundary above describes successful local transitions. Failure and retry
follow the scoped [rollback and repeat contracts](S7_Architectural_Decisions.md#adr-029),
including [published-output rollback](S7_Architectural_Decisions.md#adr-021).
Multiple rate domains, coupled numerical regions and distributed boundaries
use additional activation, trial or delivery rules. See the [sample rate
model](S7_Sample_Rate_Model.md), [coupled integration contract](../s7l2/docs/COUPLED_INTEGRATION.md),
and [static deployment schedule](../s7l2/docs/DISTRIBUTED_CAUSAL_SCHEDULE.md).

------------------------------------------------------------------------

# Semantic Equivalence

At each successful transition the boundary pairs the current published
values $y[n]$ with the resulting states $s[n+1]$, both indexed by instance
and, for values, by port. An observable trace is the sequence of requested
port values at those boundaries, indexed by the successful graph step.
Comparing two executions requires a correspondence between model instances
and matching initial state, input and activation sequence, and arithmetic
semantics. Full semantic equivalence requires equal sequences of graph
outputs and abstract instance states at corresponding boundaries. A
restricted probe trace supports a comparison of those selected values.

For the local case, the claim to establish is that admissible schedules
produce identical published values and abstract states when transitions are
deterministic and single-valued, inputs are stable during each activation,
and dependencies account for effects shared between instances. The proof
obligations concern existence of a successful transition, uniqueness of its
result and independence from admissible order. See the
[scientific foundations work plan](../s7l2/docs/SCIENTIFIC_FOUNDATIONS_PLAN.md#sf03--chatgpt--establish-the-local-theorem).

------------------------------------------------------------------------

# Closed A/B example

Take two causal memories, A with state $a_n$ and B with state $b_n$.
Each publishes its own current state. A's input is B's published value and
B's input is A's published value. Initialize $a_0=1$ and $b_0=0$. At index
$n$, A stages its own state plus its input and B stages its own state minus
its input:

$$
(a_{n+1},b_{n+1})=(a_n+b_n,\ b_n-a_n).
$$

On the first step A reads $b_0=0$ and stages $1+0=1$. B reads $a_0=1$
and stages $0-1=-1$. Both continue to publish $(1,0)$ for that step.
The second step starts with $(1,-1)$, so the same rule gives $(0,-2)$.
Either A then B or B then A gives the table, because both read the pair in
the publication column.

| Completed step $k$ | Logical index $n=k-1$ | Published pair $(a_n,b_n)$ | Staged pair $(a_{n+1},b_{n+1})$ |
| --- | --- | --- | --- |
| 1 | 0 | $(1,0)$ | $(1,-1)$ |
| 2 | 1 | $(1,-1)$ | $(0,-2)$ |
| 3 | 2 | $(0,-2)$ | $(-2,-2)$ |
| 4 | 3 | $(-2,-2)$ | $(-4,0)$ |
| 5 | 4 | $(-4,0)$ | $(-4,4)$ |

For the in-place comparison, assigning the new A value directly to its
published output would make B read it in the same step. With A first, the
in-place update agrees after one transition and gives $(0,-1)$ after two,
since B then subtracts the new zero while the current publication is one.
With B first, A would immediately read $-1$ and give the pair $(0,-1)$ after
one transition. Both executions violate the publication rule. The initialized
memories supply all input values used in the example. The index and values
are defined without supplying a time unit. To run it on S7, resolve the
domain rate as required by the [execution profile](S7_Sample_Rate_Model.md).

------------------------------------------------------------------------

# Physical model

A physical interpretation specifies a system boundary, physical state and
input quantities, units, orientations, parameters, initial and boundary
conditions, and laws relating those quantities. For a continuous model,
one possible form is $\dot q=f(t,q,u;\theta)$ with initial value $q(t_0)$
and observable $m(t)=H(t,q(t),u(t);\theta)$. Here $t$ is physical time,
$u$ is the imposed input, and $\theta$ specifies the parameters. This form
describes the physical law when the model supplies a differential equation.
A computational connection identifies a value used in a realization of that
law. Physical relations and power exchange depend on the identified physical
variables and their orientations.

For example, take an ideal isolated LC loop and orient current $i$ into the
capacitor terminal at positive voltage $v$. Then $C\dot v=i$ and
$L\dot i=-v$, with $C>0$ in farads and $L>0$ in henries. Choose initial
voltage in volts and current in amperes. The lossless law gives constant
energy $E=(Cv^2+Li^2)/2$ in joules. Using this prediction for a measured
circuit requires compatible initial conditions, losses, observable and
measurement uncertainty. See the [physical-model sources](S7_Scientific_Foundations_Sources.md#van-der-schaft-and-maschke-physical-power-balance).

------------------------------------------------------------------------

# Numerical realization and sample indexing

A numerical realization chooses a step size, initial discrete state,
input sampling or hold convention, and a discrete update $\Phi$.
For a constant physical step $h$ it defines, for example,

$$
t_n=t_0+nh, \qquad q^{\mathrm{num}}_{n+1}=\Phi_{h,\theta}(q^{\mathrm{num}}_n,w_n),
$$

where $w_n$ is the input data specified by the method for that interval.
The realization must identify which graph values encode $q^{\mathrm{num}}_n$
or a model observable and how to convert them to physical quantities. For a
probe mapping $D$ that converts the selected port values at index $n$ to an
estimate $\widehat m_n=D(y[n])$, the continuous reference is $m(t_n)$ when
the probe is defined to report that physical sample. For the ideal LC
equations, forward Euler gives
$v_{n+1}=v_n+h i_n/C$ and $i_{n+1}=i_n-hv_n/L$. The continuous law's energy
prediction and the forward-Euler recurrence are two different reference
checks. The method, input convention, precision and any solver stopping
rule determine the appropriate numerical comparison.

For a one-rate run with model-time period $h$, the timestamp after completed
step $k$ labels $kh$ since run start. A causal memory's output at that
boundary is $P_i(s_i[k-1])$. When that publication encodes the physical
state sample in the recurrence above, compare it with the state at
$t_0+(k-1)h$. Thus the first reported step includes the initialized physical
state in this realization. Apply the declared mapping for other observations,
such as a direct output using current inputs, a derived quantity or a sample
carrying a device timestamp. See the [local model-time contract](../s7l2/docs/SIMULATION_MODEL.md#local-model-time-and-finite-runs).

To give the A/B trace physical units, specify what $a$ and $b$ represent,
their scaling and orientation, a physical law, and the step size and method
relating that law to the given recurrence. A measured comparison also needs a
matching observable and time origin. The execution example itself uses
integer-valued state and logical indices.

------------------------------------------------------------------------

# Coherence Domain

A Coherence Domain is a context in which temporal and phase relationships between Signals may be established.

A Coherence Domain is defined as:

    CD = (Signals, Relations)

where:

    Relations

represent meaningful phase or temporal relationships.

------------------------------------------------------------------------

# Coherence Independence

Coherence Domains are independent of:

- Functional Graph topology
- Deployment Graph topology
- Runtime implementation

A Coherence Domain may span multiple Nodes.

------------------------------------------------------------------------

# Deployment

Deployment is not part of the computational model.

Deployment affects execution location but does not affect computational semantics.

------------------------------------------------------------------------

# Observation

Observation is not part of the computational model.

Observation must not modify:

- State
- Structure
- Causality

Observation is therefore semantically transparent.

------------------------------------------------------------------------

# Derived Principles

The following principles follow directly from the formal model:

1.  State belongs only to Element Instances.
2.  Schemas define Structure, not State.
3.  Connections and element dependencies define causal precedence.
4.  Runtime enforces Causality.
5.  Scheduling is secondary to Semantics.
6.  Cycles require Causal Memory.
7.  Deployment does not alter Semantics.
8.  Observation does not alter Semantics.
9.  Coherence is independent of Deployment.
10. Logical activation indices can be defined without a physical time unit.

------------------------------------------------------------------------

# Summary

The S7 formal model is based on five primitive concepts:

    Signal
    State
    Element
    Connection
    Schema

From these concepts emerge:

    Structure
    Causality
    Dynamics
    Coherence
    Distributed Execution
    Observation

The model intentionally minimizes fundamental assumptions while remaining expressive enough to describe complex distributed causal systems.
