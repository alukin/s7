**1 January 2027 · Scientific Foundation · Article 3**

*A constructive approach to sampling and reconstruction*

[Download the five-page paper (PDF)](/s7/S7-continuous-signals.pdf) · [S7 Python example](https://github.com/alukin/s7/blob/main/s7py/examples/relative_error.py)

[Our first article](/s7/scientific-foundation/from-natural-numbers-to-dynamical-systems/) asked a machine with natural-number registers to approximate $\sqrt2$. [Our second](/s7/scientific-foundation/causal-sampling/) used a DAC and an integrator to reproduce a voltage from samples. Let us give the same machine both jobs. With time in seconds and voltage in volts, ask it to generate the one-second pulse

$$
x(t)=2\sqrt2\,t(1-t),\qquad 0\le t\le1 .\tag{1}
$$

At half a second the answer is $\sqrt2/2$. We already know how to approximate that number. The question is how to specify the accuracy of the *whole pulse* with a finite list of integers.

An earlier test required the voltage to stay within one millivolt of the reference. That might be an excellent result for a one-volt source and a poor one for a microphone. Let us instead give the observer a requirement that survives a common change of gain.

**Can we reproduce the pulse with an RMS error no greater than one thousandth of its own RMS voltage?** This is a 60 dB requirement. Our 33 samples at 11 bits pass the millivolt test and narrowly fail this one.

## 1. What the machine must deliver

For a concrete example, ask for $b$ binary places of $\sqrt2$. Search for the largest natural number $j$ satisfying $j^2\le 2\cdot 4^b$. The search terminates since $2^{b+1}$ is already too large. The answer is the pair of fractions

$$
 \frac{j}{2^b}\le\sqrt2<\frac{j+1}{2^b}.
$$

The same comparison will generate every sample of our pulse.

In the first article we began with the semiring $(\mathbf N,0,1,+,\times)$. Pairs of natural numbers represented signed differences. Positive denominators let us represent fractions and compare them by cross multiplication. A finite program supplied memory, tests and repetition. These operational assumptions matter. The semiring by itself specifies no algorithm.

For each positive integer $P$ our procedure returned rational endpoints $L_P,U_P$ enclosing the same number, with $U_P-L_P<1/P$. The user chose the accuracy before the run. The program had to finish and justify its answer.

We now change the object being enclosed. Instead of one pair of fractions we ask for two polygonal curves. Each consists of finitely many straight segments with rational endpoints. For a normalized continuous signal $x$ on $[0,1]$, require

$$
L_P(t)\le x(t)\le U_P(t),\qquad
 \max_{0\le t\le1}\bigl(U_P(t)-L_P(t)\bigr)<1/P .\tag{2}
$$

The enclosure controls every instant, even where the pulse crosses zero. The observer will use it to certify a relative error without ever dividing by an instantaneous voltage.

## 2. From a number to a waveform

**Proposition.** A continuous function on $[0,1]$ is computable in the standard sense of computable analysis precisely when one algorithm, given any positive integer $P$, produces rational polygonal enclosures satisfying (2).

This is an enclosure formulation of an established characterization by piecewise linear approximation [3,4]. We give the construction because each step has an immediate physical interpretation.

### How to check that the answers fit together

Suppose we receive two answers at different precisions, perhaps on different grids. The analogue of the consistency condition in [1] is

$$
L_P(t)\le U_Q(t)\quad\text{for every }P,Q\text{ and every }t .\tag{3}
$$

For any given pair, merge the two lists of vertices, including the interval endpoints. On each resulting segment $U_Q-L_P$ is affine. Its minimum occurs at an endpoint. Thus the test for this pair reduces to finitely many rational comparisons, even if the original grids had no interior vertices in common.

![Two polygonal enclosures compared at five points on a common grid.](/s7/enclosures.svg)

**Figure 1.** Two requests, two grids. The wider band has two segments and the narrower band has four. Testing the five marked times decides whether these two bands overlap everywhere.

If the width and consistency conditions hold for all requests, the intervals at each $t$ have a unique common point. Their midpoint functions converge uniformly to the resulting continuous signal. A finite batch of checks establishes consistency only for that batch. It cannot prove the program correct for every future request or identify a physical source.

### From enclosures to numerical values

Given access to arbitrarily accurate rational approximations of $t$ and a tolerance $\varepsilon>0$, choose $P$ with $1/P<\varepsilon$. The midpoint polygon differs from $x$ by less than $\varepsilon/2$. Its largest absolute slope $S$ is rational and computable from the vertices. Evaluate it at a rational time within $\varepsilon/[2(1+S)]$ of $t$ in the interval. The total error is below $\varepsilon$, even at a corner. This proves the evaluation direction without an exact test for equality of real numbers.

## 3. How many samples are enough?

For the converse we use a standard compact-interval result [3,4]. A computable function on $[0,1]$ admits both a uniform algorithm for approximating its values at dyadic arguments and a computable modulus of uniform continuity. A dyadic rational is an integer divided by a power of two. The modulus is a rule $\mu$ with

$$
|t-s|\le 2^{-\mu(n)}\quad\Longrightarrow\quad
 |x(t)-x(s)|\le 2^{-n}.\tag{4}
$$

The first algorithm tells us how to approximate a voltage. The second tells us how far apart to take readings. Neither requires us to store an infinite expansion.

### Construction on a binary grid

Given $P$, choose $n$ with $4\cdot2^{-n}<1/P$. Set $m=\mu(n)$, $h=2^{-m}$ and $t_k=kh$. Obtain dyadic values $b_k$ with $|b_k-x(t_k)|\le 2^{-n}$ for $0\le k\le 2^m$. Let $p$ join consecutive values. For $t=t_k+\lambda h$, $0\le\lambda\le1$,

$$
\begin{aligned}|x(t)-p(t)| &\le (1-\lambda)|x(t)-b_k|+\lambda|x(t)-b_{k+1}|\\
 &\le 2^{-n}+2^{-n}.\end{aligned}\tag{5}
$$

Each endpoint is at most one grid period away. The first allowance covers variation of the source and the second covers sample error. Taking $L_P=p-2^{1-n}$ and $U_P=p+2^{1-n}$ gives (2) and completes the proof.

All the ordinates have a common denominator $2^b$ after rescaling. Thus a single answer, including its precision request, can be encoded by

$$
(P,n,m,b,q_0,\ldots,q_{2^m}),\qquad b_k=2^{-b}q_k.\tag{6}
$$

The $q_k$ are signed integers. Encode their signs and magnitudes as natural numbers. The computation may require more memory at the next precision. Each individual answer is finite. The theorem permits any terminating algorithm in the usual computability model. Our elementary examples in [1] cover a smaller class.

### Turning an enclosure into relative accuracy

Write $\sigma_f=(T^{-1}\int_0^T f^2\,dt)^{1/2}$. For any polygon $p$ with $\|x-p\|_\infty\le d$, the triangle inequality gives $\sigma_x\ge\sigma_p-d$. Once $\sigma_p>d$,

$$
\frac{\sigma_{x-p}}{\sigma_x}\le\frac{d}{\sigma_p-d}.\tag{7}
$$

This stopping rule uses only the finite description. A segment of duration $h$ with endpoint values $u,v$ contributes $h(u^2+uv+v^2)/3$ to $\int p^2\,dt$. For a rational target $\rho>0$, test $(1+\rho)^2d^2\le\rho^2\sigma_p^2$ with $d>0$. All comparisons are rational.

For every nonzero continuous signal the test eventually succeeds as $d$ shrinks. For silence the ratio is undefined. Use an absolute noise floor instead. For an external source the ADC supplies the readings, and the bound still requires independent knowledge of measurement error and what the signal can do between readings.

## 4. What the independent observer measures

Initialize the integrator to $2^{-b}q_0$. When the next sample arrives, command the DAC to hold the signed slope $2^{m-b}(q_{k+1}-q_k)$ for one interval $2^{-m}$. The increment is $2^{-b}(q_{k+1}-q_k)$. Each segment ends exactly at the next programmed voltage. This causal first-order hold [5] requires one period of delay plus processing latency. We compensate that known delay before measurement.

A subtractor, squarer and averaging integrator measure the residual power. A second channel measures the reference power over the same interval. Neither channel feeds the decoder. For $e=x-p$ and nonzero $x$, report

$$
r_2=\sqrt{\frac{\langle e,e\rangle_T}{\langle x,x\rangle_T}},
 \quad Q=-20\log_{10}r_2\ \mathrm{dB},
 \quad r_\infty=\frac{\max_t|e(t)|}{\max_t|x(t)|}.\tag{8}
$$

Here $\langle u,v\rangle_T=T^{-1}\int_0^T uv\,dt$. The primary test is $r_2\le10^{-3}$. Report the peak ratio separately to reveal short excursions. A relative target $2^{-n}$ corresponds to $6.0206n$ dB of reconstruction quality. The required converter word length depends on the source and the sampling rate.

### How the source sets the sampling rate

Assume $x'$ is absolutely continuous and $x''$ is square integrable. Let $\eta$ bound the magnitude of each sample error. Linear interpolation keeps the endpoint perturbation within $\eta$. Adding its RMS contribution conservatively to the ideal bound from [2] gives

$$
r_2\le 4\left(\frac{f_2}{f_s}\right)^2+\frac{\eta}{\sigma_x},
 \qquad f_2=\frac{1}{2\pi}\sqrt{\frac{\sigma_{x''}}{\sigma_x}} .\tag{9}
$$

For a pure sinusoid $f_2$ is its frequency. For a general waveform it measures how rapidly the signal bends relative to its amplitude. It need not bound the spectrum. To certify $r_2\le\rho$ using (9), require $\rho>\eta/\sigma_x$ and choose

$$
 f_s\ge 2f_2\big/\sqrt{\rho-\eta/\sigma_x}.
$$

Increasing the sample rate cannot remove the uncertainty term in this guarantee.

Every continuous signal on a compact interval admits arbitrarily close polygonal approximations. Uniform continuity alone gives no algorithm for selecting the grid. A physical ADC can supply samples of a source the receiver cannot compute. Refining the same recording then requires access to the original waveform at finer resolution. A fixed set of samples cannot support every precision request.

### If the input is already noisy

Decide whether the reference is the voltage at the ADC or a clean signal behind it. Faithfully reproducing the former also reproduces its noise. For a clean reference with 40 dB SNR, a separate 60 dB reconstruction budget permits an RMS error one tenth of the noise RMS. Adding noise and reconstruction powers requires a zero cross term. A noisy ADC record alone cannot certify the error relative to a hidden clean signal.

## 5. A pulse that almost passes

For (1), $\sigma_x=2/\sqrt{15}$ V and $\max|x|=1/\sqrt2$ V. Use $N$ equal intervals in one second and a unipolar quantizer with step $\Delta=2^{-b}$ V. The ideal code at time $k/N$ is $\sqrt2 A/N^2$ with $A=2^{b+1}k(N-k)$. Find the largest integer $j$ with $j^2N^4\le2A^2$. Round up if $8A^2>(2j+1)^2N^4$. This is the square-root comparison on page 1, repeated for each sample.

### A sharper test for this pulse

On each interval the exact pulse exceeds its unquantized chord by $2\sqrt2\,s(h-s)$, where $s$ is local time and $h=1/N$. The error is a scaled copy of the original pulse, compressed into one interval. Both ideal relative errors are therefore exactly $1/N^2$. Rounding contributes at most $\Delta/2$ without clipping, so

$$
r_2\le\frac1{N^2}+\frac{\sqrt{15}}4\,2^{-b},
 \qquad r_\infty\le\frac1{N^2}+\frac{1}{\sqrt2}\,2^{-b}.\tag{10}
$$

| $N$ | $b$ | Bits | RMS ceiling | RMS error | Peak error | $Q$ (dB) |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 32 | 11 | 363 | 0.14493% | 0.10054% | 0.12438% | 59.953 |
| 32 | 16 | 528 | 0.09913% | 0.09753% | 0.09843% | 60.217 |
| 64 | 10 | 650 | 0.11897% | 0.04535% | 0.06887% | 66.869 |
| 64 | 11 | 715 | 0.07169% | 0.03479% | 0.05742% | 69.171 |

**Table 1.** S7 Python element results. Bits count the $(N+1)b$ sample payload only. The ceiling covers every allowed endpoint rounding error. The other columns use the actual rounded codes.

At 32 intervals the chords alone consume $0.09766%$ of signal RMS. The 11-bit case misses 60 dB by just 0.047 dB. At 64 intervals and 10 bits the pulse passes comfortably even though the conservative bound cannot certify it. A failed sufficient test leaves the question open.

The [companion script](https://github.com/alukin/s7/blob/main/s7py/examples/relative_error.py) drives the S7 Euler integrator with held slopes. It checks every endpoint and integrates the squared residual by five-point Boole quadrature, exact for this quartic in real arithmetic. It checks the stationary point of each quadratic residual as well as its endpoints. These are software results for an ideal output circuit. A physical implementation also needs a calibrated slope scale and sufficient DAC range. A constant slope bias $\beta$ adds $\beta T$ to the final voltage. No sample count removes that drift.

Run the experiment from the S7 repository root with the following command.

~~~sh
PYTHONPATH=s7py python3 s7py/examples/relative_error.py
~~~

The first article enclosed a number. The second supplied a way to draw a polygon. The link is a finite test that tells us when that polygon represents the entire signal closely enough for a specified observer.

## References

1. [S7, From Natural Numbers to Dynamical Systems](/s7/scientific-foundation/from-natural-numbers-to-dynamical-systems/).
2. [S7, Causal Sampling and Reconstruction](/s7/scientific-foundation/causal-sampling/).
3. K.-I. Ko, [Continuous optimization problems and a polynomial hierarchy of real functions](https://doi.org/10.1016/0885-064X(85)90012-3), J. Complexity 1 (1985), Proposition 1, crediting Shepherdson and Ko--Friedman.
4. O. Bournez, [Computable Analysis](https://www.lix.polytechnique.fr/~bournez/load/MPRI/Cours-2024-MPRI-partie-I-goodMPRI.pdf), MPRI (2024), Theorems 5.7--5.8.
5. I. A. Arriagada and J. I. Yuz, [Splines, sampling zeros and numerical integration](https://skoge.folk.ntnu.no/prost/proceedings/acc08/data/papers/1150.pdf), ACC (2008), Eq. 51.
