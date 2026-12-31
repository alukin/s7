**Causality is the starting point of S7.** When we draw a diagram, we decide which information each element needs to produce an effect. From those relationships S7 can work out what must happen first. How much physical time a step represents is a separate question.

Follow the wires around the [RLC diagram on the front page](/s7/#feedback). The current charges the capacitor. The voltage on the capacitor helps determine how the current changes. Follow the arrows far enough and you arrive back where you started.

**If the current depends on the voltage and the voltage depends on the current, where does the computation start?**

![The two integrators in the series RLC model publish current and capacitor voltage. Both signals feed back to the summing point.](/s7/feedback.svg)

Start with the energy already in the circuit. The inductor can carry a current and the capacitor can hold a charge. Even before we connect a source, we can specify the current and the capacitor voltage. Zero is a perfectly good value for either.

On the [АВК-6 analog computer](/s7/articles/avk-6/), we would set the initial conditions of two integrators and connect the computing elements with patch cords. In S7 we set the initial conditions and draw the connections. What does the computer learn from our drawing?

## What the arrows tell us

Look at the block marked **R**. Give it a current and it can immediately tell us the voltage drop across the resistor. The summing point needs that result. It subtracts the resistor and capacitor voltages from the applied voltage to find the voltage across the inductor.

Now look at the first integrator. The voltage across the inductor tells us how fast the current is changing. To know the current itself, we also need to know where it started and what has happened since. The integrator remembers that history in a single number.

The distinction matters. The resistor uses the current available now. The voltage we calculate using that current helps determine the current we will have next. **An effect of one computation becomes a cause in the next.** That is how we can follow a closed loop without ever asking for a future value.

## Which calculation comes first?

Take the current at the output of the first integrator. Two branches use it. One computes the voltage drop across the resistor, the other computes the rate at which the capacitor voltage changes.

Which branch should go first? Either can. Both already have the current, and neither needs the other’s answer. The summing point, however, must wait for the resistor voltage before it can calculate the voltage across the inductor.

Mathematicians call this a **partial order**. If one calculation needs the result of another, directly or through a chain of dependencies, their order is fixed. Independent calculations can run in either order or concurrently. Even when a single processor executes them one after the other, running first does not make one the cause of the other.

## What if the wire leaves the computer?

Put the capacitor integrator on a second computer. Suddenly a wire carrying current crosses a network, and another carries the capacitor voltage back. Which computer has to speak first?

Either one can. Each already knows something the other needs. The two messages can even cross in flight.

This is what S7 means by *heterogeneous distributed causal computing*. Different machines can execute different parts of one diagram. The connections and the behavior of each element tell S7 which results depend on which others. Where a calculation runs determines how those results get there.

A step advances the computation. In a circuit model we also specify how much physical time that step represents. A slow network can make us wait longer to see the trace. Changing the capacitance changes the trace itself.

## From simulation to a physical prototype

Suppose you have designed a voltage regulator and tested its controller against a simulated circuit. When you build the prototype, why write the controller a second time?

**Our goal for S7 0.4.0 is to generate code from diagrams.** We’re still exploring which parts of a diagram to compile and how the compiler should work.

One possible application is microcontroller firmware. Imagine using the controller you tested in S7 to regulate the physical circuit. The microcontroller would read the output voltage through its analog-to-digital converter and adjust the duty cycle of its PWM timer. You could then compare the prototype’s response to a sudden change in load with the response you saw in the simulation.

## Follow the circuit

- **[How S7 executes a diagram on one computer](/s7/distributed/local-execution/)** — Walk through the first two steps and see why every valid execution order gives the same result.
- **[How S7 executes a diagram across computers](/s7/distributed/distributed-execution/)** — Follow the two messages, see what happens when one arrives late and find out how S7 detects a loop in which nobody can send first.
