# SF05 physical prediction sheets

These predictions fix the inputs, observations and acceptance bounds for
SF06. Both fixtures are saved analog-computer graphs with two-stage
Gauss–Legendre integrators, one rate domain, F64 signals and constant
forcing. The numerical reference comes from solving the collocation
equations for these linear models. The physical reference comes from
Kirchhoff's laws and the ideal constitutive relations.
[Numerical test plan](../../doc/S7_Numerical_Modeling_Test_Plan.md),
[integrator references](INTEGRATOR_REFERENCES.md),
[Gauss method references](../../doc/S7_Scientific_Foundations_Sources.md#numerical-methods)

| Saved fixture | SHA-256 |
| --- | --- |
| [Two-integrator oscillator](../examples/2int_osc_gauss.s7diagram) | `596712ae911a2ffde9fe1657c40ae47b914acc6f7e51e5946002f73a00821419` |
| [RC discharge](../examples/linear/rc_discharge_gauss.s7diagram) | `5ec0911f587fa828f13f9d674975348eea6fdd3032562d68eaf9357613d20d76` |

## Sampling and comparison runs

Let $h$ be the outer model period in seconds. At completed step $k$, record
the declared model timestamp $kh$ and use $n=k-1$ for the published physical
state at $t_n=nh$. Step 1 publishes the initialized state. Step 2 publishes
the first evolved state. A direct output driven by those publications, such
as the RC derivative, describes their current state at $t_n$. Require the
exact initial LC pair $(1,0)$ and RC voltage $1\ \mathrm V$, and the
exact held source $0\ \mathrm V$ at every step. Each selected period is an
integer number of nanoseconds. Assert the exact model nanosecond timestamp
and step count independently of the state error.
[Model time](SIMULATION_MODEL.md#local-model-time-and-finite-runs),
[formal sample indexing](../../doc/S7_Formal_Model.md#numerical-realization-and-sample-indexing)

Use a fresh validated runtime for each rate. For refinement, set the
diagram's outer period and schema discretization on an in-memory copy,
keeping the topology, parameters and integrator types. Assert the resolved
rate. Sample each publication from $n=0$ through $n=N$ and use $k=N+1$
for the common physical endpoint $T=1\ \mathrm{s}$. For matched intermediate
comparisons use $t=0,0.2,\ldots,1.0\ \mathrm{s}$. Compare every publication
to its own rate's oracle. Record numerical diagnostics at each step and
require an accepted sample, a finite normalized last residual at most 1,
and zero numerical failures.

| Run | Rate | $h$ (s) | $N$ at $t_N=1$ s | Completed step $k$ | Model timestamp (s) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Coarse | 5 Hz | 0.2 | 5 | 6 | 1.2 |
| Half | 10 Hz | 0.1 | 10 | 11 | 1.1 |
| Quarter | 20 Hz | 0.05 | 20 | 21 | 1.05 |
| Saved rate | 1 kHz | 0.001 | 1000 | 1001 | 1.001 |

The saved 10-second Studio run has 10,000 completed steps at 1 kHz.
Its last state publication is at $t_{9999}=9.999\ \mathrm{s}$ with a model
timestamp of $10\ \mathrm{s}$. Use those indices when reproducing the saved
run in SF07. An observation of the physical state at exactly 10 seconds
requires one additional headless step.

## Conservative oscillator

Take an isolated ideal LC loop with current $i$ positive into the
capacitor's positive-voltage terminal. The model assumes constant
$C=1\ \mathrm{F}$ and $L=1\ \mathrm{H}$, zero loop resistance and no
external drive. Initialize $v(0)=V_*=1\ \mathrm V$ and $i(0)=0\ \mathrm A$.
The frequency is $\omega_0=1/\sqrt{LC}=1\ \mathrm{rad/s}$ and the current
scale is $I_*=C\omega_0 V_*=1\ \mathrm A$. The diagram fixes the normalized
frequency. The component values specify one ideal physical realization.

| Saved port | Quantity and interpretation |
| --- | --- |
| `eulerintegrator_1:0` | $x=v/V_*$, the normalized capacitor voltage, initialized to 1. A voltmeter across the capacitor measures $V_*x$. |
| `eulerintegrator_2:0` | $y=-i/I_*$, initialized to 0. A current measurement with the declared orientation reads $-I_*y$. The saved Scope channel labeled `v` taps this port through `w3`. Probe both integrator outputs directly for SF06. |
| `adder_1:0` | $-y$, which gives the voltage rate $-V_*\omega_0 y$ in V/s. The `[1,-1]` adder combines the zero source on its first input with $y$ on its second input. |
| `constant_1:0` | Zero contribution to the normalized voltage rate. The wire from $x$ to the other integrator gives the normalized complementary rate $x$. |

The laws are $C\dot v=i$ and $L\dot i=-v$. In normalized time
$s=\omega_0 t$ they give $dx/ds=-y$, $dy/ds=x$ and

$$
x(s)=\cos s,\qquad y(s)=\sin s,\qquad
E=\tfrac12(Cv^2+Li^2)=\tfrac12CV_*^2(x^2+y^2).
$$

The two power terms $vi$ and $-iv$ cancel. The predicted energy is
$E_0=0.5\ \mathrm J$ and the physical current initially moves in the
negative direction. The ideal phase advances at $\omega_0$.

Use $H=\omega_0 h$, $b=1-H^2/12$ and $c=H/2$. The exact Gauss rotation is

$$
p=\frac{b^2-c^2}{b^2+c^2},\qquad q=\frac{2bc}{b^2+c^2},\qquad
(x_{n+1},y_{n+1})=(p x_n-q y_n,\ q x_n+p y_n).
$$

The ideal discrete phase is $n\theta$, where
$\theta=2\operatorname{atan2}(c,b)$. The independent trace can use the
rotation recurrence or $(\cos(n\theta),\sin(n\theta))$. Since
$p^2+q^2=1$, the method preserves energy exactly in exact arithmetic.
It has a phase lag. Differentiating $\theta(H)$ gives

$$
H-\theta=\int_0^H \frac{z^4}{144(1+z^2/12+z^4/144)}\,dz
=\frac{H^5}{720}+O(H^7).
$$

At fixed $T=nh$ the lag $D_{\rm LC}=n(H-\theta)$ is fourth order. For the
ideal map the Euclidean state difference from the continuous orbit is
$2\sin(D_{\rm LC}/2)$ in the selected interval. Evaluate phase and energy
separately. Use the unwrapped $\operatorname{atan2}(y,x)$ starting at zero
and the normalized energy $x^2+y^2$. Retain both coordinates in the trace
to detect orientation and phase errors.

## RC discharge

Use the lab's ideal source, $R=1\ \Omega$, $C=1\ \mathrm F$ and
$\tau=RC=1\ \mathrm s$. At $t=0$ the boundary source becomes
$v_s=0\ \mathrm V$ and remains there. The capacitor starts at
$v(0)=V_*=1\ \mathrm V$. Let $i_C$ be positive into its positive-voltage
terminal. The circuit law is

$$
i_C=(v_s-v)/R=C\dot v,\qquad v(t)=V_*\exp(-t/\tau).
$$

Thus $\dot E_C=v i_C=-v^2/R$ and the resistor absorbs $P_R=v^2/R$.
The capacitor voltage is a directly measurable observable. The source
voltage can be measured at the drive terminal and the signed current can
be measured in series. [Linear response lab](../examples/linear/README.md#rc-first-order-response)

| Saved port | Quantity and interpretation |
| --- | --- |
| `state:0` | Capacitor voltage probe, in V. Let $x=v/V_*$ for the normalized checks. |
| `source:0` | The held drive voltage probe, exactly 0 V. |
| `derivative:0` | Voltage rate $(v_s-v)/(RC)$, in V/s. The weights `[1,-1]` have numeric scale $1/\tau=1\ \mathrm{s^{-1}}$. Also probe this port for the signed power check. |

Use $H=h/\tau$ and

$$
r=\frac{1-H/2+H^2/12}{1+H/2+H^2/12},\qquad x_{n+1}=r x_n,\qquad x_n=r^n.
$$

For the selected rates $0<r<1$. The effective discrete time constant is
$\tau_h=h/g$ with $g=-\log r$. Differentiating $g(H)$ gives

$$
H-g=\int_0^H \frac{z^4}{144(1-z^2/12+z^4/144)}\,dz
=\frac{H^5}{720}+O(H^7).
$$

The ideal discrete decay is slower than the continuous decay. At fixed
$T$ the positive voltage bias $D_{\rm RC}=V_*(r^N-e^{-T/\tau})$ is fourth
order. The exact bias can also be evaluated as
$V_*e^{-T/\tau}\operatorname{expm1}(N(H-g))$. Fit no parameters to the
trace. From the measured normalized endpoint $\widehat x_N$ and exact
initial voltage evaluate $\widehat\tau=-T/\log(\widehat x_N)$ and compare
to $\tau_h$ and $\tau$. Check that
the sampled voltage remains positive and strictly decreases. Compute
the capacitor power independently as $C v\,\dot v$ using the derivative
probe. Require negative signed capacitor power and agreement with
$-v^2/R$ within the evaluation allowance below.

## Independent Gauss map

For one linear mode $X'=\lambda X$, set $\zeta=h\lambda$ and
$Y_i=X_n+\zeta \sum_j a_{ij}Y_j$, with $a_{11}=a_{22}=1/4$ and
$a_{12}=1/4-\sqrt3/6$, $a_{21}=1/4+\sqrt3/6$. The determinant of $I-\zeta a$ is
$1-\zeta/2+\zeta^2/12$. Solving the two stage-value equations gives
$(Y_1+Y_2)/2=X_n/(1-\zeta/2+\zeta^2/12)$. Therefore the update
$X_{n+1}=X_n+\zeta(Y_1+Y_2)/2$ multiplies the mode by

$$
G(\zeta)=\frac{1+\zeta/2+\zeta^2/12}{1-\zeta/2+\zeta^2/12}.
$$

For LC use the complex coordinate $x+\mathrm i y$, so $\zeta=\mathrm i H$.
Rationalizing $G(\mathrm i H)=(b+\mathrm i c)/(b-\mathrm i c)$ yields the
real rotation above. For RC use $\zeta=-H$. SF06 can generate both discrete
references directly with rational arithmetic or at least 40 decimal digits
using the displayed recurrences. Evaluate the continuous trigonometric and
exponential references at that precision before rounding for comparison.
The displayed maps make the reference independent of the S7 stage solver.

## Error budgets and falsification

Use the following budgets for $0.001\le h\le0.2\ \mathrm{s}$ and
$0\le t_n\le10\ \mathrm{s}$ with the stated initial conditions. The
normalized state norm is Euclidean for LC and absolute for RC. Normalize
energy by $E_0$ and power by $V_*^2/R$. Separate the errors as follows.

1. **Iteration.** In dimensionless time the generator $M$ of either model
   is a signed permutation (LC) or $-1$ (RC), so $\|M\|_\infty=1$.
   The exact stage-slope matrix is $I-H(a\otimes M)$ with
   $\|a\|_\infty=1/2+\sqrt3/6$. Its inverse has infinity norm bounded by
   $1/(1-H\|a\|_\infty)<1.19$ by the geometric series. The documented
   stopping rule bounds the component of the computed residual multiplied
   by $H$ by $10^{-13}+(10^{-13}+16\epsilon)m$, where $m$ bounds the
   largest base and accepted stage magnitude and $\epsilon=2^{-52}$.
   For this envelope take $m=2$. From a base norm at most 1.01, the stage
   equation bounds the stage norm by the base plus
   $H\|a\|_\infty$ times the slope norm. The slope norm is at most the
   stage norm plus the residual. Solving the resulting inequality with
   the stopping rule bounds the accepted magnitudes below 1.21, leaving
   margin for rounding. The endpoint average has weights summing to 1.
   After multiplying by 1.19 and by $\sqrt 2$ for the two LC lanes,
   the iteration allowance is below $5.2\times10^{-13}$ per step in the
   comparison norm. Use the same upper bound for RC.
   [Solver acceptance](COUPLED_INTEGRATION.md#eligible-regions-and-failures),
   [residual scaling](../s7core/src/runtime.cpp)
2. **Roundoff and oracle evaluation.** Reserve $128\epsilon$ per lane
   per endpoint for rounded coefficients and period, stage formation,
   residual evaluation and endpoint arithmetic. In the accepted envelope
   the slopes have magnitude below 3, intermediates have magnitude at most
   6, and fewer than 24 rounded scalar operations along these paths
   contribute to a lane. At unit roundoff $\epsilon/2$ this amounts to
   $72\epsilon$ before allowing for amplification below 1.19 and slack
   for rounded constants. Newton's search arithmetic is covered by the
   accepted residual. The two-lane allowance is less than
   $4.1\times10^{-14}$. Reserve $2\times10^{-14}$ per comparison for the
   reference evaluation and conversion. The exact LC and RC maps are
   nonexpansive in the comparison norm. A conservative accumulated
   implementation-to-discrete allowance is therefore
   $B_n=6\times10^{-13}n+2\times10^{-14}$. Over at most 10,000 intervals,
   this keeps the base norm within 1.01 as used above.
3. **Discretization.** Use the exact gap from the discrete to the continuous
   reference at each $t_n$. For LC use the phase integral or the chord
   error above. For RC use $V_*(r^n-e^{-t_n/\tau})$. The state error
   against the continuous trajectory must lie
   within the resulting gap plus $B_n$ in normalized units. Validate the
   discrete map against $B_n$ separately, including at the saved rate.

Require $|E_n/E_0-1|\le2B_n+B_n^2+16\epsilon$ for LC. Require the observed
unwrapped phase to agree with $n\theta$ within $2B_n$. For RC let
$d=(\tau/V_*)\,\dot v$ from the derivative probe. Require $x d<0$ and
$|x d+x^2|\le16\epsilon$. Check that $\widehat\tau$ lies between
$-T/\log(r^N-B_N)$ and $-T/\log(r^N+B_N)$ at $T=1\ \mathrm s$.
Report the maximum and RMS state errors separately against the discrete and
continuous references, along with the endpoint values. Relative error
against the discrete map uses the reference norm as denominator ($1$ for LC
and $r^n$ for RC), with allowance $B_n$ divided by that norm.

Analytical gaps at physical $T=1\ \mathrm s$ are given below. Report the
observed order from the phase lag and voltage bias separately with
$p=\log_2(e_h/e_{h/2})$. For a predicted gap $D$, bound the measured gap by
$[D-b,D+b]$ with $b=2B_N$ for phase and $b=V_* B_N$ for voltage.
For each coarse/fine pair form the order interval by taking the lower
coarse gap over the upper fine gap and the upper coarse gap over the
lower fine gap. Use the three refinement rates, for which the lower
gaps are positive. The saved-rate gaps are below the implementation
budget. Use that rate for the discrete, sign and alignment checks.

| $h$ (s) | LC phase lag (rad) | RC excess voltage (V) | RC excess time constant (s) |
| ---: | ---: | ---: | ---: |
| 0.2 | $2.2169313\times10^{-6}$ | $8.1945722\times10^{-7}$ | $2.2275182\times10^{-6}$ |
| 0.1 | $1.3880622\times10^{-7}$ | $5.1124784\times10^{-8}$ | $1.3897158\times10^{-7}$ |
| 0.05 | $8.6792638\times10^{-9}$ | $3.1938731\times10^{-9}$ | $8.6818474\times10^{-9}$ |
| 0.001 | $1.3888888\times10^{-15}$ | $5.1094370\times10^{-16}$ | $1.3888890\times10^{-15}$ |

In a disposable copy at $h=0.2$, reverse the second weight from $-1$ to
$+1$ in `adder_1` for LC and `derivative` for RC. The LC copy satisfies
$dx/ds=y$, $dy/ds=x$. Its modes have multipliers $G(H)$ and $G(-H)$.
At step 2 the wrong $x$ is about 1.0200667, against 0.9800667, with
increasing energy. The RC copy uses $1/r$ and publishes about 1.2214022 V
at step 2 against 0.8187311 V, with positive capacitor power. The correct
oracles must reject both perturbations at step 2. A one-step reference
shift also fails the initial-state check at the refinement rates.

## Physical validity

The claims concern isolated linear LC and passive RC with the specified
initial state and fixed source. The diagrams encode ideal components and
constant parameters. Applying the predictions to a bench circuit needs
measured component values, initial conditions, source impedance, coil
losses, capacitor leakage and loading included where they matter. A
measured comparison also needs calibrated voltage and current probes,
matched polarity and a time origin aligned to release or switching.
SF06 checks the numerical realization. SF07 records any independent
physical evidence and its uncertainty.
