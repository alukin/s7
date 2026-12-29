import {docs} from './config';

// Each article leads to a runnable lab or a reproducible research record.
export const articles = [
  {
    id:'stable-but-wrong',lab:'FN06',
    title:'Why a stable simulation can be wrong',
    description:'A decaying voltage should stay positive. Compare four update rules and see how a stable integrator can invent alternating signs.',
    body:`Start with 1 V on a capacitor and let it discharge through a resistor. Choose an RC time constant of one second. The exact voltage after three seconds is exp(−3) V, about 49.8 mV. What would you conclude if the simulated voltage were −200 mV?

## Check the sign before judging the curve

At a three-second step, each rule multiplies the previous value by a different factor. A factor with magnitude below one makes the sequence decay. Its sign tells you something equally important.

| Rule | Factor | First two updates in volts |
|---|---:|---:|
| Forward Euler | −2 | −2, 4 |
| Backward Euler | 0.25 | 0.25, 0.0625 |
| Trapezoidal | −0.2 | −0.2, 0.04 |
| Exact decay | exp(−3) | 0.049787, 0.002479 |

The trapezoidal sequence converges to zero while crossing zero on every update. Backward Euler keeps the sign but leaves about five times too much voltage after one step.

## What to change

In FN06, inspect the stable traces separately from the growing forward Euler trace. Reduce the step and compare the methods at a common physical time. Record sign, amplitude and absolute error. A test that checks only whether the output stays bounded would miss two distinct failures.`
  },
  {
    id:'gauss-legendre-vs-rk4',lab:'FN05',
    title:'Euler, Gauss–Legendre and RK4 on a pulse response',
    description:'Compare numerical integration methods against an analytical RC response and separate the effect of a misplaced input edge from integration error.',
    body:`An input pulse has two discontinuities. A comparison between solvers only makes sense if all of them see those edges at the same times. The S7 step-response test uses a unit pulse from 0.25 to 1.25 seconds and observes the capacitor through 2 seconds. The RC time constant is 1 second.

## Compare at every publication

While the input is high, the exact voltage is 1 − exp(−(t − 0.25)) V. At the falling edge it reaches 1 − exp(−1) V. From there it decays exponentially. A final-value check alone could hide a large error earlier in the run.

| Method at 1,024 Hz | Maximum absolute RC error, F64 | F128 |
|---|---:|---:|
| Two-stage Gauss–Legendre | 6.421e−16 V | 4.647e−16 V |
| Independent classical RK4 | 3.418e−15 V | 2.790e−15 V |

On the F128 grid, doubling the rate gave first-order convergence for Euler and fourth-order convergence for both Gauss and RK4. Equal step rates do not imply equal computing cost. Gauss must solve implicit stage equations.

## Move one edge

In the separate 128 Hz test, an edge halfway between samples was snapped forward by 3.90625 ms. That shift contributed 3.899 mV of error. Measured against the shifted input, F128 Gauss contributed only 1.903e−12 V. Before increasing precision, check which waveform entered the solver.

[Inspect the step-response measurements and reproduction commands](${docs}s7l2/docs/NUMERICAL_VALIDATION_MATRIX.md#step-response-precision).`
  },
  {
    id:'binary128-precision',lab:'FN08',
    title:'When does binary128 improve simulation accuracy?',
    description:'Use a harmonic oscillator rate sweep to distinguish truncation error from the rounding floor in F64 and F128 arithmetic.',
    body:`A smaller step usually reduces discretization error. It also means more arithmetic operations per simulated second. A harmonic oscillator makes the trade-off visible because the reference trajectory is known throughout the run.

## Look for the minimum

In the December 2026 precision rerun, the lowest observed F64 Gauss trajectory error was 2.829138 × 10⁻¹⁵ at 2,048 Hz. At 262,144 Hz the F128 run reached 1.176435 × 10⁻²⁴. Its last three rate doublings still showed fourth-order convergence.

Those figures come from different rates. Dividing them would mix the effect of changing the step with the effect of changing arithmetic. To isolate precision, compare both widths at matching rates and use the same reference and error norm.

## A practical decision rule

Start in F64. Hold the duration and initial state fixed. Double the sampling rate and plot maximum trajectory error. In a fourth-order region, halving the step should reduce error by about sixteen. If the curve flattens, repeat the same points in F128. Check solver tolerances, parameter precision and the reference calculation before attributing the change to rounding.

[Reproduce the width experiment](${docs}s7l2/docs/NUMERICAL_VALIDATION_MATRIX.md#release-precision-rerun). The introductory energy lab below gives a complementary way to inspect oscillator drift.`
  },
  {
    id:'rlc-resonance',lab:'SP07',
    title:'Why does the RLC voltage peak move?',
    description:'Sweep resistance and capacitance in a series RLC model, then compare the natural frequency with a measured Bode peak.',
    body:`For a series RLC circuit with output across the capacitor, the undamped natural frequency is 1/(2π√(LC)). Resistance is absent from that formula. Yet changing resistance can move the maximum of the voltage response all the way to DC.

## Hold capacitance fixed

Open [the RLC diagram](${docs}s7l2/examples/frequency_response/rlc.s7diagram) from Example Diagrams and run its saved sweep. Use **3D response** with **Final value**. For L = 1 H and C = 1 mF, the natural frequency is about 5.03 Hz. Compare the three resistance values at this capacitance.

| R | Q = √(L/C)/R | Predicted peak |
|---|---:|---:|
| 10 Ω | 3.16 | 4.91 Hz |
| 20 Ω | 1.58 | 4.50 Hz |
| 40 Ω | 0.79 | 2.25 Hz |

Compare **f0_Hz** and **f_peak_Hz**. The latter follows f₀√(1 − 1/(2Q²)) above Q = 1/√2. At or below that threshold the largest gain occurs at DC.

## Measure instead of calculating

The component surfaces show analytical predictions. To measure the sampled model, set the same components, run a single impulse experiment and inspect **Frequency response**. The separate [stepped-sine example](${docs}s7l2/examples/frequency_response/README.md#stepped-sine-bode-plot) measures gain and phase at twelve discrete frequencies. Its largest sampled point need not fall exactly on the true peak.`
  },
  {
    id:'sampling-and-aliasing',lab:'SP03',
    title:'How three tones produce the same samples',
    description:'Sample 10, 54 and 74 Hz sinusoids at 64 Hz and predict which aliases remain when you double the rate.',
    body:`Suppose your spectrum shows a clean line at 10 Hz. Can you infer the frequency of the original analog source? At 64 samples per second, adding 64 Hz to a tone adds exactly one turn of phase between samples. A 74 Hz tone therefore produces the same samples as a 10 Hz tone with the same initial phase.

## The reflected tone needs a phase change

A 54 Hz sinusoid advances by one turn minus the phase advance of a 10 Hz sinusoid. Give it phase π − φ while the other two start at φ. At each sample the identity sin(π − θ) = sin(θ) makes the values coincide.

## Break the ambiguity

Run SP03 with the preset 64, 128 and 256 Hz sweep. In **Time traces** choose **scope/difference** and inspect the first quarter second. At 128 Hz, 74 Hz still folds onto 54 Hz. At 256 Hz all three fall below Nyquist.

The 64 Hz recording alone cannot tell you which of these inputs was present. An analog filter before sampling can exclude the higher tones. A digital filter applied to those identical samples has no evidence to distinguish them.`
  },
  {
    id:'am-receiver',lab:'SDR08',
    title:'Build an AM receiver and lose the message with one setting',
    description:'Use a recorded I/Q signal to compare magnitude and coherent AM detection while changing the receiver phase.',
    body:`A spectrum can show a carrier and both sidebands even while a coherent receiver produces almost no output. The missing information is the angle between the local oscillator and the received carrier.

## Predict the amplitude

SDR08 uses a 750 Hz message and a carrier shifted to +6 kHz. The recorded input contains 768 I/Q pairs at 48 kHz. With the receiver aligned, the magnitude detector and the in-phase detector recover the same envelope after the short filter transient.

A phase mismatch θ projects the envelope onto the receiver axis with a factor cos(θ). At 60° the amplitude halves. At 90° the coherent output should approach zero.

## Try it without a radio

With the s7radio plugin available, open the receiver in SDR08 and use the supplied carrier.wav. Inspect **Detected envelopes**. Change the receiver oscillator phase to 1.0471975512 radians and repeat, then try π/2. The magnitude detector still sees the envelope because a rotation preserves vector length. The coherent trace falls to the quantization floor at quadrature.

For a second check, regenerate the recording with the lab modulator and repeat the test on the generated file.`
  },
  {
    id:'pid-gain-sweep',lab:'CT05',
    title:'Tune a PID controller with a two-parameter sweep',
    description:'Compare nine gain combinations after a load disturbance, then test whether actuator saturation changes the design decision.',
    body:`Before tuning, decide which part of the response matters. Minimizing a startup transient and rejecting a later disturbance are different objectives. A single error score over the entire record can obscure that distinction.

## Measure load rejection

1. Open [first-order-pid.s7diagram](${docs}s7l2/examples/sweeps/first-order-pid.s7diagram) in the sweeps examples. Use **Run Sweep** with the saved grid.
2. In **3D response**, set X to controller:kp and Y to controller:ki. The proportional gains are 0.6, 1.2 and 1.8. The integral gains are 1, 2 and 3.
3. Choose **output**, **RMSE** and **reference**. Restrict the interval to 6.001–12 s to score the response after the load change.
4. Inspect the time traces of the lowest-error cell and its neighbors. Record overshoot as well as error.

## Challenge the candidate

A minimum on a nine-point grid only identifies the best tested pair for that interval. In CT05, compare two PI controllers when the command exceeds the actuator limit. Watch their integral states after the reference becomes feasible again. A controller can have a small tracking error on an unconstrained plant and still recover slowly from saturation.`
  },
  {
    id:'sample-rate-and-time',lab:'CT03',
    title:'What changes when you change the sample rate?',
    description:'Keep elapsed time fixed while changing the sample count, then see why a coarse forward Euler step can turn decay into growth.',
    body:`A 1 Hz source should still complete two cycles in two seconds when you change the sample rate. What changes first is the number of observations.

## Check the time axis

Open [the oscillator rate sweep](${docs}s7l2/examples/sweeps/oscillator-rate.s7diagram) and set the duration to 2 seconds. The 10, 20 and 40 Hz runs produce 20, 40 and 80 samples per amplitude. Overlay the traces using elapsed model time. Comparing sample 10 across runs would compare three different instants.

## Now change the dynamics

For a first-order decay with time constant τ, forward Euler multiplies the state by 1 − h/τ on every update. When h exceeds τ the sign alternates. When h exceeds 2τ the magnitude grows. The physical decay itself remains positive.

Run CT03 and compare its simulated decay against the exact response at common times. Check the sign of the samples before calculating a final error. Then repeat with a smaller interval. You have separated two effects of a rate change, the spacing of observations and the approximation used to advance state.`
  },
  {
    id:'guitar-pedalboard',lab:'AU12',
    title:'Measure a guitar pedalboard one effect at a time',
    description:'Use a synthetic plucked string and impulse markers to isolate drive, tone and echo in a 48 kHz audio processing chain.',
    body:`Listening tells you whether you like a sound. An impulse tells you where a delay entered the chain. AU12 combines a synthetic plucked string with signed markers and lets you compare dry and processed channels in the same recording.

## Establish a bypass reference

Run the 100 ms profile. Set **Master mix** to zero in a copy and compare both channels. They should match sample for sample. Restore the mix, enable one effect at a time and locate the positive impulse at sample 768.

| Stage | What to look for |
|---|---|
| Drive | Threefold gain with clipping at half scale. The peak is immediate. |
| Tone | Three weights of ¼, ½ and ¼ move the peak one sample later. |
| Echo | A quarter-strength repeat appears 480 samples later. |

At 48 kHz the tone stage moves the peak by about 20.83 µs. The echo adds 10 ms. With all three active, look for the repeat peak at offset 481. These offsets come from signal processing alone. Measuring a physical pedalboard also requires a loopback measurement through the audio interface.`
  },
  {
    id:'causal-feedback',lab:'FN09',
    title:'Why feedback needs explicit memory in S7',
    description:'Compare two causal recurrences with the same steady state and use the first output sample to identify a delayed input.',
    body:`Consider the recurrence y[n] = u[n] + 0.5 y[n−1]. With a 1 V input and zero stored state, the first four outputs are 1, 1.5, 1.75 and 1.875 V. The delay gives the adder a known value before the new sum exists.

## Change only the input path

Keep the feedback delay and add a zero-initialized delay to the input. The output becomes 0, 1, 1.5 and 1.75 V. Both loops settle at 2 V. A steady-state measurement would miss the difference entirely.

## Remove the feedback delay on paper

Writing y[n] = u[n] + 0.5 y[n] gives an algebraic equation with solution y[n] = 2u[n]. That is a valid memoryless gain. It has lost the transient of the original system. S7 rejects a direct cyclic dependency between ordinary blocks because neither block has an input available to start evaluation.

In FN09, compare the first four samples and locate the block that supplies the previous value in each loop. When moving a model across nodes, apply the [same causality check](/s7/distributed/) at each network boundary.`
  },
  {
    id:'avk-6',lab:'SP07',
    title:'The АВК-6 and the art of programming with wires',
    description:'Follow two patch cords across a Kyiv-built analog computer and see how the same feedback loop models a swinging weight and a series RLC circuit in S7.',
    body:`How do you take the friction out of a mechanical system? On the АВК-6, you can reach across the panel and pull out a wire.

Engineers were already [connecting analog and digital computers](https://www.computerhistory.org/revolution/analog-computers/3/158) to simulate guidance systems in the 1950s. By 1962, you could buy an [EAI TR-48](https://www.computerhistory.org/revolution/analog-computers/3/152/430) for your workbench. Engineers used machines like it to design satellites and model chemical reactors.

Two decades later, students were still programming with wires. The АВК-6 (AVK-6) went into production in **1983** at the Kvant experimental plant in Moscow. The Kyiv Radio Plant began making it in quantity in **1985**. In **1986**, the Moscow Engineering Physics Institute [equipped its control theory lab with АВК-6 computers](https://habr.com/ru/companies/timeweb/articles/1052834/).

![A red АВК-6 with patch leads across two rows of computing modules and a small oscilloscope at the left](https://rw6ase.narod.ru/index1/cifra/komp/awk6_0.jpg)

*The АВК-6 with a program on its front panel. [Photograph from the RW6ASE collection](https://rw6ase.narod.ru/index1/cifra/komp/awk6.html).*

Here, voltages stand for physical quantities such as displacement and velocity. Which voltage means what is up to you.

The АВК-6 put a signal generator, a set of computing modules and an oscilloscope on a single chassis just 66 cm wide. You could set up an experiment and see the answer without bringing another instrument to the bench.

## Where does the machine keep the velocity?

Imagine a weight hanging from a spring. Pull it down a little and let go. At that instant its velocity is zero, yet the spring is already accelerating it upwards. Later the weight passes through equilibrium. Now the spring contributes no restoring force, yet the weight keeps moving.

Somewhere, our computer has to remember how fast the weight is moving.

![Unpatched АВК-6 showing the computing blocks and their controls](https://rw6ase.narod.ru/index1/cifra/komp/awk6_2.jpg)

*With the leads removed you can read the block diagrams printed around the sockets. [RW6ASE collection](https://rw6ase.narod.ru/index1/cifra/komp/awk6_2.jpg).*

On the bench we give that job to an integrator. In a conventional op-amp integrator, the input voltage drives a current through a resistor. That current changes the charge on a capacitor. When the input falls to zero, the capacitor still holds its charge, at least until leakage catches up with us. That charge is the machine’s memory of the motion.

## Two integrators and two return wires

Measure displacement **y** from equilibrium and call velocity **v**. Choose the voltage scales and account for the signs of the amplifiers. For a unit mass the patch then reads like this.

1. Start at the summer. Its output is acceleration, **u − av − by**, where **u** is the applied force per unit mass.
2. Integrate acceleration to get **v**. Integrate **v** to get **y**.
3. Feed **y** back through gain **b** to a subtracting input. That wire gives us the spring.
4. Feed **v** back through gain **a** to the other subtracting input. There is our friction.

Turn down **a** and the weight swings longer. Disconnect that path altogether, set **u** to zero and the ideal model will swing forever. On a real bench you have just devised a rather sensitive test of your amplifiers and capacitors.

## Put velocity on the vertical axis

Connect **y** to the horizontal input of the scope and **v** to the vertical one. The spot now sweeps horizontally fastest near equilibrium and turns back at the extremes of displacement. With light damping, each turn fits inside the last.

![Green phase trajectory on the built-in oscilloscope beside the patch leads](https://habrastorage.org/r/w1560/getpro/habr/upload_files/ab2/e64/7f3/ab2e647f36c4a4dcbafdc8d011e4bc9f.png)

*The [experiment photographed on Habr](https://habr.com/ru/companies/timeweb/articles/1052834/) used a square-wave drive. The author reports that the spiral grew outwards. A still photograph alone cannot tell us which way the spot travelled.*

That last detail matters. If the loops grow, first disconnect the drive and repeat the experiment from a known displacement. Check the polarity of the velocity feedback. Reverse that one connection and the force helps the weight along on every pass.

## Move the experiment into S7

Draw the same summer, two gains and two integrators in S7 Studio. Start with **y = 1**, **v = 0**, **b = 1** and no drive. Try **a = 0.2**, then **0**, then **−0.2**. Plot velocity against displacement. You should see an inward spiral, a circle and an outward spiral respectively in the continuous model.

The middle case is the interesting one. If your digital circle slowly turns into a spiral, halve the integration step and try again. For example, with simultaneous forward Euler updates of length **h**, the next point is **(y + hv, v − hy)**. Square both coordinates and add them. The squared radius grows by a factor of **1 + h²** every step. We have built a perfectly good amplifier by accident.

S7 lets us inspect which value each block sees. In this Euler example both integrators publish their stored values before either commits its next state. The summer can therefore compute acceleration from a consistent pair of values. The graph tells us what depends on what, while the integration rule tells us how the state changes.

## Where did the spring go?

Leave the two integrators connected. Give the knobs new settings and change the labels on the wires. The same machine can now tell us what happens when we connect a battery to a resistor, an inductor and a capacitor in series.

![Series RLC model. The summer subtracts Ri and capacitor voltage from the source. Two scaled integrators give current and capacitor voltage.](/s7/feedback.svg?v=rlc1)

Start at the left of the [front-page diagram](/s7/#feedback). The source supplies voltage **u**. Take away the resistor drop **Ri** (blue) and the capacitor voltage **Vcap** (red). What remains must be the voltage across the inductor.

- **L di/dt = u − Ri − Vcap**. The first integrator turns inductor voltage into current.
- **C dVcap/dt = i**. The second turns current into capacitor voltage.

![Stylized analog computer with the same RLC signal paths on the panel. Blue returns the resistor drop and red returns capacitor voltage.](/s7/avk6.webp?v=rlc1)

*Follow the two colored wires back to the minus signs. The small circuits inside the boxes show one way to implement the integrators. The actual АВК-6 panel appears in the photographs above.*

Each op-amp integrator uses an input resistor and a feedback capacitor. Its output slope is the negative of the input voltage divided by their RC product. The little −1 stage restores the sign. With suitable voltage and time scales, one such pair represents an inductor and the other a capacitor. The blue gain **R** sets the resistance of the circuit we are studying, independently of the resistors used to build the computer.

The mechanical analogy becomes exact if we call the charge **q**. Current is its velocity, **dq/dt**. Since the capacitor voltage is **q/C**, the whole loop reads

**L q″ + R q′ + q/C = u.**

There is our spring. Its stiffness is **1/C**. Inductance plays the part of mass, and resistance gives us friction. Set the blue gain to zero and we have pulled out precisely the wire we started with.

## Try it in S7

Open **SP07** in S7 Studio. Keep L and C fixed and vary R. For a separate step-response experiment, start with zero current and an uncharged capacitor, then apply 1 V. The current cannot jump, so the capacitor voltage starts with zero slope. The current initially rises at **1 V/L**. Those two observations are a quick check on the order of the integrators.

For **L = 10 mH** and **C = 1 µF**, the critical resistance **2√(L/C)** is **200 Ω**. Try **40 Ω** for a ringing response, **200 Ω** for critical damping and **400 Ω** for a slower approach to 1 V. Then compare the frequency sweeps in [Why does the RLC voltage peak move?](/s7/articles/rlc-resonance/).

The [Kyiv Radio Plant advertisement](https://rw6ase.narod.ru/index1/cifra/komp/awk6_1.jpg) gives the dimensions and specifications. The [АВК-6 restoration article](https://habr.com/ru/companies/timeweb/articles/1052834/) includes developer Vladimir Fedorov’s account of production and the original two-integrator exercise.`
  }
];
