# Local audio loop: microphone → equalizer node → speakers

**Status:** design for review, 2026-11-29. Nothing here is implemented. The
maintainer agreed on 2026-11-28 to design this once the one-way G2 chain and
printing were done, as a 0.3.0-track item. It depends on the 0.3.0 H0 gate
("device-paced causal execution", [0.3.0 work plan](RELEASE_0.3.0_WORKPLAN.md))
and follows the [hardware I/O contract](../../doc/S7_Hardware_IO_Contract.md).
Decisions needed from the maintainer are collected in section 8.

## 1. Goal

**Node A** owns the sound device. It captures the microphone and plays the
speakers (or headphones) at 48 kHz. **Node B** runs the bundled
`AudioEqualizer` and has no devices. The audio goes A → B → A.

- **First phase:** both nodes on one host, as two processes.
- **Second phase:** node B on the second host, the Fedora-45 VM.
- **Success criteria:**
  - the output is the equalized input, delayed by a declared, fixed number of
    samples;
  - every late or missing sample is a reported fault, never a silent
    substitution;
  - the measured mouth-to-ear latency is reported, not claimed.

**Not goals:**
- independently clocked capture and playback devices;
- adaptive resampling;
- a loop through more than two nodes;
- the 0.3.0 "under 10 ms" target, which is a measurement target for one local
  process, not for a networked loop.

## 2. What blocks it today (verified in code, 2026-11-29)

1. **Headless nodes cannot own devices.**
   - Hardware boundaries run only under `hardware::Run`
     (`s7hardware/include/s7/hardware.hpp`), which Studio's local runner and
     `s7hw` use.
   - `s7runtime` advertises only `net:websocket` in `NODE_INFO.hardware`
     (`runtime_service.cpp:719`).
   - PREPARE can refuse a diagram that needs missing hardware
     (`HARDWARE_MISSING`, `control_plane.cpp:1251`), but nothing reserves or
     opens a device for a deployed graph.
2. **No same-rate capture plus playback.** The hardware profile accepts one
   capture boundary and one `AudioSink` only "at an integer divisor of the
   capture rate", and refuses the equal rate (`hardware.cpp:192`). It was
   built for SDR capture → audio. So even a single local process cannot run
   microphone → equalizer → speakers at 48 kHz today.
3. **Two clocks.** Deployed graphs step on the UTC grid of the diagram's `dt`
   (`RuntimeService::serve`). A sound device runs on its own crystal. The
   contract (section 9) forbids pacing a hardware run with "a second
   wall-clock throttle".
4. **A network round trip every sample.** Under the static causal schedule
   (ADR-027), node A's step *n* sends mic[*n*] and then waits for B's
   eq[*n*] before it can play it. That is one network round trip per step,
   about 20.8 µs at 48 kHz, and no transport makes that. A `Delay` inside
   the graph does not help: each node steps serially, so B's step *n* still
   waits for its step *n*−1, and A still waits a round trip per step
   (worked through in section 4).
5. **One rate domain per distributed diagram**, which is enough here
   (section 5).

## 3. Topology and device ownership

- **Node A has one full-duplex audio session.** `AudioSource` and `AudioSink`
  refer to the same device session: one physical clock, as the contract's
  section 3 "session" requires. Two separate devices are refused (section 5).
- **Advertisement:** node A advertises the device as a hardware capability,
  for example `audio:pipewire:<stable-id>:duplex`, taken from H0
  discovery. The diagram places both boundaries on node A, and the planner
  checks the capability before PREPARE.
- **PREPARE reserves the session** in the existing
  `reservations.hardware` list. It checks that the negotiated descriptor
  (rate, channels, block size, queue) matches the graph, but does not open
  the device.
- **COMMIT opens the device** at the activation time with a prefill policy
  (section 4).
- **Redeployment, stop and a failed step** drain and close the device under
  the contract's lifecycle rules (section 8). A redeployment that keeps the
  device keeps the session, the way streams are kept today.
- **Restart:** a restored deployment reopens the device as a new segment.
  The discontinuity is reported, as a producer restart's sequence gap is.

## 4. Latency: a pipelined return stream

The return stream B → A gets an explicit, declared latency of *N* samples.
Node A's stream end then outputs eq[*n*−*N*] at step *n*, and the first *N*
values are zeros. Formally, that end is causal memory with an *N*-sample
history:
- Node A's step *n* depends on B's step *n*−*N*, which B finished long ago if
  the round trip and batching take less than *N* samples.
- The planner treats a stream with `latency_samples` ≥ 1 as a memory edge,
  the same rule that already admits single-token feedback.
- Node A never waits for the current sample, so it can follow its device
  clock.

Why a graph `Delay` is not enough: put an *N*-sample delay before B's
`NetSink`. The planner then lets B send out[*n*] at the start of its step
*n*, but B can start step *n* only after finishing step *n*−1, which needed
mic[*n*−1]. Node A's step *n* still waits for mic[*n*−1] to reach B and
out[*n*] to come back: one round trip per step. Only memory between the
nodes, in the stream, takes the round trip off the critical path.

**Proposed contract additions:**
- A stream parameter `latency_samples` (default 0, meaning today's
  behaviour), set on the consumer end, plus an `initial_value` (0).
