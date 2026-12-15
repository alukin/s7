# S7 0.5.0 — preliminary distributed coherence notes

**Status: planning (2026-11-20), not a committed release contract.**
Moved from the earlier proposed 0.4.0 direction by the maintainer.
See the [roadmap](RELEASE_ROADMAP.md).

## Main goal

Relate physical signals acquired on **different nodes with different
hardware clocks** while retaining S7 causal semantics. Do not infer
synchronization from packet arrival, nominal equal sample rates,
shared callback timing or a common UTC label alone.

## Candidate workstreams

1. **Coherence and time contract:** distinguish sample positions,
   source acquisition time, host/processing time, model time, clock
   domains and physical drift. Define explicit mappings, validity,
   uncertainty and failure when timestamps cannot be compared.
2. **Multi-domain signal processing:** build on current rate inference,
   explicit resampling and rate-domain runtime records; extend to
   independent physically paced clocks, drift tracking and bounded
   alignment without silently changing graph causality.
3. **Distributed signal path:** continuity/gap evidence, bounded
   buffering, reconnection, late data and reference-checked delay
   estimation across two or more hardware nodes.
4. **Observation:** show offset/drift/uncertainty, loss, alignment
   residuals and queue behavior as measured, not fabricated facts.
5. **Flagship experiment:** a two-node acoustic array with known
   geometry and independently checked inter-microphone/inter-node
   delay estimates, then additional nodes for better localization.

## Physical RF qualification

The equipment needed for these three tests is unavailable on the current
bench, so their qualification moves from 0.3.0 to 0.5.0.

| Lab | Physical evidence required |
| --- | --- |
| [SDR22](../education/mit-sdr/SDR22/README.md) | Finite TX/RX over a characterized attenuated coax path. Measure RF power and waveform, account for path loss and uncertainty, and verify RF shutdown after normal completion and cancellation. |
| [SDR23](../education/mit-sdr/SDR23/README.md) | Replay an independently recorded Mode S RF I/Q capture and verify the decoder with live receive-only 1090 MHz antenna input. Record sample continuity and timing provenance. |
| [SDR24](../education/mit-sdr/SDR24/README.md) | Split a characterized RF source across two receivers. Measure relative drift, phase and timing with stated uncertainty, verified sample continuity and independently established first-sample timestamp mappings. Run independent-clock and common-reference cases. |

## Preliminary qualification

Retain synthetic injected offset/drift/loss fixtures with independent
oracles, then measured captured inputs from named devices, timestamps
and uncertainty metadata, verified distributed results and recovery.
Document throughput, latency and known synchronization limitations.
Do not require universal clock synchronization, general FPGA support
or compilation of distributed graphs. A **local** compiled ARM
hardware beta in [0.6.0](RELEASE_0.6.0.md) can pass without universal
multi-node synchronization.
