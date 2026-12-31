When we draw a wire from one block to another, what have we specified? William McC. Siebert’s *Circuits, Signals, and Systems* helped us see a program in that drawing. His chapters on discrete systems showed how to turn a difference equation into a network of working parts. That idea is still visible in every S7 diagram.

**Thank you to the authors, teachers and researchers whose work made S7 possible.** We owe a particular debt to William McC. Siebert, Dennis Freeman and Sanjoy Mahajan for teaching us to reason with diagrams, and to the researchers who showed us how to ask whether a diagram can actually run.

This bibliography brings together works cited in S7’s design notes, experiments, articles and labs. It includes background reading and teaching references alongside sources used directly in development. The [reading records](#reading-records) identify specific chapters, lectures and experiments.

## Signals, systems and feedback

- **William McC. Siebert**. [*Circuits, Signals, and Systems*](https://doi.org/10.7551/mitpress/1839.001.0001), MIT Press, 1985. Start with [chapter 7 on difference equations](https://introcontrol.mit.edu/_static/spring25/extras/siebert7.pdf) and [chapter 8 on the unilateral Z-transform](https://introcontrol.mit.edu/_static/spring25/extras/siebert8.pdf). We also found Hryhorii Skovoroda’s words on [page v](https://books.google.com/books?id=zBTUiIrb2WIC&pg=PR5) of this book.
- **Sanjoy Mahajan and Dennis Freeman**. [*Discrete-Time Signals and Systems: An Operator Approach*](https://ocw.mit.edu/courses/6-003-signals-and-systems-fall-2011/7b3f66736bb503468103ce8a55fe16e0_MIT6_003F11_notes.pdf), 2009. Chapters 3 and 6 connect operators, block diagrams and the numerical behavior of an oscillator.
- **Alan V. Oppenheim, Alan S. Willsky and S. Hamid Nawab**. [*Signals and Systems*](https://www.pearson.com/en-us/subject-catalog/p/signals-and-systems/P200000003155?view=educator), 2nd edition, Prentice Hall, 1997. A general reference for convolution, sampling and transforms.
- **R. E. Kalman**. [Mathematical Description of Linear Dynamical Systems](https://doi.org/10.1137/0301010), *J. SIAM Control* 1, 1963, pp. 152–192. What information about the past must a state retain?
- **Karl J. Åström and Richard M. Murray**. [*Feedback Systems: An Introduction for Scientists and Engineers*](https://fbswiki.org/wiki/index.php/Feedback_Systems:_An_Introduction_for_Scientists_and_Engineers), 2nd edition. Our control labs use the chapters on linear systems, state feedback, output feedback and robust performance.
- **Alan V. Oppenheim and George C. Verghese**. *Signals, Systems and Inference*, Pearson, 2015. The [MIT 6.011 reading list](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/pages/readings/) provides the Wiener filtering reference for lab IN06.
- **Greg Welch and Gary Bishop**. [An Introduction to the Kalman Filter](https://techreports.cs.unc.edu/papers/95-041.pdf), UNC Chapel Hill TR 95-041, updated 2004. The prediction and correction steps inform lab IN07.

## Physical models and numerical methods

The RLC circuit raises two separate questions. Which elements exchange energy, and how accurately does the numerical method reproduce that exchange? These sources help us check both.

- **Henry M. Paynter, with Peter Briggs**. [*Analysis and Design of Engineering Systems*](https://dirac.ruc.dk/~heine/paynter/analysis_and_design_of_engineering_systems_henry_m_paynter.pdf#page=78), MIT Press, 1961. Part V develops the effort and flow variables used in bond graphs.
- **Arjan J. van der Schaft and Bernhard M. Maschke**. [Port-Hamiltonian Systems on Graphs](https://doi.org/10.1137/110840091), *SIAM Journal on Control and Optimization* 51, 2013, pp. 906–937. Power balance, storage and dissipation.
- **Edward N. Lorenz**. [Deterministic Nonperiodic Flow](https://journals.ametsoc.org/view/journals/atsc/20/2/1520-0469_1963_020_0130_dnf_2_0_co_2.xml), *Journal of the Atmospheric Sciences* 20, 1963, pp. 130–141. The equations behind the [butterfly on our front page](/s7/).
- **Dennis Freeman and Sanjoy Mahajan**. [Discrete Approximation of Continuous-Time Systems](https://web.mit.edu/6.003/F11/www/handouts/lec07.pdf#page=36), MIT 6.003, lecture 7, 2011. A numerical oscillator can preserve amplitude and still accumulate phase error.
- **Gregory Fasshauer**. [Ordinary Differential Equations](https://www.math.iit.edu/~fass/472Notes.pdf), MATH 472 lecture notes. The trapezoidal rule and fixed-point iteration.
- **J. C. Butcher**. [Implicit Runge–Kutta Methods](https://www.math.auckland.ac.nz/~butcher/ODE-book-2008/Tutorials/IRK.pdf#page=10), tutorial. The two-stage Gauss formula and the order of Gauss methods.
- **Ernst Hairer and Christian Lubich**. [Numerical Solution of Ordinary Differential Equations](https://www.unige.ch/~hairer/preprints/pcam-ode.pdf#page=4), manuscript for *The Princeton Companion to Applied Mathematics*. Local error, global error and stability functions.
- **Ernst Hairer and Martin Hairer**. [GniCodes – Matlab Programs for Geometric Numerical Integration](https://www.hairer.org/papers/gni.pdf#page=20). Background on modified equations for our [pendulum separatrix experiments](https://github.com/alukin/s7/blob/main/s7_numeric_correctness/separatrix_followup/README.md).
- **NIST Digital Library of Mathematical Functions**. [Trigonometric identities](https://dlmf.nist.gov/4.21#E6), [Jacobian elliptic functions](https://dlmf.nist.gov/22.2) and [their differential equations](https://dlmf.nist.gov/22.13). References for checking analytic trajectories.

## Dataflow and distributed execution

Leslie Lamport’s relation $a \rightarrow b$ gives us a precise way to say that one event must precede another. A separate question drives the scheduling literature below. If every actor waits for its inputs, which one can start?

- **Leslie Lamport**. [Time, Clocks, and the Ordering of Events in a Distributed System](https://doi.org/10.1145/359545.359563), *Communications of the ACM* 21, 1978, pp. 558–565. [Author’s copy](https://lamport.org/pubs/time-clocks.pdf).
- **Nancy A. Lynch**. [*Distributed Algorithms*](https://groups.csail.mit.edu/tds/distalgs.html), Morgan Kaufmann, 1996. Her [MIT lectures](https://ocw.mit.edu/courses/6-852j-distributed-algorithms-fall-2009/pages/lecture-notes/) cover causal order, snapshots and deadlock detection.
- **Edward A. Lee and Sanjit A. Seshia**. [*Introduction to Embedded Systems: A Cyber-Physical Systems Approach*](https://ptolemy.berkeley.edu/books/leeseshia/), 2nd edition, MIT Press, 2017. Section 6.3 treats dataflow and initialized feedback.
- **Gilles Kahn**. [The Semantics of a Simple Language for Parallel Programming](https://www.cs.columbia.edu/~sedwards/papers/kahn1974semantics.pdf), *IFIP Congress*, 1974, pp. 471–475. Stream histories and blocking reads.
- **Edward A. Lee and David G. Messerschmitt**. [Synchronous Data Flow](https://doi.org/10.1109/PROC.1987.13876), *Proceedings of the IEEE* 75, 1987, pp. 1235–1245. Matching rates alone does not ensure an actor can fire.
- **Nicolas Halbwachs, Paul Caspi, Pascal Raymond and Daniel Pilaud**. [The Synchronous Data Flow Programming Language LUSTRE](https://doi.org/10.1109/5.97300), *Proceedings of the IEEE* 79, 1991, pp. 1305–1320. Clocked streams, previous values and initialization.
- **Edward A. Lee and Thomas M. Parks**. [Dataflow Process Networks](https://ptolemy.berkeley.edu/publications/papers/95/processNets/proceedings.pdf), *Proceedings of the IEEE* 83, 1995, pp. 773–801.
- **Thomas M. Parks**. [*Bounded Scheduling of Process Networks*](https://ptolemy.berkeley.edu/publications/papers/95/parksThesis/), doctoral dissertation, UC Berkeley, 1995. How finite buffers can introduce a deadlock.
- **José Luis Pino, Shuvra S. Bhattacharyya and Edward A. Lee**. [A Hierarchical Multiprocessor Scheduling Framework for Synchronous Dataflow Graphs](https://www2.eecs.berkeley.edu/Pubs/TechRpts/1995/2770.html), UC Berkeley report UCB/ERL M95/36, 1995. Grouping operations can change the available schedules.
- **Marc Geilen and Twan Basten**. [Requirements on the Execution of Kahn Process Networks](https://doi.org/10.1007/3-540-36575-3_22), *ESOP*, 2003, pp. 319–334. Bounded memory, fairness and output completeness.
- **Ye Zhou and Edward A. Lee**. [A Causality Interface for Deadlock Analysis in Dataflow](https://doi.org/10.1145/1176887.1176895), *EMSOFT*, 2006, pp. 44–52. Which inputs does each output actually need?
- **Edward A. Lee, Stephen Neuendorffer and Gang Zhou**. [Dataflow](https://ptolemy.berkeley.edu/books/Systems/chapters/Dataflow.pdf), chapter 3 in Claudius Ptolemaeus, ed., [*System Design, Modeling, and Simulation Using Ptolemy II*](https://ptolemy.berkeley.edu/books/Systems/), 2014.
- **Stanford EE382C**. [Deadlock and Livelock](https://web.stanford.edu/class/ee382c/lectures/06_deadlock.pdf), *Interconnection Networks*, lecture 6, 2016. A reference for reasoning about waits for resources.

## Computation and mathematical foundations

These works accompany [From Natural Numbers to Dynamical Systems](/s7/scientific-foundation/from-natural-numbers-to-dynamical-systems/). They address how we represent numbers, describe a computation and decide which approximations we can obtain.

- **Richard Kaye and Tin Lok Wong**. [On Interpretations of Arithmetic and Set Theory](https://doi.org/10.1305/ndjfl/1193667707), *Notre Dame Journal of Formal Logic* 48, 2007.
- **Richard Zach**. [Hilbert’s Program](https://plato.stanford.edu/entries/hilbert-program/), *Stanford Encyclopedia of Philosophy*.
- **Dana Scott and Christopher Strachey**. [Toward a Mathematical Semantics for Computer Languages](https://www.cs.ox.ac.uk/files/3228/PRG06.pdf#page=25), Oxford report PRG-6, 1971.
- **Edsger W. Dijkstra**. [Guarded Commands, Nondeterminacy and Formal Derivation of Programs](https://www.cs.utexas.edu/~EWD/transcriptions/EWD04xx/EWD472.html), *Communications of the ACM*, 1975.
- **Cornell CS 4110**. [The IMP Language](https://www.cs.cornell.edu/courses/cs4110/2018fa/lectures/lecture05.pdf), lecture 5, 2018. **Pitts and Kohn**. [Computation Theory](https://www.cst.cam.ac.uk/teaching/2526/CompTheory/full-notes.pdf#page=18), University of Cambridge lecture notes.
- **Klaus Weihrauch**. [*Computable Analysis: An Introduction*](https://doi.org/10.1007/978-3-642-56999-9), Springer, 2000.
- **Jeremy Avigad**. [Computability and Analysis](https://www.contrib.andrew.cmu.edu/~avigad/Talks/helsinki/helsinki1.pdf), lectures on proof theory and proof mining.
- **M. Lothaire**. [Sturmian Words](https://www.cambridge.org/core/books/abs/algebraic-combinatorics-on-words/sturmian-words/D7AD019B0546AE7258C6B38B13F14CAE), chapter 2 of *Algebraic Combinatorics on Words*, Cambridge University Press.

## Signal processing, audio and radio

- **Fredric J. Harris**. [On the Use of Windows for Harmonic Analysis with the Discrete Fourier Transform](https://doi.org/10.1109/PROC.1978.10837), *Proceedings of the IEEE* 66, 1978. Window selection in spectral analysis.
- **Julius O. Smith III**. [Quadratic Interpolation of Spectral Peaks](https://www.dsprelated.com/freebooks/sasp/Quadratic_Interpolation_Spectral_Peaks.html), in *Spectral Audio Signal Processing*. Estimating a frequency between FFT bins.
- **Rafael C. Gonzalez and Richard E. Woods**. [*Digital Image Processing*](https://www.pearson.com/en-gb/subject-catalog/p/digital-image-processing-global-edition/P200000004313?view=educator), Pearson. Background for image filtering and log-magnitude displays.
- **Kent Lundberg**. [Analog-to-Digital Converter Testing](https://www.mit.edu/~klund/A2Dtesting.pdf). The relation between resolution and quantization noise.
- **Sascha Spors**. [Digital Signal Processing](https://github.com/spatialaudio/digital-signal-processing-lecture), open lecture notes. Quantization and signal processing examples.
- **Robert Bristow-Johnson**. [Audio EQ Cookbook](https://www.w3.org/TR/audio-eq-cookbook/), W3C edition. Biquad filter coefficients for the equalizer exercises.
- **Floyd M. Gardner**. [A BPSK/QPSK Timing-Error Detector for Sampled Receivers](https://doi.org/10.1109/TCOM.1986.1096561), *IEEE Transactions on Communications* 34, 1986. The midpoint timing detector in SDR17.
- **Travis F. Collins, Robin Getz, Di Pu and Alexander M. Wyglinski**. [*Software-Defined Radio for Engineers*](https://www.analog.com/en/resources/technical-books/software-defined-radio-for-engineers.html), 2018. See also the [companion lab guides](https://github.com/sdrforengineers/LabGuides) and [Analog Devices communications labs](https://wiki.analog.com/university/labs/comms).
- **Marc Lichtman**. [*PySDR: A Guide to SDR and DSP Using Python*](https://pysdr.org/). Practical DSP explanations and Python examples.
- **Jason Gallicchio**. [Learn SDR](https://gallicchio.github.io/learnSDR/), Harvey Mudd College. Flowgraphs, complex signals and negative frequencies.
- **International Telecommunication Union**. [ITU-R BS.450-4](https://www.itu.int/dms_pubrec/itu-r/rec/bs/R-REC-BS.450-4-201910-I%21%21PDF-E.pdf) specifies FM broadcasting parameters used in the stereo receiver. ITU-T O.150 supplies background for the pseudorandom test sequence in SP15.

## Scheduling, measurement and statistics

- **Robert D. Blumofe and Charles E. Leiserson**. [Scheduling Multithreaded Computations by Work Stealing](https://www.cs.cornell.edu/courses/cs612/2006sp/papers/blumofe94.pdf). A reference for evaluating parallel runtime designs.
- **Tomas Kalibera and Richard Jones**. [Rigorous Benchmarking in Reasonable Time](https://doi.org/10.1145/2464157.2464160), *ISMM*, 2013, pp. 63–74. Variation across processes and iterations matters when comparing runtimes.
- **NIST and SEMATECH**. *e-Handbook of Statistical Methods*. [Confidence intervals for a proportion](https://www.itl.nist.gov/div898/handbook/prc/section2/prc241.htm) and [chi-square tests for variance](https://www.itl.nist.gov/div898/handbook/eda/section3/eda358.htm) support the statistical labs.
- **Linux kernel contributors**. [False Sharing](https://docs.kernel.org/kernel-hacking/false-sharing.html). A practical discussion of cache contention between workers.

## Analog computing and its history

For [our article on the АВК-6](/s7/articles/avk-6/), museum collections and a first-hand account helped us reconstruct what an engineer could do at the patch panel.

- **University of Amsterdam Computer Museum**. [Analog Computers](https://ub.fnwi.uva.nl/computermuseum/AnalogComputers.html).
- **Computer History Museum**. [Connecting analog and digital computers](https://www.computerhistory.org/revolution/analog-computers/3/158) and the [EAI TR-48](https://www.computerhistory.org/revolution/analog-computers/3/152/430).
- **radiolok**. [АВК-6: Персональный Аналоговый Компьютер](https://habr.com/ru/companies/timeweb/articles/1052834/), Habr. The restoration article includes developer Vladimir Fedorov’s recollections and an experiment with two integrators.
- **RW6ASE collection**. [АВК-6 photographs and records](https://rw6ase.narod.ru/index1/cifra/komp/awk6.html), including the [Kyiv Radio Plant advertisement](https://rw6ase.narod.ru/index1/cifra/komp/awk6_1.jpg). We thank the collectors who preserved these materials.

## Courses and lecture collections

We thank the instructors, teaching assistants and MIT OpenCourseWare staff who made these materials available. The S7 team wrote the [lab exercises](/s7/study/). The course links identify the teaching sources and the editions we used. A subject listed for context does not imply that we reproduced an assignment or that its institution endorses S7.

### Signals, physics and control

- [6.003 Signals and Systems, Fall 2011](https://ocw.mit.edu/courses/6-003-signals-and-systems-fall-2011/) and [RES.6-007 Signals and Systems, Spring 2011](https://ocw.mit.edu/courses/res-6-007-signals-and-systems-spring-2011/).
- [6.341 Discrete-Time Signal Processing, Fall 2005](https://ocw.mit.edu/courses/6-341-discrete-time-signal-processing-fall-2005/) and [RES.6-008 Digital Signal Processing, Spring 2011](https://ocw.mit.edu/courses/res-6-008-digital-signal-processing-spring-2011/). Alan V. Oppenheim’s lectures underpin the S7 audio labs.
- [2.161 Signal Processing: Continuous and Discrete, Fall 2008](https://ocw.mit.edu/courses/2-161-signal-processing-continuous-and-discrete-fall-2008/) and [18.327 Wavelets, Filter Banks and Applications, Spring 2003](https://ocw.mit.edu/courses/18-327-wavelets-filter-banks-and-applications-spring-2003/).
- [8.02x Electricity and Magnetism, Spring 2005](https://ocw.mit.edu/courses/8-02x-physics-ii-electricity-magnetism-with-an-experimental-focus-spring-2005/), especially [LC oscillations and field energy](https://ocw.mit.edu/courses/8-02x-physics-ii-electricity-magnetism-with-an-experimental-focus-spring-2005/65ece0c5fc0729d70766113914cc2f17_5_03_2002_edited.pdf), and [8.03SC Vibrations and Waves, Fall 2016](https://ocw.mit.edu/courses/8-03sc-physics-iii-vibrations-and-waves-fall-2016/).
- [2.017J Design of Electromechanical Robotic Systems, Fall 2009](https://ocw.mit.edu/courses/2-017j-design-of-electromechanical-robotic-systems-fall-2009/), [16.06 Principles of Automatic Control, Fall 2012](https://ocw.mit.edu/courses/16-06-principles-of-automatic-control-fall-2012/) and [16.30 Feedback Control Systems, Fall 2010](https://ocw.mit.edu/courses/16-30-feedback-control-systems-fall-2010/).
- [6.3000 Signal Processing](https://sigproc.mit.edu/fall26/) and [6.3100 Dynamical System Modeling and Control Design](https://introcontrol.mit.edu/fall26/), Fall 2026. See also the [spectrogram lab](https://sigproc.mit.edu/spring25/labs/Computing_Spectrograms) from Spring 2025.

### Inference, communications and distributed systems

- [6.011 Introduction to Communication, Control, and Signal Processing, Spring 2010](https://ocw.mit.edu/courses/6-011-introduction-to-communication-control-and-signal-processing-spring-2010/), [6.011 Signals, Systems and Inference, Spring 2018](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/) and [6.435 System Identification, Spring 2005](https://ocw.mit.edu/courses/6-435-system-identification-spring-2005/).
- [6.02 Digital Communication Systems, Fall 2012](https://ocw.mit.edu/courses/6-02-introduction-to-eecs-ii-digital-communication-systems-fall-2012/), including Hari Balakrishnan, Christopher J. Terman and George C. Verghese’s [*Bits, Signals, and Packets*](https://ocw.mit.edu/courses/6-02-introduction-to-eecs-ii-digital-communication-systems-fall-2012/pages/readings/).
- Robert Gallager and Lizhong Zheng, [6.450 Principles of Digital Communications I, Fall 2006](https://ocw.mit.edu/courses/6-450-principles-of-digital-communications-i-fall-2006/), and Vladimir Stojanović, [6.973 Communication System Design, Spring 2006](https://ocw.mit.edu/courses/6-973-communication-system-design-spring-2006/).
- [6.S965 Digital Systems Laboratory II, Fall 2025](https://rfsoc.mit.edu/6S965/F25/assignments), including the [ADS-B receiver exercise](https://rfsoc.mit.edu/6S965/F25/assignments/week08/rfsoc_03).
- Nancy Lynch, [6.852J Distributed Algorithms, Fall 2009](https://ocw.mit.edu/courses/6-852j-distributed-algorithms-fall-2009/), especially [causality and logical time](https://ocw.mit.edu/courses/6-852j-distributed-algorithms-fall-2009/resources/mit6_852jf09_lec11/) and [snapshots and deadlock](https://ocw.mit.edu/courses/6-852j-distributed-algorithms-fall-2009/resources/mit6_852jf09_lec12/).

## Technical articles and reference works

- **Sampling and rate conversion.** MathWorks on [sample time](https://www.mathworks.com/help/simulink/ug/how-to-specify-the-sample-time.html) and [rate conversion](https://www.mathworks.com/help/dsp/ug/convert-sample-and-frame-rates-in-simulink-using-rate-conversion-blocks.html), OPAL-RT on [rate transitions](https://opal-rt.atlassian.net/wiki/spaces/PRD/pages/144018223/RTE+Rate+Transition), and GNU Radio on [rational resampling](https://wiki.gnuradio.org/index.php/Rational_Resampler) and [stream tags](https://wiki.gnuradio.org/index.php/Stream_Tags).
- **Signal processing practice.** The liquid-dsp [FIR filter design guide](https://liquidsdr.org/doc/firdes/), [FFTW transform conventions](https://www.fftw.org/fftw3_doc/Complex-One_002dDimensional-DFTs.html), and MathWorks on [quantization](https://www.mathworks.com/help/signal/ref/uencode.html) and [cross-correlation](https://www.mathworks.com/help/signal/ref/xcorr.html).
- **Instruments.** Pico Technology’s [Scope View](https://www.picotech.com/library/knowledge-bases/oscilloscopes/scope-view), the [RIGOL DS1000Z user guide](https://www.rigol.com/dam/global/downloads/brochures/en/user-manual/oscillosopes/DS1000Z_UserGuide_EN.pdf) and the [Tektronix 4 Series MSO guide](https://www.tek.com/en/manual/oscilloscope/4-series-b-mso-quick-start-4-series-mso).
- **Community reference articles.** Wikipedia contributors on the [zero-order hold](https://en.wikipedia.org/wiki/Zero-order_hold), [Morlet wavelet](https://en.wikipedia.org/wiki/Morlet_wavelet), [pink noise generation](https://en.wikipedia.org/wiki/Pink_noise#Generation), [pseudorandom binary sequences](https://en.wikipedia.org/wiki/Pseudorandom_binary_sequence), [Barker codes](https://en.wikipedia.org/wiki/Barker_code) and the [Q-function](https://en.wikipedia.org/wiki/Q-function).

## Reading records

For the precise assumptions behind a claim, start with the corresponding S7 record. These notes distinguish direct readings, background references and comparisons with other systems.

- [Scientific foundations and applicability](https://github.com/alukin/s7/blob/main/doc/S7_Scientific_Foundations_Sources.md) and [the original acknowledgements](https://github.com/alukin/s7/blob/main/doc/SCIENTIFIC_FOUNDATIONS_AND_ACKNOWLEDGEMENTS.md).
- [Integrator reading record](https://github.com/alukin/s7/blob/main/s7l2/docs/INTEGRATOR_REFERENCES.md), [cross-node causality research](https://github.com/alukin/s7/blob/main/s7l2/docs/CROSS_NODE_CAUSALITY_RESEARCH.md) and [runtime performance research](https://github.com/alukin/s7/blob/main/s7l2/docs/RUNTIME_PERFORMANCE_ARCHITECTURE.md).
- [Signals, control and inference sources](https://github.com/alukin/s7/blob/main/s7l2/education/SOURCES.md), [SDR sources](https://github.com/alukin/s7/blob/main/s7l2/education/mit-sdr/SOURCES.md) and [audio sources](https://github.com/alukin/s7/blob/main/s7l2/education/mit-audio/SOURCES.md). These records map individual labs to readings, lectures and numerical checks.

We also thank the engineers and maintainers who make their software available for others to study, test and build on. S7 records those contributions in its [software credits](https://github.com/alukin/s7/blob/main/THIRD_PARTY_NOTICES.md).
