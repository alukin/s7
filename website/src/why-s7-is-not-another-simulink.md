*Oleksiy Lukin, S7 developer*

If you draw the same digital regulator in S7 and Simulink and get different results, please let me know. Given the same arithmetic, initial conditions, sampling and update rules, I would start by looking for a bug.

And it would probably be a bug in Simulink. :)

So why have I spent so much time building S7?

I wanted a research instrument that would let me take a dynamical system apart all the way down to counting, comparison and memory, then put it back together. Somewhere along the way I have to introduce an approximation, decide what a second means, or specify what information one part of the system can obtain from another. I want to know exactly where I did that and what difference it made.

My starting principle is **causality first**. Before I ask how fast the system runs, I ask what has to happen before what. I should be able to explain how the very first output comes into existence. Then I should be able to do it again.

## One line of Pascal

I wrote the first version of S7 in the early 1990s, when I was a young doctoral student in the Department of Industrial Electronics at what is now [Chernihiv Polytechnic National University](https://stu.cn.ua/en/). My supervisor was [Professor Oleksandr Ivanovich Denysov](https://esu.com.ua/article-21664). My research topic was “Control by the model.”

At the time, [Docent Sergey Michilovich Sirenko](https://inel.stu.cn.ua/index.php/pro-kafedru/sotrudniki/na-kafedri-pratsyuvali) headed our department. He was studying nonlinear pulse-width modulation (PWM) regulators. He used Laplace transforms to derive long analytical expressions. Students wrote BASIC programs to tabulate the solutions. Those programs ran for hours.

It took me a few minutes to put the same model together in S7. The trajectory took seconds to compute. Our results were very close.

That was hardly a controlled benchmark. The students were running BASIC and I was using Turbo Pascal. What struck me was how much work we had done to get back to a description a computer could execute. I already knew how to describe the comparator.

```pascal
if error > carrier then output := 1 else output := 0;
```

A comparator can make life quite difficult for someone trying to find an analytical solution for the whole circuit. For the computer, multiplying two signals may cost more than comparing them. Why should the operations I find convenient when solving equations on paper determine the way I build a model on a computer?

## Causality first

Look at that line of Pascal again. Where did the value of `error` come from?

The controller measured the output voltage. But the output voltage depends on the switch, and I am about to use the error to decide whether to turn that very switch on. Have I just written a circular argument?

Let us stop the [S7 buck converter](/s7/distributed/local-execution/) at the beginning of a switching period. For this experiment we use forward Euler. The capacitor already has a voltage and the inductor already carries a current. On the first step I supply those values as initial conditions. On subsequent steps I get them from the preceding calculation.

1. The controller reads the available voltage, compares it with the reference and computes a duty command.
2. The PWM generator latches that command. The comparator can use it **in this same step** to decide which voltage to apply to the inductor.
3. The circuit uses the switch position and the present current and voltage to calculate the next current and voltage. Those new values become visible on the next step.

Now I can point to the cause of every value on every wire. The feedback loop closes because the voltage I used to make the decision was already available before I made it.

There is a small experiment you can do with just the PWM generator. Start a period at 40 percent duty. Halfway through, when the switch is already off, raise the command to 60 percent. Does the switch turn on again?

With the comparator wired directly to the command, it does. With the period latch in our example, it stays off. The new command has to wait for the next period. Both designs are causal. They differ in which information reaches the comparator and when. A scope will show you the difference as an extra pulse.

**The wires tell us where a value comes from. The Element tells us when it becomes available. Together they determine the order of computation.** S7 derives a schedule from those dependencies. Two independent calculations can run in either order. A whole chain of dependent calculations can carry the same sample index. We have established an order of causes and effects without assigning a single microsecond to a step.

The [S7 formal model](https://github.com/alukin/s7/blob/main/doc/S7_Formal_Model.md) makes a useful distinction here. An accumulator remembers its previous sum, yet it needs the current input to publish the new sum. A unit delay can publish its stored value before its current input arrives. Both have state. Only the second can break a circular dependency on current values.

Simulink engineers will recognize this as the distinction between direct feedthrough and causal memory. Now remove the memory from the loop altogether.

## What does the return wire mean?

Take a summator. Feed half its output back to its negative input. Apply one volt to its positive input.

$$
y=1-\frac12 y.
$$

The answer is two thirds of a volt. Simulink can accept this diagram as an [algebraic loop](https://www.mathworks.com/help/simulink/ug/algebraic-loops.html) and invoke a numerical solver to find a consistent value.

Draw those same connections between ordinary gain and summation Elements in S7 and the diagram fails validation. The summator needs the current output of the gain. The gain needs the current output of the summator. Which one can publish a value first?

The relationship itself is causal. I need no future input to divide the present input by 1.5. What is missing from the original wiring is a way to obtain the first value. This is the extra question S7 asks of a diagram.

I can replace the loop with a single gain of $2/3$. I can also put memory in the return path. Starting from zero, I then observe

$$
1,\quad 0.5,\quad 0.75,\quad 0.625,\quad 0.6875,\ldots
$$

Or I can do precisely those iterations *inside* an Element and publish one result when the error is small enough.

Here is the interesting part. Connect a comparator with a threshold of 0.7 V to the output. With memory in the return path it fires twice during startup. With the reduced expression it never fires. With internal iterations the answer depends on how accurately I solve the equation, but the comparator never sees the intermediate values.

**Which of those iterations belong to the regulator, and which belong to the engineer calculating its behaviour?**

The algebraic equation alone cannot tell me. In S7 I have to make that decision when I construct the process. A Simulink user can make it explicit too. The difference is what each system accepts when I leave it unspecified.

## What do we take for granted?

Suppose I draw an integrator and write $1/s$ inside it. An engineer reading the diagram knows what I mean. A programmer implementing it still has a few questions.

In a continuous-time Simulink model, I can specify that the derivative of the output equals the input. That statement defines the [Integrator](https://www.mathworks.com/help/simulink/slref/integrator.html) before I have chosen a numerical method. Different solvers can run the same model.

In S7 I can begin with a register, an adder and a multiplier. I publish the contents of the register, add a scaled input to the stored value and make the result visible on the next step. I can execute that construction before I have said a word about calculus. **Now I owe the reader an explanation of why, and how accurately, this machine represents an integrator.**

That reversal is the point of the comparison. Here is what I start with in each case.

| Question | Simulink | S7 |
|---|---|---|
| What does the diagram specify? | Blocks can specify continuous equations, discrete updates or a mixture of both. | Connected Elements specify how to produce observable values and advance state. |
| What determines execution order? | Simulink sorts blocks by their dependencies and can call a solver for supported circular dependencies. | The current values an Element needs must be available when it runs. Independent Elements may run in either order. |
| What advances the model? | The [simulation loop](https://www.mathworks.com/help/simulink/ug/simulating-dynamic-systems.html) advances simulation time and schedules block activations. | A computational step advances the process. A time scale enters when a model or device needs one. |
| What gives an integrator its meaning? | A continuous block specifies a derivative. A discrete block can specify an update rule. | The update rule defines the machine. Its interpretation as an approximation to an integral needs justification. |
| What closes a feedback loop? | Memory can break a circular dependency. A solver can also handle certain algebraic loops. | The graph must admit a causal order. An implicit calculation needs a defined procedure within an Element or a coupled group. |
| What can I reuse? | A subsystem groups blocks behind an interface. | We study when a whole construction can serve as a new Element while preserving what its neighbours can observe. |

Choose a [discrete integrator](https://www.mathworks.com/help/simulink/slref/discretetimeintegrator.html) in Simulink and the two descriptions can coincide. That is why I expect the same samples in the opening example. The difference becomes interesting when we ask which assumptions we can do without.

## How little do we need to start with?

My design rule for S7 internals is the old engineering KISS principle. I also like to apply it to the mathematics. Every time I introduce a primitive concept, I ask whether I can construct it from something I already have.

An analog computer gave me a starting point. William McC. Siebert’s *Circuits, Signals, and Systems* gave me a language for drawing the connections. An integrator was a perfectly natural block to put on the panel. But why should integration be a primitive operation in the foundations of S7?

Give me addition, multiplication and memory, and I can build a forward Euler integrator. Give me two such integrators and feedback, and I can build an oscillator. Now I can use the oscillator as a signal source in another experiment, or count its cycles and use it as a clock.

There are **two recurrences** here. One advances the state of a machine I have already built. The other constructs a new Element from existing Elements and makes it available for the next construction.

Simulink has [hierarchical subsystems](https://www.mathworks.com/help/simulink/slref/subsystem.html). The research question goes much further than grouping blocks. How much mathematics can we develop this way while keeping the original set of assumptions small? And what must we prove about each construction so that somebody else can safely use its result in a feedback loop?

## What does it cost to say that a number exists?

For the mathematical foundations of S7 I start with natural numbers, arithmetic, comparison, memory and rules for composing finite constructions. I can take another step or allocate another register if resources permit. I have no need to assume that an infinite sequence of results already exists somewhere in memory.

Suppose you ask me for a real number to forty decimal places. I owe you a procedure that produces the digits or a sufficiently narrow interval, and a way to establish that the answer is accurate enough. If you ask for eighty places tomorrow, the same construction should tell me how to continue. The C++ runtime can use ordinary floating-point arithmetic. The research question is what we can justify from those simpler beginnings.

There is a catch. Even if I give you two such procedures for the very same number, you may be able to tell which one I connected to your circuit.

## A number with two output terminals

In [From Natural Numbers to Dynamical Systems](/s7/scientific-foundation/from-natural-numbers-to-dynamical-systems/) we start with natural-number registers. Here is a machine with two of them, both initially set to one.

$$
p_{n+1}=p_n+2q_n,\qquad q_{n+1}=p_n+q_n.
$$

Read both registers before updating either. We need only addition and memory. Interpret the two wires as a fraction $p/q$ and we get progressively better approximations to $\sqrt{2}$. Use the same registers to form $2q/p$ and we have a second approximation to the same number.

Can I substitute one for the other? My old comparator has an opinion on the subject.

| Step | $p/q$ | $2q/p$ | First greater? |
|---:|---:|---:|---:|
| 0 | 1/1 | 2/1 | 0 |
| 1 | 3/2 | 4/3 | 1 |
| 2 | 7/5 | 10/7 | 0 |
| 3 | 17/12 | 24/17 | 1 |

Each update reverses the sign of $p^2-2q^2$, initially $-1$. So the fractions differ by exactly $1/(pq)$ and exchange places at every step. We can make the difference arbitrarily small by allowing the registers to grow. The comparator still produces a full-amplitude square wave.

Give each step a duration of one microsecond and the output levels zero and one volt. We now have a 500 kHz signal. An RC filter with a sufficiently long time constant gives us half a volt on average in steady state. Feed the same approximation to both inputs instead and the capacitor discharges to zero.

There is our half-volt penalty for assuming that convergence to the same number makes two signals interchangeable. Both descriptions of the number were good enough for a voltmeter. The comparator used the one bit on which they disagreed.

## How long is a step?

Notice when the microsecond entered the experiment. We already had a working machine and knew its period was two steps. We needed a time scale to connect it to an RC circuit specified in ohms and farads.

Now [put the inductor and capacitor of an RLC circuit on different computers](/s7/distributed/distributed-execution/). Let C++ calculate the current and Python calculate the voltage. With forward Euler, each computer already has a value to send before it receives the other one. If a packet arrives a millisecond late, must I add a millisecond of delay to my circuit?

For an offline run that waits for matching samples, no. The experiment takes longer to finish. Connect the same computation to a live ADC and DAC and the missed deadline may become part of the experiment. The difference matters to anyone building a regulator.

## I still want the analytical solution

I no longer have access to Sirenko’s formulas. For the [PWM buck converter in today’s S7](https://github.com/alukin/s7/tree/main/s7l2/examples/buck) we use other independent checks. At 50 percent duty with a 24 V supply, the mean switch voltage is 12 V. The inductor winding has 0.2 Ω resistance. In periodic steady state the ideal inductance drops zero volts on average, so an 8 Ω load gets 11.71 V. Change it to 4 Ω and we expect 11.43 V.

That calculation checks the mean. Our [trajectory test](https://github.com/alukin/s7/blob/main/s7l2/s7tests/control_examples_smoke.cpp) replays the actual switching sequence and load changes through an independent Runge–Kutta calculation. It checks how accurately I computed the circuit’s response even if I switched at the wrong instant. The switching rule needs a separate test. That is why I asked whether the switch comes back on halfway through a period.

Thirty years ago I wanted to know whether my diagram would reproduce the trajectory my colleague had calculated. Today I would also like to know which parts of that trajectory came from the circuit, which came from my method of calculation, and which a particular instrument could have measured.

That is why I built S7. When I get a surprising result, I want to be able to take apart the mathematics as readily as I can take apart the circuit.
