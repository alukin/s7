*Oleksiy Lukin, S7 developer*

I wrote the core of the current S7 by hand. By the time I started using AI to help me develop it, I had already been thinking about this computer for more than thirty years.

I wrote the [first version of S7](https://github.com/alukin/s7#project-origins) in Turbo Pascal 5.5. My classmate Serhii Kondratiuk added a graphical interface. The idea was simple enough to draw on a piece of paper. Connect a few computing elements as you would on an analog computer and let the diagram run.

Decades later, I found myself explaining to an AI assistant exactly what I meant by “let the diagram run.” That turned out to be a very useful exercise.

## From the graphical interface to the specification

I started with GitHub Copilot. It helped me implement the graphical interface for the current S7, plugins and other parts of the system. Later I switched to OpenAI Codex and Anthropic’s Claude for much of the development work.

A good deal of the planning took place in long conversations with ChatGPT. I would describe what I wanted to build, we would explore possible implementations, and somewhere in the discussion a question would come up that I thought I had answered years ago.

Take two integrators in a feedback loop. The first one has just calculated a new value. Should the second one see it?

For an engineer looking at the whole diagram, the answer might seem obvious. For a programmer writing a loop over an array of elements, the easiest thing to do is to store the new value immediately. Now the answer may depend on which element happens to come first in the array.

That is why **we worked on the specification first and the code second**. We had to say which values an element could read, what it could change and when another element could observe the change. Once we had written that down, we could ask the same question of the C++ implementation, the Python implementation and the tests.

You can follow [two steps of that calculation](/s7/distributed/local-execution/) or read the [formal model](https://github.com/alukin/s7/blob/main/doc/S7_Formal_Model.md).

## One AI wrote the code. Another reviewed it.

I often asked one AI assistant to implement a change and another to review it. We went through many rounds of code review and refactoring. Sometimes the most useful outcome of a review was a better question to put to the specification.

Suppose a reviewer tells me that a feedback loop is safe because it contains an element with memory. I can draw a moving-average filter that remembers several samples and still needs the current input to calculate its current output. Put that filter in a loop. Who supplies the first value?

A small counterexample like this gives us something concrete to work with. We can check the wording, inspect the scheduler and turn the example into a test. I can also take it back to the assistant that wrote the code and ask it to explain what will happen.

There is an obvious limitation to my arrangement. Two AI assistants can agree because both accepted the same mistaken assumption from me.

## Our seemingly endless discussions about mathematics

I asked ChatGPT and the coding assistants to find and read books, scientific papers and lecture notes. Often we needed a particular definition, a few pages of a derivation or an example we could reproduce. We kept [reading records and references](/s7/scientific-foundation/references/) so we could return to the original argument and check its assumptions.

William McC. Siebert’s *Circuits, Signals, and Systems* had inspired S7 long before I had an AI assistant. Now I could discuss a diagram from the book, compare it with the treatment of operators by Sanjoy Mahajan and Dennis Freeman, and then ask how the same reasoning would apply if a wire crossed a network. That took us to Leslie Lamport’s work on the ordering of events and to the literature on dataflow and scheduling.

And then there were our seemingly endless discussions about the mathematical foundations of S7. What do we actually need to describe a computation? Can we begin with counting, memory and causal order? At what point do we need to introduce physical time?

One distinction matters every time I work on S7. I can say that one operation needs the result of another before I know how many seconds either operation takes. But if I want to predict the voltage on a capacitor, I need to know what physical interval my integration step represents. Those are two different questions, and it took us a surprising amount of discussion to keep them separate.

Some of that work became [From Natural Numbers to Dynamical Systems](/s7/scientific-foundation/from-natural-numbers-to-dynamical-systems/). I still have plenty of questions.

## How do we know the answer is right?

For an oscillator, I can ask whether the program correctly executes the update rule we specified. I can also ask whether the resulting oscillation agrees with the physical model. An implementation can pass the first test and gradually lose phase in the second.

Where an analytical solution was available, we evaluated it independently. For the nonlinear pendulum, for example, we could check the angle against a [solution expressed in elliptic functions](https://github.com/alukin/s7/blob/main/s7_numeric_correctness/ANALYTIC_REFERENCES.md). We also compared S7 with independently implemented numerical methods, including classical fourth-order Runge–Kutta and implicit Gauss integration.

One counterexample fits on a single line. Integrate the polynomial **5u⁴ − 14u⁶** from −½ to ½. The exact answer is **1/32**. In our one-step test, classical RK4 got it exactly right. Two-stage Gauss gave **23/864**.

Change the polynomial to **u⁴** and Gauss comes closer. So much for a universal claim that one method is more accurate. The [comparison report](https://github.com/alukin/s7/blob/main/s7_numeric_correctness/rk4_comparison/README.md) also asks how long each method takes to reach a given accuracy. That is a question I care about when I have to run the model.

## Thank you

When I wrote the first S7 in Turbo Pascal, I could hardly have imagined that one day I would spend an evening arguing with a computer about what it means for a computation to be causal, then ask it to help me design an experiment to settle part of the argument.

**I am deeply grateful to the scientists and engineers who made modern AI possible.** My thanks go to the researchers whose work laid the foundations, to the people who built and trained the models, and to the engineers who made them available through ChatGPT, GitHub Copilot, Codex and Claude.

You have given me a way to pursue questions I have carried around for more than thirty years. For that, I thank you.
