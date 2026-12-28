# Parameter modulation in Studio

These diagrams wire one element's output into a parameter input or into the
arithmetic that implements a variable coefficient. The model keeps its state
as the controlling signal changes.

Open a diagram, click **Run**, and double-click **modulation_scope**. The run
lengths below are saved in the diagrams. All five run at 1 kHz.

| Diagram | Run | What to look for |
| --- | ---: | --- |
| [PID gain schedule](pid-gain-schedule.s7diagram) | 7 s | The proportional gain Kp steps from 0.5 to 1.5 at 2 s and the controller command jumps. The integral gain Ki steps from 0.15 to 0.55 at 4 s and changes how quickly the command builds. The plant output stays continuous. |
| [RC time constant](rc-time-constant.s7diagram) | 5 s | The time constant falls from 2 s to 0.5 s at 2 s. The voltage is about 0.63 V at the transition, and its slope rises by a factor of four as it continues charging toward 1 V. |
| [Oscillator frequency control](vco-frequency-control.s7diagram) | 4 s | A triangle drives the oscillator's frequency between 2 and 6 Hz. Sine cycles bunch together near 1 s and 3 s as the frequency peaks. The oscillator carries its phase across every change. |
| [PWM duty control](pwm-duty-control.s7diagram) | 3 s | The duty command jumps from 25% to 75% at 1.25 s. The PWM latches the new value at the next carrier boundary, at 1.5 s. Compare the high intervals of 0.125 s and 0.375 s. |
| [Speed-dependent damping](speed-dependent-damping.s7diagram) | 10 s | The oscillator's own velocity controls its damping. The coefficient is greatest when the mass moves fastest and approaches 0.15 s⁻¹ near turning points. The position oscillations decay. |

## Try it

- In the PID example, right-click a schedule source and choose **Properties**
  to change its **Final value** or **Start time**. The wire into the controller
  carries the new schedule during the run.
- In the RC example, change the **Final value** of the time constant source to
  another positive value. Compare voltage and voltage slope around the switch.
- In the PWM example, change **Start time** to 1.6 s. The pulse width now
  changes at the 2 s carrier boundary.

The [live gain ramp](../sweeps/live-gain-ramp.s7diagram) is a smaller example
of a signal-driven coefficient. The [parameter sweep gallery](../sweeps/README.md)
shows how to compare separate runs with different fixed settings. You can
combine the two workflows by sweeping a modulation source's settings.

Regenerate this gallery from the repository with
`python3 tools/generate_modulation_examples.py`.
