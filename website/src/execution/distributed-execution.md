Move the capacitor integrator in the [RLC diagram](/s7/#feedback) to a second computer. Leave the source, resistor, summator and inductor integrator on the first. Keep the same initial conditions and the same forward Euler updates as in the [local experiment](/s7/distributed/local-execution/).

Two wires cross the boundary. Node A sends current to Node B. Node B sends capacitor voltage to Node A.

Each computer needs an answer from the other. Why can either of them start?

## Follow the messages

Consider step 1, just after the first update. Node A has a current of 1 mA. Node B has a capacitor voltage of 0 V. Both values are ready to send.

| Node A owns the inductor | Node B owns the capacitor |
|---|---|
| Send 1 mA to B. | Send 0 V to A. |
| Use the local current to calculate the 10 mV resistor drop. | Once 1 mA arrives, calculate the next capacitor voltage of 0.1 mV. |
| Once 0 V arrives and the resistor drop is ready, calculate 0.99 V across the inductor and the next current of 1.99 mA. | Keep the new voltage for the next step. |

The rows describe dependencies. The machines can reach a row at different times.

Suppose the message carrying 0 V takes the long way around the network. B may already have calculated 0.1 mV while A is still waiting. Which voltage belongs in A’s sum?

**Zero volts.** That is the value B published for step 1. Substituting the more recently calculated 0.1 mV would change the circuit calculation. A needs the value belonging to this step, however quickly B works.

## How a wire becomes a stream

For each crossing, put a `NetSink` on the sending node and a `NetSource` on the receiving node. Give the pair a common `stream_id`. Use a different ID for the return path.

| Signal | Node A | Node B |
|---|---|---|
| Current | Integrator output → NetSink | NetSource → capacitor integrator |
| Capacitor voltage | NetSource → negative input of summator | Integrator output → NetSink |

The names describe the local diagram. A sink takes a signal out of it. A source brings a signal into it.

Before deployment, S7 combines the local dependencies with a rule for each stream. The send precedes the corresponding receive, and the receive precedes any calculation that consumes the value. Ready sends get priority. S7 derives a common order and gives each node the part it must execute. Each node checks its local order, and S7 checks for circular waits across the nodes.

The computers can now follow their own schedules. They need no synchronized wall clocks to establish that a particular value must be sent before it can be used.

## What makes S7 heterogeneous?

**C++ is the reference implementation of S7.** The experimental Python runtime, [s7py](https://github.com/alukin/s7/blob/main/s7py/README.md), follows the C++ implementation and currently supports a subset of its elements and data types.

Let’s keep the C++ runtime on A and run `s7py` on B. What does A have to know about Python?

Nothing. A sends a current and expects a voltage in return. B can calculate that voltage in Python because S7 specifies both **how nodes communicate** and **what the elements compute**.

Three parts of the specification work together.

- The [control protocol](https://github.com/alukin/s7/blob/main/doc/S7_Control_Protocol_MVP.md) lets Studio discover a node, learn what it supports and deploy its part of the diagram. A headless runtime can do its job without a graphical interface.
- The [wire protocol](https://github.com/alukin/s7/blob/main/doc/S7_Network_Wire_Protocol_v1.md) defines how nodes exchange signal values. The two programs can represent a number differently in memory as long as they agree on the bytes they exchange.
- The [element specification](https://github.com/alukin/s7/blob/main/s7py/s7core/spec.py) describes ports, types and parameters. The [execution model](https://github.com/alukin/s7/blob/main/doc/S7_Formal_Model.md) defines when an element may use an input and when its output becomes visible.

That last point is easy to overlook. Suppose B decodes the current correctly, computes the next capacitor voltage and immediately sends it back as the voltage for the present step. Every byte in the message could be valid. We would still be applying a different update rule.

A headless runtime can be written in any language that can implement these contracts. It only needs to support the elements and data types assigned to it. For our capacitor branch, B needs to receive the current, scale it by 1/C, integrate it and send the published voltage back. The Python runtime supports those operations with 64-bit floating-point signals. It also checks the causal schedule produced by the C++ planner before it starts execution.

## Why Python?

**`s7py` is the experimental version of S7 we’re developing for researchers.** We’re still working to make it easier to use and its source code easier to understand. Our goal is for you to be able to follow how an existing element works, write your own and test it in a diagram you already trust.

Many researchers already use Python to develop algorithms and analyze experimental data. With `s7py` they can also run part of an S7 diagram. The [damped oscillator diagram](https://github.com/alukin/s7/blob/main/s7py/examples/damped_oscillator.s7diagram), for example, runs entirely on a Python node. Its two Euler integrators remember velocity and position.

**Python also gives developers and researchers a workbench for experimenting with new S7 elements.** Once you have verified a workflow, you can keep its signal sources, reference elements and measuring instruments in place while you try a new algorithm.

Suppose you have designed a filter. How much noise does it remove, and how much does it delay a sudden change in the signal?

Look at the two filters in [smoothing.py](https://github.com/alukin/s7/blob/main/s7py/examples/elements/smoothing.py). The [example diagram](https://github.com/alukin/s7/blob/main/s7py/examples/smoothing.json) feeds the same step signal to both. Implement your filter as a third Python element and connect it to the same source. Compare all three outputs to see how quickly each filter follows the step. Then replay the same noisy recording through all three and measure the residual noise.

In a distributed experiment, the source and reference filter can keep running in C++ while you revise the Python element. You can repeat the comparison without rebuilding the C++ runtime. The verified workflow gives you a baseline against which to test each revision.

The two example filters also illustrate a scheduling decision. Both remember earlier samples. The moving average includes the sample arriving now, while the exponential smoother publishes a value it already has. When you specify your own element, ask whether it can produce an output before the next input arrives. That determines whether it can supply the first value in a feedback loop.

## Where we want to take S7

Imagine testing a new radio signal processing algorithm against a familiar reference. A remote software-defined radio (SDR) supplies the samples. A C++ node processes them and sends the same signal to two branches. One runs a reference algorithm in C++ and the other runs an experimental algorithm in Python.

![Proposed SDR experiment. A C++ node conditions I/Q samples and sends each block to both a C++ reference algorithm and a Python experiment. Their results are compared by block.](/s7/sdr-experiment.svg)

*Design sketch for a future experiment. We have yet to validate this complete workflow in S7.*

The two branches could finish at different times. The comparison would need the results for the same input block, whichever arrived first. That is the same ordering question we met in the RLC circuit.

## Why the split preserves the calculation

Imagine comparing the local and distributed diagrams at the beginning of a step. The stored values agree. Assume the same inputs, parameters, deterministic arithmetic and update rules, and successful delivery of each corresponding value without alteration.

Every wire we cut now delivers to its consumer exactly what the local wire supplied. Each calculation therefore receives the same arguments, and each integrator computes the same next state. After both nodes successfully complete the step, the states agree again.

That is the reason to expect the same trace under these assumptions. Machines with different floating-point behavior can still produce different numerical results. A schedule alone cannot establish bit-for-bit agreement.

## A loop that cannot start

Replace the two integrators with ordinary gains and connect them in a ring. A must receive B’s value before it can multiply and send. B must receive A’s value before it can multiply and send.

Which message could we put on the network first?

Neither. Even a network with zero latency would have nothing to carry. S7 rejects this cycle before deployment. If the system really uses a previous sample, place a delay with an explicit initial value on the feedback path. Adding that delay is a modeling decision because it changes the system.

## Check your own diagram

Run the planner offline with a saved diagram.

```sh
s7ctl check diagram.s7diagram --write planned.json
```

Inspect the per-node orders in `causal_schedule`. Find the two sends and their matching receives. For each send, ask which values had to exist before it could run.

The scheduling contract described here covers static, single-rate diagrams. A valid order cannot guarantee a physical deadline. If a node controls real hardware, a late command can have physical consequences even when the calculation is correct. A local rollback also cannot recall a message already sent.

[Read the distributed scheduling contract](https://github.com/alukin/s7/blob/main/s7l2/docs/DISTRIBUTED_CAUSAL_SCHEDULE.md) · [Local execution](/s7/distributed/local-execution/) · [Overview](/s7/distributed/)
