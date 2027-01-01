**1 January 2027 · Research note**

Connect a 4 kHz sine generator to an ADC clocked at 8 kHz. Adjust the phase until the converter samples every zero crossing. An oscilloscope on the input shows a volt of peak amplitude. The computer receives a long sequence of zeros.

Now shift the generator phase by half a cycle. The computer still receives zeros. Disconnect the generator and ground the input. In the ideal experiment even a perfect ADC cannot tell the three records apart.

![Opposite sinusoids and a grounded input give identical zero samples at intervals h.](/s7/sampling-null.svg)

What could we promise an engineer who needs to reproduce the voltage with **at most 0.1% relative RMS error**? We will start at the output connector, work backwards to a sampling rate and return to those zeros. They will tell us whether a more sophisticated reconstruction algorithm can improve the guarantee.

[Download the five-page paper (PDF)](/s7/S7-sampling.pdf) · [Run the S7 Python example](https://github.com/alukin/s7/blob/main/s7py/examples/causal_sampling.py)

## 1. Give the capacitor a job

Take a DAC that holds each command until the next clock edge. Connect it to an ideal integrator. A constant command now produces a ramp. With the gain and polarity included in our calibration, the command specifies the slope in volts per second.

Write $h=1/f_s$ and $x_k=x(kh)$. Initialize the integrator to $x_0$. Once the second sample arrives, we know exactly which slope will carry the output from the first voltage to the second in one clock period.

$$
u_k=\frac{x_{k+1}-x_k}{h},\qquad
\hat x(kh+s)=x_k+s u_k,\quad 0\le s\le h.
$$

The capacitor finishes each segment at the starting voltage for the next one. This is linear interpolation implemented as a causal first-order hold. We pay one sampling period of delay plus processing latency. All comparisons below compensate that delay.

A ramp of any representable slope passes through this circuit exactly. A shallow bend between two equal samples can disappear completely. This is why the derivative **variation** matters.

## 2. Keep the observer independent

In the [first foundation article](/s7/scientific-foundation/from-natural-numbers-to-dynamical-systems/) we asked which measurement would reveal a faulty simulation. Here an endpoint check is useless. Our reconstruction passes through every sample by construction.

Take a delayed copy of the input, subtract the reconstructed output, square the residual and average it over $T=Kh$, a whole number of periods. A multiplier and an averaging integrator can also measure the inner products separately. With $e=x-\hat x$ and RMS values including DC,

$$
\begin{aligned}
\langle a,b\rangle_T &= \frac1T\int_0^T a(t)b(t)\,dt,\\
\sigma_e^2 &= \sigma_x^2+\sigma_{\hat x}^2
 -2\langle x,\hat x\rangle_T .
\end{aligned}
$$

The cross-product alone misses the two power terms. Squaring the difference directly also avoids subtracting nearly equal large readings. The observer sends nothing back to the decoder. We can remove it after the bench test.

### A scale-independent test

For a nonzero reference, divide the error RMS by the reference RMS. We also report peak error relative to the largest absolute voltage in the record.

$$
\begin{aligned}
r_2 &= \sigma_e/\sigma_x,\qquad Q=-20\log_{10}(r_2)\ \mathrm{dB},\\
r_\infty &= \|e\|_\infty/\|x\|_\infty.
\end{aligned}
$$

The 0.1% RMS target means $r_2\le 10^{-3}$ or at least 60 dB of reconstruction quality. Neither ratio divides by an instantaneous value, so zero crossings are harmless. For silence use an absolute noise floor. Include DC in both measurements and use the same time window throughout.

## 3. What can move between samples?

Suppose the source is absolutely continuous with $|x'|\le M_1$ almost everywhere. The DAC command is the average derivative over a period. If the two samples are equal, a signal can climb at $M_1$ for half the interval and return at the same speed. The resulting triangular error has height $M_1h/2$ and RMS value $M_1h/\sqrt{12}$.

The paper proves that unequal endpoints cannot make the worst case larger. A comparator reversing an integrator can produce just such a corner. For a smooth source we can often say more.

Inside each segment the reconstructed slope is constant. In local time the error therefore satisfies

$$
e''(s)=x''(s),\qquad e(0)=e(h)=0.
$$

If $x'$ is absolutely continuous and $|x''|\le M_2$, comparison with the two parabolas $\pm M_2s(h-s)/2$ bounds the entire excursion. Squaring that envelope and averaging gives the second row below.

| Available source constraint | Relative RMS ceiling | Relative peak ceiling |
| --- | --- | --- |
| Peak slope $M_1$ | $M_1h/(\sqrt{12}\,\sigma_x)$ | $M_1h/(2A)$ |
| Peak second derivative $M_2$ | $M_2h^2/(\sqrt{120}\,\sigma_x)$ | $M_2h^2/(8A)$ |
| RMS second derivative $B$ | $Bh^2/(\pi^2\sigma_x)$ | — |

Here $A=\|x\|_\infty$. For a guarantee before acquisition, use independently established positive lower bounds on the denominators or bounds on the normalized derivatives. The dash marks a peak estimate we do not use here.

Each row stands on its own. Doubling the rate halves the first ceiling and quarters the other two. A jump in slope invalidates the smoothness assumption behind the last two rows, even if the second derivative appears to be zero everywhere between switches.

## 4. A sharp bound from a quadratic measurement

Assume $x'$ is absolutely continuous and $\sigma_{x''}\le B$. For position, $B$ bounds RMS acceleration. For a voltage it has units of V/s². A source model can supply it. For instance, a freely oscillating ideal LC circuit obeys $v''=-v/(LC)$, so $B=\sigma_v/(LC)$ suffices when the RMS voltage is known independently.

Let the norm below denote the unnormalized square-integral norm on one interval. The [endpoint form of Wirtinger's inequality](https://www.math.purdue.edu/~eremenko/dvi/sing1.pdf#page=14) bounds the norm of the error by $h/\pi$ times the norm of its derivative. Integrating by parts removes the boundary term because both endpoint errors vanish.

$$
\begin{aligned}
\|e\|_2^2 &\le (h/\pi)^2\|e'\|_2^2\\
 &= -(h/\pi)^2\int_0^h e(s)x''(s)\,ds\\
 &\le (h/\pi)^2\|e\|_2\,\|x''\|_2 .
\end{aligned}
$$

Cancel the common factor when it is nonzero, square and sum over intervals. Divide the two squared integrals by the record length and take square roots. For nonzero $x$ we get

$$
\begin{aligned}
\sigma_e &\le \frac{h^2}{\pi^2}\sigma_{x''},\\
r_2 &\le 4(f_2/f_s)^2,\qquad
f_2=\frac1{2\pi}\sqrt{\frac{\sigma_{x''}}{\sigma_x}}.
\end{aligned}
$$

For a pure sine, $f_2$ equals the tone frequency. For a general waveform it measures the RMS second derivative relative to signal strength, with no assumption of a spectral cutoff. If $f_2\le F$ is known, a sufficient sampling rate for $r_2\le\rho$ is

$$
\boxed{f_s\ge 2F/\sqrt{\rho}}.
$$

### Could a better decoder use fewer samples?

Return to the opening experiment. Choose the amplitude so that the sine wave uses the entire second-derivative budget.

$$
g(t)=\frac{\sqrt{2}Bh^2}{\pi^2}\sin(\pi t/h).
$$

Both $g$ and $-g$ have RMS second derivative $B$. Every decoder looking only at the uniform samples must return the same waveform $r$ for both. Its two squared errors obey

$$
\frac{\sigma_{g-r}^2+\sigma_{-g-r}^2}{2}
=\sigma_g^2+\sigma_r^2.
$$

At least one RMS error reaches $\sigma_g=Bh^2/\pi^2$. Our integrator meets that very bound for the whole class. **Even a decoder allowed to read the entire record cannot lower the worst-case error on this grid.**

This minimax statement concerns **absolute RMS error** and assumes exact samples, an ideal unrestricted circuit and only the stated smoothness and RMS constraint. Extra knowledge of the source can exclude the two worst cases. A particular waveform can be much easier to reconstruct.

### Why the relative guarantee needs a scale

For $B>0$ the same pair $g,-g$ forces at least 100% relative RMS error on one member. A decoder that always returns zero achieves exactly 100% on every nonzero input. Thus the unrestricted class with only $\sigma_{x''}\le B$ has a worst-case relative optimum of 100% at any fixed grid spacing. The hidden sine simply gets weaker as the grid gets finer. To promise 60 dB we need more information, such as a bound on $f_2$.

## 5. Try it with the S7 integrator

Use a 1 V peak, 1 kHz sine for one complete cycle. Its RMS voltage is $1/\sqrt2$ V. A 60 dB target allows about 0.707 mV RMS error. With $F=1$ kHz the sufficient rate is 63.246 kHz rounded upward. We use 64 kHz so the record contains an integer number of sampling intervals.

From the S7 repository root run

```sh
cd s7py
PYTHONPATH=. python3 examples/causal_sampling.py
```

The [example](https://github.com/alukin/s7/blob/main/s7py/examples/causal_sampling.py) drives the actual **s7py EulerIntegrator** with a held slope for 1,024 fine steps per ADC interval. Forward Euler integrates a constant slope exactly in real arithmetic. Only the observer reads the reference sine between knots. The fine grid approximates its continuous mean square.

| ADC rate | S7 relative RMS | Analytic relative RMS | Relative ceiling | Quality |
| --- | ---: | ---: | ---: | ---: |
| 8 kHz | 5.55565% | 5.55565% | 6.25000% | 25.105 dB |
| 16 kHz | 1.40303% | 1.40303% | 1.56250% | 37.059 dB |
| 32 kHz | 0.35164% | 0.35164% | 0.390625% | 49.078 dB |
| 64 kHz | 0.08797% | 0.08797% | 0.09765625% | 61.114 dB |

For an independent check, integrate the squared sine, the squared chord and their product over the cycle. With phase increment $a=2\pi\cdot1000/f_s$, the relative mean square for these rates is

$$
r_2^2=1+\frac{2+\cos a}{3}
-2\left(\frac{\sin(a/2)}{a/2}\right)^2.
$$

The script checks the underlying RMS values to $10^{-10}$ V, allowing for numerical integration and floating-point cancellation. It then repeats the opening experiment. The 4 kHz sine sampled at 8 kHz gives **100% relative RMS error (0 dB)** even though the errors at the sampling instants are essentially zero. These are numerical results from the Python element, with no physical converters in the experiment.

## 6. Where Shannon fits

[Shannon's sampling theorem](https://doi.org/10.1109/JRPROC.1949.232969) gives exact recovery for an appropriate band-limited class from a full sequence of samples. Sampling strictly above twice the highest frequency avoids our boundary example. The ideal sinc kernel extends indefinitely in both directions. The circuit here uses two adjacent samples and accepts a quantified error.

There is a substantial literature connecting these questions. [Michael Unser's review](https://bigwww.epfl.ch/publications/unser0001/) treats sampling in spaces generated by shifted functions, including splines, and discusses approximation of non-band-limited inputs. Our straight segments form a linear spline. [Micchelli, Rivlin and Winograd](https://research.ibm.com/publications/the-optimal-recovery-of-smooth-functions) study the limits of recovering smooth functions from finitely many values under a uniform error criterion. Here the observer measures RMS error. We use established interpolation and optimal recovery ideas to specify a circuit and a reproducible S7 test. We make no claim of priority for the inequalities.

## 7. What survives on the bench?

ADC voltage rounding and DAC slope rounding behave differently. If the ADC step is $\Delta_x$, interpolation of rounded endpoints adds at most $\Delta_x/2$ to the pointwise error. A persistent DAC slope error charges the capacitor throughout the run. With nearest-level rounding, slope step $\Delta_u$, no clipping and initialization at the first rounded sample, a conservative RMS budget is

$$
r_{2,\rm total}\le\frac{1}{\sigma_x}\left(E(h)+\frac{\Delta_x}{2}+\frac{T\Delta_u}{2\sqrt3}\right),
$$

where $E(h)$ is an ideal absolute RMS ceiling in volts. The last term comes from the RMS of a ramp of slope $\Delta_u/2$. It disappears if every commanded slope is exactly representable. Leakage, clock errors and acquisition noise require separate allowances. Dynamic range and SNR alone cannot supply $B$.

Can the computer warn us that sampling is inadequate after we disconnect the observer? A second difference larger in magnitude than $M_2h^2$ contradicts an assumed peak second-derivative bound for exact samples. That flags an inconsistency. It cannot identify the cause. In our opening experiment every second difference is zero.

The next question is which independent facts about the source would let a digital receiver certify a useful error tolerance from the samples it already has.

[Continue to From Natural Numbers to Continuous Signals](/s7/scientific-foundation/from-natural-numbers-to-continuous-signals/) to see how a rational enclosure can certify a relative error target without knowing the exact reference RMS in advance.