- **Static check:** *N* covers at least the loop's declared batching
  (`max_batch_latency_ms` of both streams, converted at the rate) plus a
  margin for the transport. The planner refuses an *N* that cannot cover
  the batching.
- **Runtime:** if eq[*n*−*N*] has not arrived when node A needs it, the
  return stream faults with a new code, `DEADLINE_MISSED`. Section 6
  describes what happens then.
- **Sizing at 48 kHz:**
  - one host, 32-sample packets: *N* = 256 (5.3 ms);
  - host to VM: *N* = 1024 to 2048 (21 to 43 ms).
  - Deadline misses measure whether a given *N* holds.
  - The forward stream A → B stays a normal stream; node B paces on its
    data (section 5).

**Alternative considered:** process whole 64-sample frames through the array
ports that 0.2.0 adds. That costs about 750 graph steps per second instead of
48,000. It is deferred because the equalizer is a scalar schema element and
array-valued biquads do not exist. The pipelined stream works either way.

## 5. Clocks and rates

- **One rate domain at 48 kHz across both nodes.** The device's
  negotiated rate must equal it exactly (the contract's rate-authoritative
  rule).
- **Node A is device-paced.** Capture availability advances its steps, one
  logical step per frame (contract section 9, "pacing master"), instead of
  the UTC grid. The deployment marks node A's domain as device-paced; its
  streams then carry its device clock domain
  (`node:<uuid>:audio:<session>`), not `utc`.
- **Node B is data-paced.** It steps when its input sample has arrived,
  with no grid of its own, so it cannot drift from node A. Its lag is
  measured against arrival, not UTC.
- **Same-rate duplex** is admitted only for one full-duplex session
  (relaxing `hardware.cpp:192` for that case, under H0). Capture on one
  device and playback on another stays refused until there is an explicit
  clock-matching boundary. UTC or PTP agreement is not such a boundary
  (contract section 9).
- **No hidden rate change:** a 44.1 kHz device does not run a 48 kHz
  diagram.

## 6. Failures

- **A late return sample (`DEADLINE_MISSED`):**
  - **Proposed default, strict:** the stream faults, node A stops the graph
    and drains the playback queue, and the device plays its own silence.
    That silence is the device's underrun, reported as one; the graph never
    invents a value. Operator recovery is `RECOVER_STREAM`, as today, and
    the recovered consumer RESUMEs from its position (wire protocol 12.1,
    amended 2026-11-29).
  - **Optional, explicit concealment element:** a visible element on node A
    outputs zeros (or holds the last value) for a late sample and counts
    each one in its status. Using it is a diagram choice, never a transport
    default.
- **Node B unreachable or restarted:** as above, plus the existing
  `SEQUENCE_GAP` and restart rules.
- **Device faults:** a capture overrun or playback underrun latches a fault
  on node A's boundary (contract section 7). Captured or played samples
  cannot be rolled back, so a failed step is not retried silently.
- **Observation:** `STREAM_STATUS`, `INFO` and recordings on node B stay
  read-only and never change pacing.

## 7. Verification plan

1. **Fake duplex device** (a deterministic provider with its own clock and
   injected jitter), headless, in ctest:
   - an impulse and a log sweep through the loop come back as the reference
     equalizer applied to the input, delayed exactly *N* + device latency
     samples, bit-exact against a one-process run with an *N*-sample
     `Delay`;
   - the stream is stalled below and above the *N* budget with
     `tools/fault_proxy.py`: no fault below it, `DEADLINE_MISSED` above it,
     then recovery;
   - node B is killed: explicit faults, no invented samples.
2. **Planner and validation:**
   - a loop with `latency_samples` 0 is refused (round trip per step);
   - an *N* below the batching is refused;
   - two independent devices are refused;
   - a device at a different rate is refused.
3. **Live, opt-in only:**
   - on headphones, with the output muted until enabled and a limiter in the
     example;
   - measure mouth-to-ear latency with an impulse through a loopback cable
     or a microphone at the headphone;
   - first on one host, then with node B on the Fedora-45 VM;
   - the system audio routing is never changed (AGENTS.md).

## 8. Decisions for the maintainer

| # | Question | Recommendation |
| --- | --- | --- |
| L1 | How to decouple the loop from the network round trip | A pipelined return stream (`latency_samples` *N* on the consumer end, a memory edge for the planner). A graph `Delay` cannot do it (section 4) |
| L2 | What a late return sample does | Strict default: `DEADLINE_MISSED` fault, the device's own silence, `RECOVER_STREAM`. Concealment only through an explicit element |
| L3 | Pacing | Node A device-paced, node B data-paced, one 48 kHz domain |
| L4 | Devices | One full-duplex session only; independent devices refused |
| L5 | Default *N* | 256 on one host, 1024 between hosts, kept as documented example values. Measurements decide what is qualified |
| L6 | Release | 0.3.0, after H0's device-paced runs and session ownership; L1 can be built and tested earlier with the fake device |

**Estimate after the decisions** (the H0 device-paced run itself is not
counted):
- L1 (planner, both runtimes, s7py if wanted, wire and descriptor
  documentation, fake-device tests): about 3 days;
- device ownership in deployed graphs: about 2 days;
- the live qualification: about 1 day.
