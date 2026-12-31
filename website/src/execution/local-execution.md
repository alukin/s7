Connect a 1 V source to a series RLC circuit. The capacitor is discharged and the inductor carries no current. At the instant we close the switch, the entire volt appears across the inductor.

Now press **Step**. Should the capacitor integrator use the current we started with or the current the other integrator has just calculated?

![Series RLC diagram with current and capacitor voltage feedback](/s7/feedback.svg)

For this experiment choose forward Euler for both integrators, with one update per step. Use a 10 Ω resistor, a 10 mH inductor, a 100 µF capacitor and a model interval of 10 µs.

Open the [series RLC step diagram](https://github.com/alukin/s7/blob/main/s7l2/examples/linear/rlc_step_euler.s7diagram) in S7 Studio to follow the feedback paths. The bundled example integrates current to obtain charge and scales charge to obtain capacitor voltage. It uses different component values and a 1 ms interval, so the numbers below apply to our hand calculation.

## Two steps by hand

Forward Euler uses the slope at the beginning of the interval. With the labels from the diagram, our update is

$$
u_L[n] = u[n] - R i[n] - v_C[n]
$$

$$
i[n+1] = i[n] + \frac{\Delta t}{L}u_L[n]
$$

$$
v_C[n+1] = v_C[n] + \frac{\Delta t}{C}i[n].
$$

On the first step, 1 V across 10 mH gives a current slope of 100 A/s. Over 10 µs the calculated increase is 1 mA. The capacitor integrator reads the initial current of zero, so its calculated increase is zero.

On the second step, that 1 mA produces a 10 mV drop across the resistor. The inductor now sees 0.99 V. Meanwhile the capacitor integrator uses the same 1 mA to calculate a voltage increase of 0.1 mV.

| Step | Current at entry | Capacitor voltage at entry | Inductor voltage | Next current | Next capacitor voltage |
|---|---:|---:|---:|---:|---:|
| 0 | 0 mA | 0 mV | 1 V | 1 mA | 0 mV |
| 1 | 1 mA | 0 mV | 0.99 V | 1.99 mA | 0.1 mV |

Suppose the first integrator immediately overwrote its output. If it ran first, the capacitor would gain 0.1 mV on step 0. If it ran second, the capacitor would gain nothing. Moving a block in the execution order would silently change the numerical method.

## How S7 keeps the two currents separate

At the beginning of a step, each causal memory makes its current output available. In our example these outputs are the current and capacitor voltage in the two entry columns. They remain available throughout the step.

S7 evaluates the elements that need present inputs in dependency order. The resistor must produce its voltage drop before the summator can use it. The two integrators calculate their next states and keep them separate from the published values. When the step succeeds, S7 commits the new states. The last two columns become the entry columns for the next step.

This explains why a loop in the drawing can be executable. To plan one step, S7 asks which outputs must be calculated **during this step** before another element can run. The integrators already supply their published outputs. The remaining calculation leads from the resistor to the summator, with no path back.

An element can have internal state and still need its present input to produce its present output. Such an element leaves that dependency intact. Every feedback path needs a point where a value is already available, or the ordinary scheduler has no way to start that cycle.

## Why any valid order gives the same result

Consider a finite, validated diagram running at one rate. Fix the inputs, initial states, parameters and arithmetic rules. Assume deterministic elements that communicate through the declared connections and complete successfully.

First, there is an order in which to run the calculation. In a finite graph with no same-step cycle, at least one remaining operation has no unmet predecessor. Otherwise we could keep following predecessors forever, eventually revisiting one. Run a ready operation and repeat.

Now compare any two valid orders. Both start with the same external inputs and memory outputs. Every operation that depends only on these values receives identical arguments in both orders and therefore produces the same result. The same reasoning applies to the next layer of operations, and so on until we reach the inputs of the memories.

The next states therefore agree. Commit them and we have the same starting point again. The argument extends to every successful step for the same input sequence.

## What changes if the resistor is nonlinear?

Look back at the argument. Where did we use the fact that doubling the current doubles the voltage drop?

Nowhere.

Replace the **R** block with a nonlinear resistor whose voltage drop is

$$
u_R[n] = f(i[n]) = R i[n] + k i[n]^3.
$$

Choose $k = 10^6$ V/A³. At 1 mA the linear term contributes 10 mV and the cubic term adds 1 mV. The summator now sees an 11 mV drop, so the inductor sees 0.989 V. At the end of step 1 the current is 1.989 mA. The capacitor still reaches 0.1 mV because it used the same 1 mA at the beginning of the step.

We changed one block. The wires, the two integrators and the execution order all stayed the same.

**In S7 a nonlinearity is simply an operator.** Given the current, the block returns a voltage. It could evaluate a formula or look up a measured characteristic. A limiter can clip a signal and a comparator can switch its output abruptly. The same argument about execution order applies to all of them.

We can therefore simulate this nonlinear circuit directly, without linearizing it around an operating point or deriving a new representation of the whole system. If a device exhibits hysteresis, we also have to represent what it remembers. A comparator with hysteresis, for example, needs its previous switching state to decide what to do between the thresholds.

Try the same idea in the [nonlinear pendulum diagram](https://github.com/alukin/s7/blob/main/s7l2/examples/pendulum/nonlinear_pendulum_euler.s7diagram). Find the block labeled `sin(angle)`. That single operator lets us keep the full sine law even at large angles. The two integrators remember angular velocity and angle.

## What have we proved about the circuit?

We have proved that the execution order preserves the chosen update rule. Look again at the zero capacitor voltage after the first step. In the physical circuit, current starts rising as soon as we close the switch, and charge accumulates during that first interval. Forward Euler used the initial slope of the capacitor voltage, which was zero.

The scheduler can execute that approximation exactly as specified. To judge how well it represents the circuit, we need a [numerical accuracy test](/s7/numerical-accuracy/).

## Can we simulate a PWM voltage regulator?

A comparator takes the idea of a nonlinear operator to an extreme. Its input can vary continuously, yet its output has just two values. How can we use those two values to hold a power supply at 12 V?

Try the [synchronous buck converter examples in S7](https://github.com/alukin/s7/tree/main/s7l2/examples/buck). We keep the two integrators for inductor current and capacitor voltage. This time the load resistor sits across the capacitor. An ideal switch pair connects the input of the inductor branch to either 24 V or ground.

### Make a pulse

Start with the [fixed-duty buck converter](https://github.com/alukin/s7/blob/main/s7l2/examples/buck/buck_open_loop_load_step.s7diagram). The PWM generator repeats a rising ramp every millisecond. At the beginning of each period it stores the requested duty ratio. At every step a comparator asks whether the ramp is still below that stored value.

At 100 kHz we have 100 steps per 1 kHz switching period. With a duty ratio of 0.5 the ramp runs from 0.00 through 0.49 while the switch applies 24 V, then from 0.50 through 0.99 while it applies ground. The average switch voltage is 12 V. The inductor current and output voltage still show the effects of individual pulses.

The comparator needs no memory. The ramp generator keeps track of its position, and the duty latch remembers the command for the whole period. We can point to exactly where each piece of memory lives.

### Disturb the load

Half a second into the run, the load changes from 8 Ω to 4 Ω. At the same output voltage the load suddenly draws twice as much current. The inductor current cannot jump, so the capacitor supplies the difference and its voltage falls.

With fixed pulse width, the extra current increases the voltage drop across the inductor’s 0.2 Ω winding resistance. The mean output settles lower. Now open the [PID-regulated buck converter](https://github.com/alukin/s7/blob/main/s7l2/examples/buck/buck_pid_load_step.s7diagram). The controller compares the measured voltage with its 12 V reference and adjusts the duty command. At the next carrier boundary the PWM generator takes the new command. A wider pulse applies 24 V for longer, allowing the inductor current to rise and replenish the capacitor.

Follow that sequence in the traces. Run both examples for one second at 100 kHz. Zoom in around 0.5 s on the load, current, voltage and switching scopes. Which signal changes first? When does the first adjusted pulse appear?

### Where do the analog and digital parts meet?

Put a scope on the gate signal and another on the inductor current. At the falling edge the gate goes from one to zero. The switch voltage jumps from 24 V to ground. The inductor current keeps its value at the edge, but its slope changes. A digital decision has changed the evolution of an analog quantity.

Now trace the loop in the other direction. The capacitor voltage enters the controller. The controller calculates a duty ratio, the latch stores it at the start of a period, and the comparator turns it into a sequence of ones and zeros. The analog part of the model influences the next digital decision.

**An S7 diagram can combine analog and digital subsystems in the same feedback loop.** The integrators approximate continuous dynamics, the comparator evaluates a logical condition, and the latch holds a discrete decision between updates. Each element tells S7 what it needs now and what it remembers. The same causal ordering applies across the boundary.

### Look closely at a switching edge

Suppose the controller requests 50.5% duty. With 100 steps per period, the comparison is true for 51 steps. With 200 steps it is true for 101 steps, exactly 50.5%. Both executions follow the comparator rule correctly. Only the finer grid can place this particular edge where the controller requested it.

We can study switching ripple and feedback directly because the model includes the pulses themselves. The same execution rules cover the comparator, the controller and the electrical circuit.

For a continuously varying load, try the [PWM/PID/RLC diagram with a sinusoidal load](https://github.com/alukin/s7/blob/main/s7l2/examples/pwm_pid_rlc.s7diagram).

[Read the formal model](https://github.com/alukin/s7/blob/main/doc/S7_Formal_Model.md) · [Move the capacitor to another computer](/s7/distributed/distributed-execution/) · [Overview](/s7/distributed/)
