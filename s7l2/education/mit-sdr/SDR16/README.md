# SDR16 · Carrier acquisition and BPSK phase ambiguity

Recover the carrier of a finite BPSK recording with an unknown frequency offset. The receiver estimates frequency in hertz and residual phase in radians. The reference bits are available to the verifier for scoring. The tracking graph sees only the received I/Q samples.

1. Copy this lab to a writable directory, start Studio there and run [the receiver](recover.s7diagram) with its saved 16 ms profile. The 48 ksample/s stereo PCM recording carries 96 antipodal symbols, eight samples each. Its carrier starts at 0.45 radians and turns at +180 Hz. I is on the left and Q on the right.
2. Open **Carrier tracking**. The frequency estimate converges to +180 Hz and the phase error approaches zero. Inspect **corrected.wav** for the derotated I/Q samples. **loop.wav** stores the frequency estimate in whole hertz on the left and the residual phase in units of 0.0001 radian on the right.
3. Edit **Additional offset** from 0 to +2320 Hz. Save a copy, reopen it and rerun the same recording. The total input offset is now +2500 Hz. The estimate fails to settle at the injected frequency, and the phase error repeatedly traverses the detector interval. In this 16 ms run the verifier counts 77 crossings between adjacent BPSK phase branches.
4. Restore the additional offset to zero. Set the **Tracking oscillator** initial phase to π radians and rerun. The loop can estimate the carrier frequency correctly while reversing the signs of the recovered symbols. A known pilot symbol can determine which polarity to apply to subsequent decisions.

**Loop timing.** Each sample is multiplied by a unit phasor from the tracking oscillator. The detector wraps the corrected signal phase to [−π/2, π/2), removing the BPSK sign. For detector error e in radians, the frequency estimate accumulates 12e Hz per sample. The proportional term adds 600e Hz. The summed correction is negated and passed through an explicit one-sample delay. At each tick the oscillator emits at its current phase and uses the delayed command to advance the phase for the next tick. These gains correspond to the saved 48 ksample/s rate.

**Acquisition and phase slips.** The verifier removes the known transmitted sign from each corrected PCM pair and unwraps its phase. A change in the nearest multiple of π counts as a half-cycle slip. A constant π ambiguity can therefore give zero slips and inverted bits. Residual frequency is the unwrapped phase change over the final 63 sample intervals, converted to hertz. The tested acquisition outcomes apply to the specified gains, initial phases, amplitude and observation time.

```sh
python3 check_carrier.py /path/to/s7runtime
```

The [independent verifier](check_carrier.py) reconstructs the fixture using seed 1600, compares every output sample with a complex oscillator recurrence and checks both successful acquisition and failure. It also exercises negative offset, a mid-record frequency change and a phase-inverted input. In the ambiguity case it uses the first known sign of the final 64 samples as a pilot and verifies the remaining signs.

This original S7 exercise relates carrier synchronization to MIT 6.973, Spring 2006, lectures 17–19 and the complex modulation model to MIT 6.450, Fall 2006, chapter 6. The diagram, fixture and verifier are provided by Oleksiy Lukin and S7 contributors under GPL-3.0-or-later. The guide uses CC-BY-4.0. [MIT 6.973 lecture index](https://ocw.mit.edu/courses/6-973-communication-system-design-spring-2006/pages/lecture-notes/) · [MIT 6.450 lecture notes](https://ocw.mit.edu/courses/6-450-principles-of-digital-communications-i-fall-2006/pages/lecture-notes/).
