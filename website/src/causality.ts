import {docs} from './config';
import type {Page} from './pages-data';

const oscillator = docs+'s7_numeric_correctness/hybrid/README.md';

export const causality: Page[] = [
  {
    slug:'causal-computation',
    title:'The voltmeter reads half a volt. What happens next?',
    kind:'article',
    description:'I’ll give you the circuit, the component values and the voltage on the capacitor. You can still have two perfectly good answers.',
    body:`Imagine we’re sitting at a workbench. There’s a capacitor on the bench and a switch that connects it through a resistor to either 1 V or ground. I’ve put a piece of tape over the switch. You get one reading.

The meter reads 0.5 V. Is the voltage going up or down?

“Take the tape off.”

Fair enough. With the switch at 1 V, the capacitor charges. With the switch at ground, it discharges. Now let’s give the switch a very simple job of its own.

## An oscillator with no clock

When the voltage reaches 0.75 V, switch to ground. When it falls to 0.25 V, switch back to 1 V. Anywhere in between, leave the switch alone.

There’s our oscillator. And we still can’t answer the question.

At half a volt the capacitor could be on its way up from the lower threshold or on its way down from the upper one. The words **“leave the switch alone”** smuggled a bit of memory into the circuit. We need the position of the switch as well as the voltage on the capacitor.

Try both positions below. Start at the same voltage each time and take one step. Then let the circuit run for a few seconds.

<!-- loop -->

## Who told it to oscillate?

Look at what each part knows. The switch knows the voltage and remembers which contact it last selected. The capacitor responds to the current through the resistor. Neither part knows the frequency. There’s no table of future voltages hidden in the diagram.

Yet you can put a scope across the capacitor and measure a period.

That’s the part of this little circuit that interests us. We gave each element a local rule, connected the elements and supplied an initial state. The repeating behavior came out of the connections. **Causal computation** is our name for building a model this way. At each step, every element works with information already available to it.

## A trick worth borrowing from the analog computer

On an [electronic analog computer](https://ub.fnwi.uva.nl/computermuseum/AnalogComputers.html), you could take a patch cord in your hand and change the problem the machine was solving. A voltage might stand for the speed of a motor, another for its position. Connect the speed signal to an integrator and its output gives you position, provided you set the initial position and the scales correctly.

S7 borrows that way of working. You draw the connections. The computer executes them. You can put a probe halfway around the loop, replace the switch, or change one connection and see what gives.

There’s an important difference. The capacitor on the bench keeps charging while we talk. The one on this page will happily wait for you to press **One step**.

That leaves us with a question we keep coming back to in S7. If the order of events follows from the connections and the stored state, where do seconds enter the picture?

[Take the tape off and follow the calculation →](/s7/causal-computation/engineering/)`,
    links:['study/unit-delay','study/causal-memory']
  },
  {
    slug:'causal-computation/engineering',
    parent:'causal-computation',
    title:'The comparator takes one line of code',
    kind:'article',
    description:'Put a comparator in a feedback loop and predicting the next switching instant can get interesting. The comparator itself is almost embarrassingly easy to compute.',
    body:`Here’s the entire ideal comparator, including a decision about equality.

~~~cpp
const double y = x >= threshold ? 1.0 : 0.0;
~~~

It has a discontinuity. It has no useful derivative at the threshold. Neither fact bothers the processor evaluating that line. Give it x and the threshold and it gives you y.

Now ask a different question. **At what instant will x next cross the threshold?** If y helps determine the future of x, we have most of the circuit to think about.

[The half-volt puzzle](/s7/causal-computation/) is a good example. Let’s wire it up the way we would on an analog computer.

## Start at the integrator output

Call the capacitor voltage x and the selected rail u. Subtract x from u, multiply by 1/RC and feed the result into an integrator. Its output is x, so we can bring a wire all the way back to the subtractor. Give the integrator its initial voltage and we already have something to put on that wire.

The remaining job is to select u. A single comparator won’t do because our switch has hysteresis. Let q be its previous position, either 0 or 1. Separating that one bit of memory leaves a small, ordinary function.

~~~cpp
double select_rail(double x, double q) {
    if (x >= 0.75) return 0.0;
    if (x <= 0.25) return 1.0;
    return q;
}
~~~

The same voltage can give two answers. The same **pair** (x, q) gives exactly one. We’ve taken the memory out of the decision and given it a name.

## What we mean by a trivial operator

Any computable, single-valued memoryless law can sit in a block of the form y = f(x). Its input can be a vector. A limiter clips a number. A mixer multiplies two signals. In the [nonlinear pendulum](${docs}s7l2/examples/pendulum/README.md), replacing the small-angle approximation θ with sin θ changes one operation. The two integrators still carry the angle and angular velocity.

“Trivial” describes the block’s job in the graph. A table lookup and a costly device model can have the same interface. For a history-dependent device, finding a sufficient state may be the hardest part of the research. Once we have that state s, even a device with memory can be described by two functions of the available values.

~~~text
output      = G(input, s)
next_state  = F(input, s)
~~~

Neither function needs to remember its last call. The state does that job.

## Run the loop by hand

Choose RC = 1 s and a sample rate of 8 Hz. One forward Euler update then moves the capacitor one eighth of the remaining distance toward the selected rail.

~~~text
u          = select_rail(x[n], q[n])
x[n+1]     = x[n] + (u − x[n]) / 8
q[n+1]     = u
~~~

At 0.5 V, the next voltage is either 0.5625 V or 0.4375 V. Now try starting exactly at 0.75 V with the switch previously high. Should the capacitor charge for one more step?

<!-- loop -->

## One wire, two different machines

With the direct connection, the switch selects ground immediately. With a one-sample delay in the **rail path**, the capacitor sees the old rail for one more interval. In both cases the switch makes the same decision.

| First update at 8 Hz | Direct | Delayed |
|---|---:|---:|
| Published voltage | 0.75 V | 0.75 V |
| New command | 0 V | 0 V |
| Applied rail | 0 V | 1 V |
| Next voltage | 0.65625 V | 0.78125 V |

If two programmers implement the same diagram and get these two answers merely because they visited the blocks in different orders, we have a bug. If an engineer deliberately inserted the delay, both answers are right for their respective diagrams.

S7 makes this distinction explicit. For an ordinary local step, the integrator publishes x[n]. Blocks that need current inputs run in dependency order. The integrator stages its replacement and publishes it on the next step. The relay remembers a bit, but its output also depends on the present voltage. The integrator is what breaks the same-step dependency around this loop.

This is also why we can’t fix an algebraic loop by casually dropping a delay into it. We just measured what that extra delay does. An implicit relation may need a separate solve.

## Put seconds back in

The factor 1/8 above is h/RC. The index n orders the updates. The choice h = 0.125 s connects one update to a physical interval. We could stop the computer for lunch between updates without changing a single simulated voltage.

For the ideal continuous circuit, charging from 0.25 to 0.75 V reduces the gap to the 1 V rail from 0.75 to 0.25 V. That takes RC ln 3. Discharge takes just as long. So we expect a period of **2 RC ln 3**, about 2.197 s here. Try increasing the sample rate. A sampled comparator can only act when it gets a sample, even if the capacitor calculation is exact.

## What happened in S7?

The [RC oscillator study](${oscillator}) uses the 0.25 V and 0.75 V thresholds above to test equality. For its symmetric timing experiment it uses **⅓ and ⅔ V**, so the ideal period there is 2 RC ln 2.

At 512 Hz, delayed trapezoid and delayed RK4 both applied the first edge 2.165 ms late in the symmetric F128 run. Waiting for a sample accounted for 0.212 ms. The explicit delay accounted for another 1.953 ms. Changing the integrator didn’t move that edge by a single sample.

That’s a useful result when you’re tempted to reach for more arithmetic precision. First check which wire you put the delay in.

[Read the execution rules](${docs}doc/S7_Formal_Model.md#evaluation-semantics) · [Reproduce the oscillator experiment](${oscillator}#reproduce)`,
    links:['study/causal-memory','numerical-accuracy','articles/causal-feedback']
  }
];
