**30 December 2026 · Foundation 0.1**

*Charge a capacitor to one volt, connect it to an ideal inductor and watch the voltage. Now draw the same circuit with two integrators and two gain blocks. After a millisecond the simulated circuit may contain more than twice the energy you put into it. Where did the extra energy come from?*

The answer depends on what the word *same* means. Two diagrams can express the same circuit laws, start with the same charge and current, and expose the same signals. They can even evaluate every block in a perfectly valid causal order. One detail remains open. How does each integrator turn the state it has now into the state it will publish next?

**Abstract.** S7 is a system for building and executing dynamical models as networks of connected computational elements. We develop a common description of a counter, an event generator and a simulated circuit in terms of state transitions and observations. We show how two integer counters can generate any specified positive algebraic ratio, how a causal network defines a single transition, and how to choose a step count that bounds the phase error of an ideal LC simulation. We use these examples to ask which measurements would reveal that a model is wrong.

**Scope.** We use [Foundation 0.1](https://github.com/alukin/s7-speculations/blob/5eae188725ecf771be781cfb2be3576c1563acae/discussions/2026-12-30-natural-number-axioms.md) as a research baseline. The counter machines are mathematical examples. We identify the corresponding S7 runtime contracts separately. The [companion calculation](https://github.com/alukin/s7-speculations/blob/39b1f37c0ed6c6100432f0eeedcea55cbfbc1f61/articles/drafts/s7-foundations-checks.py) reproduces the examples with Python's standard library.

## 1. What an analog computer teaches us

On an electronic analog computer, an engineer can build an oscillator by patching the output of one integrator into the input of another and returning the second output with the appropriate sign. The initial voltages matter. With both integrators initially at zero, the ideal unforced circuit stays at zero. Reverse one sign and the same collection of parts can produce exponential growth.

The patch cords tell us which quantity affects which other quantity. The capacitors tell us where the machine remembers its past. A probe tells us what we can observe. These are different pieces of information, and an engineer wants all three on the diagram.

S7 combines that way of building a model with the block-diagram language of William McC. Siebert's *Circuits, Signals, and Systems* [1]. A digital implementation adds a question that the wiring alone cannot settle. When one block reads another's output, which value does it see?

The mathematical tools come from operational semantics, symbolic dynamics, computable analysis and numerical integration. Our purpose is to bring them together in the design and validation of executable models. We separate three descriptions throughout the article.

| Description | Question in the oscillator example |
|---|---|
| Execution | Can each block obtain the inputs it needs to publish a value? |
| Physical model | What do the signals measure, and what must the circuit conserve? |
| Numerical realization | How closely does a particular update reproduce that behaviour at the chosen resolution? |

An algebraic proof can settle the first question for a class of graphs. A circuit law supplies a test for the second. The third needs an error analysis or a measurement, often both.

## 2. What does an increment do?

Consider two expressions that a programmer rarely confuses.

$$
n+1 \qquad\qquad n\gets n+1
$$

The expression on the left denotes a number. The command on the right reads a register, evaluates the expression and writes the result. If we execute the command twice, the second occurrence reads the value written by the first. If we merely write the expression twice, nothing has changed.

### Arithmetic and finite constructions

We take the natural numbers with zero, unity, addition and multiplication. The familiar commutative semiring laws apply. We choose the natural numbers explicitly, since many structures satisfy those laws. Successor is $S(n)=n+1$.

Why take addition as primitive? Suppose you have two apples and a friend gives you two more. You can put the apples together before counting them. For disjoint collections, the size of their union is the sum of their sizes. This interpretation explains the value of a sum. A machine that implements the same sum by repeated increments must also know when to stop. Moving that responsibility into a hidden loop would distort any claim about the number of registers required.

### What finite execution means

We make three assumptions about an admitted machine.

1. Each realized state and input has a finite representation.
2. Each transition on an admissible state and input finishes after finite work, including any internal iteration.
3. We impose no common storage bound across all finite runs. A particular machine may still have a fixed bound.

The intended reading of *arbitrary* is operational. Supply any finite numeral and we can form its successor. Supply a finite execution length and we can examine that many transitions. The machine never needs to store a completed collection of all numerals. We use classical analysis as an external language when comparing our constructions with established engineering formulas. The distinction matters whenever a limit appears. The appendix gives the logical background.

### State, action and control

A state $s$ assigns a natural number to each of a finite list of registers. For a register $x$, write

$$
s \xrightarrow{\mathrm{INC}(x)} s[x\mapsto s(x)+1].
$$

The notation on the right leaves every other register unchanged. Even $x\gets x+0$ can be an action. An observer who sees only the register value cannot tell whether that action occurred.

We borrow this description from operational semantics and use guarded commands for conditional actions [3, 4]. In the examples below, testing a guard and applying the selected update count as one transition. Comparison is available directly. Expressions use exact arithmetic. These are choices about the machine we are studying. A cost analysis must still account for operand widths and temporary storage.

For a fixed primitive recursive update $F$, primitive recursive arithmetic [5] lets us describe a finite run by

$$
\begin{gathered}
R(0,s)=s,\\[5pt]
R(k+1,s)=F(R(k,s)).
\end{gathered}
$$

Here $k$ belongs to the calculation *about* the machine. The machine receives only $s$. Giving it free access to $k$ would silently add a clock.

## 3. An oscillator whose state never repeats

Take two registers initially equal to zero. At every activation execute one branch.

~~~text
if A > B
    B ← B + 1
else
    A ← A + 1
~~~

Let a probe record the value of $A>B$ immediately before the update.

| Completed actions | A | B | Probe | Next increment |
|---:|---:|---:|:---:|:---:|
| 0 | 0 | 0 | false | A |
| 1 | 1 | 0 | true | B |
| 2 | 1 | 1 | false | A |
| 3 | 2 | 1 | true | B |
| 4 | 2 | 2 | false | A |

**Proposition 1.** The probe has period two. No complete state occurs twice.

**Proof.** Each pair of actions takes $(k,k)$ through $(k+1,k)$ to $(k+1,k+1)$. Meanwhile $A+B$ increases by exactly one per action. A repeated state would have the same sum. This proves both statements for every finite run.

Let $H(A,B)=A-B$. On reachable states, $h=H(A,B)$ takes only the values 0 and 1, and the probe reads true exactly when $h=1$. Write $c=A+B$. A change of coordinates separates the two behaviours.

$$
\begin{gathered}
h_{n+1}=1-h_n,\\[5pt]
c_{n+1}=c_n+1.
\end{gathered}
$$

The pair $(h,c)$ retains the full state because $2A=c+h$ and $2B=c-h$. A one-bit toggle discards $c$ yet predicts every future probe reading. The reason is stronger than agreement at the current step. All reachable states with the same $h$ give the same *next* $h$. We will use this criterion again when we ask what an energy meter can tell us about an oscillator.

### What does a clock cost?

To distinguish counts from zero through $N$, a clock and its observer together need at least $N+1$ distinguishable configurations. With $m$ bits the condition is $2^m\ge N+1$. Binary counting attains the bound. A count as large as $10^{80}$ fits in 266 bits. Preserving an arbitrary history of $N$ binary events can require $N$ bits.

Foundation 0.1 treats exhaustion of a particular computer's memory as an implementation constraint. It requires every realized state to have a finite representation and imposes no common upper bound on all runs. Memory growth remains a property to measure. For example, $x\gets x^2$ starting at 2 needs $2^k+1$ bits in ordinary binary after $k$ actions. The logarithmic cost of counting says little about the cost of the state being counted.

## 4. Hearing a number in a sequence of events

Start again with $A=B=1$. Imagine two event sources. The first labels its events by $1,4,9,16,\ldots$ and the second by $2,8,18,32,\ldots$. We merge the two ordered lists by emitting the smaller current entry and advancing only its source. We need no stored lists.

~~~text
if A*A < 2*B*B
    emit A-event and increment A
else
    emit B-event and increment B
~~~

The first twelve events are **A B A B A A B A B A A B**. An emitted letter identifies the chosen branch. We have no external time scale. Frequency here means the relative count of events over a specified observation window.

Replacing the test by $qA\le pB$ merges two arithmetic progressions. For relatively prime positive $p,q$, the first labels through $pq$ contain $p$ A-events and $q$ B-events. Translating every label by $pq$ reproduces the same ordering, including the tie rule. The word repeats in blocks of $p+q$.

For the square comparison, equality would require $A^2=2B^2$. This forces $A$ even, then $B$ even. Removing their common factor of two would give a smaller positive solution of the same equation. Descent rules out a tie.

### A finite guarantee for the square-root oscillator

**Proposition 2.** Supply any positive integer $P$. After $18P$ actions, and at every later finite step, the two registers satisfy

$$
\begin{gathered}
P A^2 < 2P B^2+B^2,\\[5pt]
2P B^2 < P A^2+B^2.
\end{gathered}
$$

An observer using ordinary fractions would write this as $|(A/B)^2-2|<1/P$. The machine never evaluates a square root or performs division.

**Proof.** Maintain the two inequalities

$$
\begin{gathered}
A^2<2(B+1)^2,\\[5pt]
2B^2<A^2+4B.
\end{gathered}
$$

Both hold initially. When $A$ advances, the guard gives $A^2<2B^2$ and hence $A<2B$. Adding $2A+1$ to the old square gives $(A+1)^2<2(B+1)^2$. The other inequality becomes easier.

When $B$ advances, $2B^2\le A^2$. Thus $2(B+1)^2\le A^2+4B+2<A^2+4(B+1)$. The first inequality becomes easier. This proves the invariant.

After $n$ actions, $A+B=n+2$. The first inequality gives $A<2B+2$, so $n<3B$. For $n\ge18P$ we have $B>6P$, which implies $P(4B+2)<B^2$. The two claimed bounds follow by expanding the invariant. The constant 18 is a sufficient budget. We make no claim of optimality.

The initial ones matter. The actual event counts are $a=A-1$ and $b=B-1$. In the observer's notation the rule increments $A$ when $D=A-\sqrt{2}B$ is negative and increments $B$ otherwise. An A-event adds one to $D$ and a B-event subtracts $\sqrt{2}$. Hence $-\sqrt{2}\le D\le1$ is invariant. Substituting the event counts gives

$$
-1\le a-\sqrt{2}b\le\sqrt{2}.
$$

Thus the discrepancy stays bounded while $b$ grows. If a fixed block of $u$ A-events and $v$ B-events repeated indefinitely, every repetition would shift the discrepancy by $u-\sqrt{2}v$. For a nonempty block this is nonzero. Sufficiently many repetitions would violate the bound. The same argument can be read as a finite test against any proposed period.

### How far can a polynomial guard take us?

The golden ratio suggests a second example. Compare $A^2$ with $AB+B^2$. For positive $A,B$ the sign changes precisely when $A/B$ crosses the positive root of $x^2-x-1$.

**Theorem (two-counter representation).** For every positive real algebraic number $\alpha$ there is a machine with two persistent natural-number counters and finitely many polynomial comparison guards whose counter ratio tends to $\alpha$. Starting at $(1,1)$, it satisfies at every step

$$
\left|\frac AB-\alpha\right|\le \frac{\max(1,\alpha)}{B}.
$$

**Construction and proof.** Choose an integer polynomial $p$ with $\alpha$ as a simple root and a positive rational interval $(l,u)$ isolating that root, with neither endpoint a root. Such a choice exists because the minimal polynomial over the rationals has simple roots and finitely many roots. Clear its denominators. The coefficients and interval specify the machine. A polynomial alone can leave several candidate roots.

1. If $A/B\le l$, increment $A$. If $A/B\ge u$, increment $B$. Cross multiplication implements both guards.
2. Inside the interval, use the sign of $B^d p(A/B)$, where $d$ is the degree. A simple isolated root changes sign. Comparing the sign with that at $l$ tells us which side we are on. At equality choose $B$.
3. Move terms with negative coefficients to the other side of each comparison. Every test now uses natural-number addition, multiplication and comparison.

The machine increments $A$ exactly when $A<\alpha B$. Initially $D=A-\alpha B=1-\alpha$. For $D<0$ the update adds 1, and for $D\ge0$ it subtracts $\alpha$. Both preserve $-\alpha\le D\le1$. Dividing by $B$ proves the stated bound. Choose an integer $M>\max(u,1)$. Since $A+B=n+2$ and $A\le MB+1$, we have $n+1\le(M+1)B$. Thus $n\ge (M+1)MP$ guarantees $B>MP$ and hence error below $1/P$. This finite budget requires only the supplied data.

This construction uses two persistent counters and a finite collection of guards. The coefficients, interval endpoints and temporary products still cost storage. We have shown sufficiency under those assumptions. Whether a single polynomial comparison without interval guards achieves the same generality is a separate question.

### The event stream as a mechanical word

Here the distinction between a ratio and a share matters. For irrational $\alpha$, put $\rho=\alpha/(1+\alpha)$. The ratio of A-events to B-events approaches $\alpha$, while the share of A-events among *all* events approaches $\rho$. In fact the number $a_n$ of A-events in the first $n$ actions is exactly

$$
a_n=\lfloor(n+1)\rho\rfloor.
$$

Initially both sides vanish. Substituting $A=a_n+1$ and $B=n-a_n+1$ into the guard gives $a_n+1<(n+2)\rho$. Since $0<\rho<1$ and the right side is never an integer, this is precisely when the floor increases. This proves the formula by induction.

Coding A as 1 and B as 0 gives the successive differences of these floors. In symbolic dynamics this is a mechanical word of slope $\rho$ and intercept $\rho$, hence a Sturmian word [9]. Equivalently, an observer can describe the events by a rotation through $\rho$ turns, recording each wrap around the circle. The polynomial guards implement this classical sequence without storing an irrational angle.

## 5. From counts to integrals

The registers so far hold natural numbers. To represent signed values, use a pair $(a,b)$ with the intended value $a-b$. Equality of two such pairs reduces to $a+d=b+c$ for $(a,b)$ and $(c,d)$. For fractions with positive denominators use cross multiplication. These representations let a machine with natural-number arithmetic express a much larger family of calculations. They can also store enormous redundant common factors.

For a real-valued quantity we use a terminating procedure $R$. On each positive integer request $P$ it returns two rationals $R(P)=(L_P,U_P)$. Require, for all positive $P,Q$,

$$
\begin{gathered}
L_P\le U_P,\\[5pt]
U_P-L_P<1/P,\\[5pt]
L_P\le U_Q.
\end{gathered}
$$

The last condition prevents different requests from enclosing incompatible answers. In classical analysis, $\sup_P L_P$ lies in every interval because each $U_Q$ bounds every lower endpoint. The shrinking widths make that common point unique. This is an interval representation of a computable real [6]. The machine need only produce the requested pair and satisfy the guarantees. Primitive recursive constructions cover our examples. We have made no claim that this restriction captures every computable real.

It is tempting to drop the certificate and keep calculating terms until the display stops changing. Specker's example [7] explains the danger. A bounded increasing computable sequence of rationals can have a noncomputable limit in classical analysis. The ability to generate another sample does not tell us how much of the answer remains unseen.

### An integral with a stopping rule

For a decreasing function on the unit interval, a right-endpoint rectangle on each subinterval gives a lower bound and a left-endpoint rectangle gives an upper bound. With $N$ equal subintervals and exact endpoint values, all interior contributions cancel in the difference.

$$
U_N-L_N=\frac{f(0)-f(1)}{N}.
$$

There is a second finite fact behind this construction. Splitting a rectangle can only increase the lower sum and decrease the upper sum. Any two finite partitions have a finite common refinement obtained by merging their endpoints. Their enclosures therefore overlap, even when one grid does not divide the other. This supplies the consistency that a small width alone cannot guarantee.

Take $f(x)=4/(1+x^2)$. Classical calculus identifies the area as $\pi$ by evaluating $4\arctan x$ at the endpoints. The finite construction needs only rational terms.

$$
\begin{gathered}
L_N=\sum_{k=1}^{N}\frac{4N}{N^2+k^2},\\[5pt]
U_N=\sum_{k=0}^{N-1}\frac{4N}{N^2+k^2}.
\end{gathered}
$$

Their difference is exactly $2/N$. Choose $N=2P+1$ before computing the first rectangle.

| Rectangles | Lower sum | Upper sum | Exact width |
|---:|---:|---:|---:|
| 4 | 2.881177 | 3.381177 | 1/2 |
| 16 | 3.078442 | 3.203442 | 1/8 |
| 64 | 3.125927 | 3.157177 | 1/32 |
| 256 | 3.137684 | 3.145496 | 1/128 |

The displayed decimals are rounded for reading. The rational sums carry the certificate. This intentionally slow method makes the stopping rule visible.

### What changes for a live signal?

For a general continuous function we need information about what happens between evaluations. In standard computable analysis a computable continuous function on a computably compact interval admits effective uniform control of its variation [6]. One sufficient input for our own construction is a known bound $|f(x)-f(y)|\le K|x-y|$. On the unit interval, summing the areas of $N$ error triangles bounds the left-rule error by $K/(2N)$. If each sample value also has error at most $\epsilon$, add $\epsilon$ to the area budget.

A stream of ADC readings gives us no such bound by itself. A narrow triangular pulse between consecutive samples could leave both readings unchanged. For a constant sampling interval $h$ and held values $x_j$, the running area follows $S_{j+1}=S_j+h x_j$. A running sum integrates the chosen piecewise-constant reconstruction exactly in exact arithmetic. To claim the same accuracy for the analog input, we need a signal model.

An LC circuit adds another difficulty. Each integrator receives a signal produced by the other branch of the feedback loop. We can no longer refine the grid while assuming the sampled function stays unchanged.

## 6. From arithmetic machines to causal dynamical systems

What does the two-counter machine have in common with an LC circuit? At the start of a step, each has a state. A rule determines what an observer can read now and what state will be available next. Write an executable model as

$$
\begin{gathered}
\mathcal M=(S,U,Y,F,G,s_0),\\[5pt]
y_n=G(s_n,u_n),\\[5pt]
s_{n+1}=F(s_n,u_n).
\end{gathered}
$$

Here $S,U,Y$ are the domains of states, inputs and outputs. The initial state is $s_0$. The transition $F$ and observation $G$ obey the finite execution assumptions of Section 2 and are deterministic on admitted data. For an autonomous machine we can omit the input. A probe that reads only stored state has $y_n=H(s_n)$.

![The stored state and current input feed both the observation and the transition. Only the transition writes the next state.](/s7/transition.svg)

| Machine | Stored state | Transition | What the observer reads |
|---|---|---|---|
| Counter | $n$ in a register | Increment | Count |
| Alternating probe | $(A,B)$ | Increment the selected counter | $A>B$ |
| Algebraic oscillator | $(A,B)$ | Apply polynomial guards | Selected event |
| Quadrature | Grid size, index and partial sums | Add the next pair of rectangles | Enclosure on completion |
| LC simulation | Voltage and current | Coupled numerical update | Voltage, current or energy |
| S7 schema | Element states | Evaluate dependencies and stage updates | Selected published signals |

A current input may affect $y_n$ immediately. That is causal because no future input is needed. A strictly causal output depends only on earlier inputs and the initial state. In S7, publishing a stored state before consuming the current input provides such a boundary.

The index $n$ counts transitions. Nothing in the equations tells us how many seconds one transition represents. In a uniformly sampled model we supply $t_n=t_0+nh$. Changing $h$ changes the physical scale and may change $F$ itself, as it does for an integrator. The algebraic oscillator requires no such mapping.

**When may we discard state?** For an autonomous system a reduced state $H(s)$ evolves on its own precisely when, for all reachable $s,t$,

$$
\begin{gathered}
H(s)=H(t)\\[5pt]\Longrightarrow\;H(F(s))=H(F(t)).
\end{gathered}
$$

Then we can define the reduced update by taking any representative of the current observation. The implication guarantees the same answer for every choice. Section 3 used this property to replace two counters with a bit. To reproduce additional outputs, those outputs must also be determined by the retained information.

## 7. When can a diagram execute?

An S7 schema contains connected elements with typed ports. The exact natural-number registers above are a model for reasoning about computation. A concrete S7 port has a declared representation, and fixed-width arithmetic can change the behaviour. For example, a binary64 counter incremented by one under round-to-nearest, ties-to-even will stall at $2^{53}$. An implementation of the counter proofs must establish its usable range or supply exact growing storage. A step has a publication boundary. For our purposes the decisive distinction is whether a particular output needs a current input. The contracts below follow the [S7 formal model](https://github.com/alukin/s7/blob/19b3236ad14c77803f9bd91fd7b8c2580944c165/doc/S7_Formal_Model.md) and [simulation semantics](https://github.com/alukin/s7/blob/19b3236ad14c77803f9bd91fd7b8c2580944c165/s7l2/docs/SIMULATION_MODEL.md).

| Element | Published output | Current input needed to publish? |
|---|---|---|
| Gain | $y_k=g x_k$ | Yes |
| Accumulator including the current sample | $y_k=s_k+x_k$ | Yes |
| Unit delay | $y_k=s_k$, with $s_{k+1}=x_k$ | No |
| Forward Euler integrator | $y_k=s_k$, with $s_{k+1}=s_k+h x_k$ | No |

The accumulator is the revealing case. It has memory, yet it still requires the current input. Placing it in a feedback path does not by itself remove a circular dependency. In S7 terminology, an element that can publish its output from earlier state alone supplies *causal memory*.

**Proposition 3.** Fix the starting states and external inputs of a finite graph. Suppose each current output is a deterministic function of its declared dependencies, all required evaluations are defined, and the current-output dependency graph is acyclic. Then every topological evaluation order yields the same published values.

**Proof.** A finite acyclic graph has a vertex with no incoming edge. Otherwise, following predecessors would eventually revisit a vertex. The starting data determine the output of any such vertex. Remove the evaluated vertex, retaining its value as input to its successors. Repeating this argument determines every output. Independent choices cannot change the inputs of an evaluated vertex. If the next-state rule is also deterministic and reads these same fixed values, it determines a unique next state.

**Corollary (finite composition).** Under Proposition 3, suppose the graph has finitely represented starting states and inputs. Let each output and next-state evaluation terminate with a finite representation and each staged state be admissible for the next step. Then the whole schema defines a single machine of Section 6.

**Proof.** Collect the element states into one finite tuple. Evaluate the finite list of current outputs in topological order, retaining the selected publications as $G$. Each evaluation receives finite data and terminates. Compute the staged states from the fixed starting data and evaluated values, collecting them as $F$. Proposition 3 gives order independence. Induction gives a finite computation for every finite sequence of admissible inputs. No uniform bound on work per step follows.

The assumptions do real work. An undeclared write to shared memory can change an output when two blocks exchange order. A numerical solver can fail to converge. A cycle of instantaneous dependencies can even have a unique algebraic solution and still lack a topological evaluation order. The proposition supplies a sufficient execution rule, without claiming that every other graph is meaningless.

### Nonlinearity, hierarchy and distribution

A memoryless nonlinear block can evaluate $y=x^3$ as readily as a gain evaluates $y=gx$. A threshold comparison also has a well-defined local output once we specify the equality case. Hysteresis needs the previous mode. A discontinuity poses a further question about events between samples. Local evaluation can be simple while the closed-loop dynamics remain difficult to predict.

A nested plant may expose both a path through an integrator and a path that forwards a current input. Only the first path supplies a causal boundary. Replacing the entire plant with a box labelled “stateful” would lose the information needed to check feedback. S7 examines these dependencies through nested schemas on a node. Putting a delay around the box changes the loop by one sample.

Across machines the [deployment schedule](https://github.com/alukin/s7/blob/19b3236ad14c77803f9bd91fd7b8c2580944c165/s7l2/docs/DISTRIBUTED_CAUSAL_SCHEDULE.md) adds explicit send-before-receive dependencies for matched streams. Even a correct schedule says little about the physical simultaneity of samples captured by two independent ADC clocks. That needs separate evidence about timing and synchronization.

## 8. Back to the charged capacitor

Let $V$ be the capacitor voltage and take positive $I$ to discharge the capacitor through the inductor. In a lumped, lossless LC model [8],

$$
C\frac{dV}{dt}=-I,\qquad L\frac{dI}{dt}=V.
$$

These equations add physical assumptions to the graph. We have chosen constant positive $L,C$, negligible parasitics, no resistance, no source and a sign convention. The stored energy is

$$
\begin{gathered}
E=\frac12 CV^2+\frac12 LI^2,\\[5pt]
\frac{dE}{dt}=V(-I)+I V=0.
\end{gathered}
$$

The corresponding analog-computer diagram has two cross-coupled integrators. The marked initial values are part of the model.

![The voltage drives the current integrator through gain 1/L. The current feeds back through gain −1/C to the voltage integrator.](/s7/lc-loop.svg)

In the forward Euler realization both integrators publish their old values. The gain blocks then have everything they need. The integrators stage their new values together. Updating the voltage first and using the *new* voltage immediately in the current update would implement a different numerical method.

### The first millisecond

Let $L=10$ mH, $C=1$ µF, $V_0=1$ V and $I_0=0$. The initial energy is $0.5$ µJ. Choose an interval $h=10$ µs. The circuit has a natural angular frequency of $10\,000$ rad/s, so $s=h/\sqrt{LC}=0.1$.

For transparent arithmetic, measure voltage in units of $V_0$ and current in units of $V_0\sqrt{C/L}$. Denote the resulting quantities by $u,v$. Now $E/E_0=u^2+v^2$. With a prime denoting the next stored value, the two Euler updates become

$$
u'=u-sv,\qquad v'=v+su.
$$

Square and add. The cross terms cancel.

$$
(u')^2+(v')^2=(1+s^2)(u^2+v^2).
$$

**Proposition 4.** After $N$ updates the energy ratio is exactly $(1+s^2)^N$ in exact arithmetic. For our first millisecond,

$$
\frac{E_{100}}{E_0}=\left(\frac{101}{100}\right)^{100}
\approx 2.70481383.
$$

We have located the extra energy in the update rule. The discrete displacement is tangent to the circle of constant energy. Its endpoint lies outside the circle. More bits will reproduce that error more accurately.

### A second experiment on the same circuit

Use the average of the old and new derivatives over the step. On this linear model the coupled trapezoidal equations can be solved exactly. Set

$$
\begin{gathered}
c=\frac{4-s^2}{4+s^2},\\[5pt]
d=\frac{4s}{4+s^2}.
\end{gathered}
$$

Then $u'=cu-dv$ and $v'=du+cv$. Since $c^2+d^2=1$, the energy is preserved exactly. The phase increment, however, is $2\arctan(s/2)$ where the physical model requires $s$. The oscillator runs slow. For the rational step ratios in this experiment, the entire state update can be performed on pairs of integers. Trigonometry enters when the observer measures phase.

The energy meter is an example of the reduction in Section 6. For this update $H(u,v)=u^2+v^2$ has the exact reduced rule $H'=H$. A meter that simply holds its initial reading would pass every energy check. It could never tell us when the voltage crosses zero.

### Choosing the step count before running the model

The arctangent used in Section 5 gives a bound on the unwrapped phase lag. For $s=\omega T/N>0$, with $\omega=1/\sqrt{LC}$ and total duration $T$,

$$
\begin{aligned}
\Delta\phi_N&=N\left(s-2\arctan\frac{s}{2}\right)\\[5pt]
&=N\int_0^s\frac{x^2}{4+x^2}\,dx\\[5pt]
&\le \frac{Ns^3}{12}=\frac{(\omega T)^3}{12N^2}.
\end{aligned}
$$

The integral follows by differentiating the expression in parentheses and checking its value at zero. Replacing the denominator by 4 gives the upper bound. To guarantee lag below $\epsilon>0$ radians it suffices to choose

$$
12\epsilon N^2>(\omega T)^3.
$$

For our millisecond, $\omega T=10$. A budget of one milliradian gives $12N^2>1\,000\,000$ after clearing denominators. The first count passing this test is **289 updates**. The test uses integer arithmetic and requires no evaluation of an inverse tangent. It bounds discretization error for the exactly solved recurrence.

The table keeps the physical interval fixed at 1 ms. The companion script iterates both recurrences with exact fractions and checks the energy identities. It evaluates the displayed phase diagnostic in floating point.

| Updates | Interval (µs) | Euler energy / initial | Trapezoidal energy / initial | Trapezoidal phase lag (rad) |
|---:|---:|---:|---:|---:|
| 100 | 10 | 2.704814 | 1 | 0.008321 |
| 200 | 5 | 1.647693 | 1 | 0.002083 |
| 400 | 2.5 | 1.283925 | 1 | 0.000521 |
| 800 | 1.25 | 1.133137 | 1 | 0.000130 |

These are reference calculations independent of the S7 runtime. They give two different ways a validation test can miss an error. Checking the graph alone accepts the energy-growing realization. Checking energy alone accepts an oscillator with the wrong frequency.

**A reproduction detail for S7.** For the causal-memory Euler blocks, successful step 1 publishes the initial state and stages the first update. Publication 101 therefore shows 100 updates. The runtime attaches the graph-step timestamp to the observation. Compare by update count or explicitly account for this offset when aligning an analytical trace. Also select the coupled implicit trapezoid mode for the second comparison. A sampled quadrature block that uses the current input has a different publication contract.

The [S7 implicit trapezoid implementation](https://github.com/alukin/s7/blob/19b3236ad14c77803f9bd91fd7b8c2580944c165/s7l2/docs/TRAPEZOID_INTEGRATION.md) iterates to a convergence criterion and publishes the stored state on the same schedule. Its finite stopping tolerance and arithmetic introduce additional errors. Compare the runtime against the exact discrete recurrence first, then compare that recurrence against the physical model. The energy identity and the phase bound above apply to the second comparison. A failed solve must be reported separately.

## 9. What the S7 experiments establish

The project has tested a related question in a circuit with a switch. In an RC relaxation oscillator, a relay changes the driving rail when the voltage crosses a threshold. There are at least three possible sources of timing error. The voltage approximation may be wrong, the crossing may fall between samples, and the graph may deliberately delay the command.

The [H01 study](https://github.com/alukin/s7/blob/19b3236ad14c77803f9bd91fd7b8c2580944c165/s7_numeric_correctness/hybrid/README.md) reports 80 successful numerical runs, each covering at least 113 cycles. The rail agreed with the sampled reference at every publication. Reversing declaration order reproduced the publications. In 16 matched runs, delayed trapezoid and delayed RK4 switched on exactly the same samples even though their voltage propagation errors differed.

One case makes the distinction especially clear. At 512 Hz in the symmetric binary128 test, the first applied edge arrived 2.165 ms after the ideal crossing. Sampling accounted for 0.212 ms and the configured one-sample delay for 1.953 ms. Improving the smooth integration formula alone could not recover that sample.

The study also records rejected configurations. In particular, direct Gauss feedback would have required reevaluating a relay with history during internal stages. An explicit delay did not make the tested mixed-policy Gauss loop admissible either. A valid outer dependency order does not settle the legality of every internal numerical stage.

The [numerical validation matrix](https://github.com/alukin/s7/blob/19b3236ad14c77803f9bd91fd7b8c2580944c165/s7l2/docs/NUMERICAL_VALIDATION_MATRIX.md#release-precision-rerun) reports a complementary observation for a smooth harmonic trajectory. On the tested grid the smallest binary64 Gauss error occurred at 2,048 Hz. Binary128 still showed fourth-order convergence over the final three rate doublings through 262,144 Hz. A sampling-rate sweep can reveal the point where the expected improvement disappears.

These are results reported by the project for runtime sources at `97c16da`, with the hybrid harness in the development tree. We have not independently rerun those S7 tests for this article. Their fixtures, rejected graphs and reference choices limit the conclusions. They establish no general ranking of integration methods.

## 10. What remains to be done

The first oscillator and the last circuit pose the same experimental question. Which observable would expose a mistake in the model? A single alternating bit conceals elapsed count. A constant energy reading conceals phase drift. Even perfect agreement on a sequence of relay states can conceal voltage error.

Four investigations would extend the present results.

1. **Machine resources.** Give the polynomial guards an explicit bit-level implementation. Count state bits, temporary products and work per emitted event separately. Determine what a more restricted comparator can generate.
2. **Error in feedback.** The rectangle bound in Section 5 assumes a supplied function. Derive bounds for trajectories whose future inputs depend on earlier approximations. Extend the LC phase bound in Section 8 to include solver and rounding errors, then add a measured series resistance and a hysteretic switch. Track phase, energy balance and event indices independently.
3. **Composition across nodes.** State conditions under which moving a subgraph preserves its published sequence. Run the same initialized model locally and across two nodes with controlled transport delays. Declare whether a missed deadline invalidates the run or changes the input stream.
4. **Physical validation.** Measure both voltage and current in a real resonator. Estimate losses and probe loading independently. Check whether the observed decay is consistent with the energy dissipated by the measured resistance before attributing any discrepancy to the integrator.

The finite constructions here establish a route from counting to useful numerical models. They leave open how large a class of engineering systems admits affordable, certified error bounds. We make no claim to derive circuit laws from arithmetic or to have formally verified the whole S7 implementation.

For the engineer returning to the charged capacitor, the practical result is a short list of things to write on the diagram. Mark the initial states. Specify which values each block reads. Give the update equations and their physical scale. Then choose at least one measurement capable of proving the model wrong. For this oscillator, bring both an energy meter and a clock.

## Appendix. Logical background

Our set-theoretic background is ZF with the axiom of infinity replaced by its negation, with no additional choice axiom. Kaye and Wong [2, Theorem 4.5] give an interpretation of Peano arithmetic on the ordinals of this theory. Their stronger result about inverse interpretations has additional hypotheses. The counter calculations here use induction on natural numbers.

The finite budgets and invariants are statements about individual runs. We use classical analysis externally to identify the quantities they approximate and to compare them with circuit laws. The state and signal domains in Section 6 describe possible data. An execution never allocates those domains as collections.

## Reproduction and sources

Run `python3 s7-foundations-checks.py` from the directory containing this article, with assertions enabled. The script checks 10,001 counter states, the mechanical word formula, four rational enclosures, the 289-update threshold and four LC step sizes. These finite checks illustrate the proofs. The S7 source links above are pinned to the repository snapshot consulted for this draft.

1. William McC. Siebert, [*Circuits, Signals, and Systems*](https://mitpress.mit.edu/9780262690959/circuits-signals-and-systems/), MIT Press. The [S7 design note](https://github.com/alukin/s7/blob/19b3236ad14c77803f9bd91fd7b8c2580944c165/s7l2/docs/SIMULATION_MODEL.md) records the project’s use of this tradition.
2. Richard Kaye and Tin Lok Wong, [On Interpretations of Arithmetic and Set Theory](https://doi.org/10.1305/ndjfl/1193667707), *Notre Dame Journal of Formal Logic* 48(4), 2007, especially Theorems 4.5 and 6.6.
3. Cornell CS 4110, [The IMP Language](https://www.cs.cornell.edu/courses/cs4110/2018fa/lectures/lecture05.pdf), Lecture 5. See also Pitts and Kohn, [Computation Theory](https://www.cst.cam.ac.uk/teaching/2526/CompTheory/full-notes.pdf#page=18), chapter 2, for register machines.
4. Edsger W. Dijkstra, [Guarded commands, non-determinacy and formal derivation of programs](https://www.cs.utexas.edu/~EWD/transcriptions/EWD04xx/EWD472.html), *Communications of the ACM* 18(8), 1975.
5. Richard Zach, [Hilbert’s Program](https://plato.stanford.edu/entries/hilbert-program/), *Stanford Encyclopedia of Philosophy*. The connection between primitive recursive arithmetic and finitistic reasoning has several interpretations.
6. Klaus Weihrauch, [*Computable Analysis: An Introduction*](https://doi.org/10.1007/978-3-642-56999-9), Springer, 2000. The representation of the input function matters for the computability of an integral.
7. Jeremy Avigad, [Computability and Analysis](https://www.contrib.andrew.cmu.edu/~avigad/Talks/helsinki/helsinki1.pdf), lectures on proof theory and proof mining. See the example of a bounded increasing computable sequence with no computable limit.
8. MIT OpenCourseWare, [LC oscillations and field energy](https://ocw.mit.edu/courses/8-02x-physics-ii-electricity-magnetism-with-an-experimental-focus-spring-2005/65ece0c5fc0729d70766113914cc2f17_5_03_2002_edited.pdf), 8.02x, Electricity and Magnetism.
9. M. Lothaire, [Sturmian Words](https://www.cambridge.org/core/books/abs/algebraic-combinatorics-on-words/sturmian-words/D7AD019B0546AE7258C6B38B13F14CAE), chapter 2 of *Algebraic Combinatorics on Words*, Cambridge University Press. See the characterization by mechanical words of irrational slope.
