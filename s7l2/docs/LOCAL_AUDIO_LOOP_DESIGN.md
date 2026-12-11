# Local audio loop: microphone → equalizer node → speakers

**Status on 2026-12-10.** The capture-paced host and receive-paced equalizer
peer run over explicit mTLS frame boundaries. Section 9 records the
maintainer's L1–L6 decisions and supersedes the earlier design options.
Host timing, physical qualification, coordinated segment recovery and
explicit concealment still determine whether H0 can close.
[Timing and recovery evidence](#timing-investigation-and-deadline-recovery-2026-12-10) ·
[0.3.0 work plan](RELEASE_0.3.0_WORKPLAN.md) ·
[Hardware I/O contract](../../doc/S7_Hardware_IO_Contract.md)

## 1. Goal

**Node A** owns the sound device. It captures the microphone and plays the
speakers (or headphones) at 48 kHz. **Node B** runs the bundled
`AudioEqualizer` and has no devices. The audio goes A → B → A.

- **First phase:** both nodes on one host, as two processes.
- **Second phase:** node B on the physical LAN peer, `win.alhome`.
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

This section describes the proposed L1 option A. The
[prototype results](#buffered-return-prototype-2026-12-10) record the subset
implemented for the device-paced audio host.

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

## 9. Decisions (maintainer)

- **L1 — How the loop avoids a network round trip per sample. DECIDED
  2026-11-29: B, frame processing.**
  - **Choice:** the A → B → A round trip is due once per block of audio
    samples (for example 64) instead of once per sample. The loop stays
    lockstep at block granularity: no pipelined stream (option A) is added.
  - Batch at the audio I/O boundaries only. A device read or write moves
    a block. An explicit network boundary sends or receives a packet.
    Inside the diagram, each frame still advances the causal graph by one
    sample period. For interactive audio, bound each S7 I/O block or
    packet to **10 ms** of samples. Count simultaneous channel frames. At 48 kHz the ceiling
    is 480 frames per packet, regardless of channel count. Start local
    monitoring experiments at 64 or 128 frames (1.33 or 2.67 ms). A full
    10 ms packet consumes almost the entire 10 ms analog latency budget
    while its earliest frame waits for the others. Account separately
    for device queues, transport and processing. Send a short final
    packet with its actual frame count.
  - **Why:** the per-sample budget is 20.8 µs at 48 kHz for a round trip.
    The measured one-way packet latency over loopback mTLS on the
    development host was p50 0.256 ms and p99 0.505 ms (transport lab,
    1-element packets, 2026-11-29). Per-sample lockstep is therefore 12–25
    times too slow. A 64-sample block gives 1.33 ms per round trip.
  - **Realized with existing network I/O** (maintainer's correction,
    2026-11-29). The packet transports already move blocks:
    - `NetFrameSink` / `NetFrameSource` (`sample_frames_v1`, multichannel
      frames batched into packets, `docs/FRAME_TRANSPORT.md`);
    - `NetSink` / `NetSource` with `max_elements_per_packet` set to the block
      size.

    No remote array transport and no array-valued equalizer are needed. The
    graph stays per-sample, and each sample is one logical step with the
    existing elements, including `AudioEqualizer`.
  - **Explicit network boundaries, by design** (maintainer, 2026-11-29;
    `S7_Architecture_Overview.md`: "Network communication is represented
    explicitly using NetSource and NetSink elements. Network communication
    is never inserted implicitly by deployment tools."). The loop's network
    boundaries are elements placed in the saved diagram (for example
    `NetFrameSink` / `NetFrameSource`), whose parameters declare the block
    size and packet policy. Deployment tools generate no stream ends
    (removed 2026-11-29; [support matrix](DISTRIBUTED_SUPPORT_MATRIX_0.2.0.md),
    section 7). The runtime never infers a "cut" from the
    graph's structure. Block-wise execution applies only at these explicit
    boundary elements, and their block size and the resulting latency are
    visible in the diagram, Studio and the saved file.
  - **New work in the runtime:**
    - **Block-wise execution at the explicit boundaries.** Node A runs the
      part of its schedule up to its explicit network send (microphone →
      boundary) for all samples of a block, then the part after its
      explicit network receive (boundary → speaker) for the same samples,
      once B's block has arrived. Node B processes
      the block sample by sample as data arrives.
    - **What makes it valid:** every element still evaluates its samples in
      order, and each step's in-step dependencies are kept (hardware I/O
      contract section 9: "a block of N frames permits N logical frame
      evaluations, never one substituted graph step"). Interleaving the two
      sides needs one condition, which the planner checks relative to the
      explicit boundary elements and refuses the graph without: no causal
      memory or private state on node A carries values from the receive
      side back to the send side.
    - **Node A paced by capture blocks** (L3).
  - **Rejected:**
    - A, a pipelined return stream with *N* samples of causal memory
      between the nodes. It is tolerant of jitter across hosts, but it is a
      new kind of stream memory;
    - C, A first and frames later;
    - D, measuring host ↔ VM latency before choosing.
  - **Known risk:** a block round trip that ever takes longer than one
    block is a dropout, so jitter between hosts may exceed the budget.
  - **Reopen when:**
    - the fake-device loop test reports any `DEADLINE_MISSED` at the chosen
      block size; or
    - the opt-in host → physical LAN peer loop at the chosen block size has
      more than 1 deadline miss in 10 minutes, or its block round trip p99
      (`STREAM_STATUS` latency of the two streams) exceeds the block
      period.

    Either reopens L1 for that topology; option A is then the first
    candidate. The December 10 loopback misses triggered this review. See the
    [buffered return prototype](#buffered-return-prototype-2026-12-10).

- **L4 — Which devices node A may use. DECIDED 2026-11-29: D, one
  full-duplex session first, an explicit adaptive resampler later.**
  - **History:** first decided B (independent devices, a queue, reported
    slips). Reopened the same day by the maintainer's clean-sound
    requirement (L2), because each slip drops or repeats a block, which
    is an audible click, typically once per 13–67 s with 20–100 ppm
    crystals at 48 kHz.
  - **Choice, phase 1:** node A's capture and playback boundaries reference
    one full-duplex device session, so there is one clock and no drift.
    Two independent devices are refused before anything opens.
    `hardware.cpp:192`, which refuses same-rate capture plus playback, is
    relaxed for the shared-session case only (under H0).
  - **Choice, phase 2, a separate item:** an explicit adaptive resampler
    element in the diagram before node A's playback boundary.
    - A delay-locked loop holds the playback queue at its target depth by
      adjusting a high-quality resampler's ratio continuously, within
      about ±200 ppm, as zita-ajbridge / zita-njbridge, PipeWire and
      roc-toolkit do.
    - S7's `Resampler` needs variable fractional-ratio support for it.
    - Acceptance: fake devices drifting at ±100 ppm for 10 minutes with
      zero slips; THD+N at 1 kHz below −90 dB; a stated queue-depth step
      response.
  - **Rejected:**
    - B, slips (with or without crossfades): audible;
    - C now: about 3–4 days that the first demonstration does not need.
  - **Reopen when** a demonstration or teaching lab requires two
    independent devices, or the duplex device's capture and playback
    positions drift apart by more than one block in a 10-minute live run
    (boundary position counters). That would mean the session is not
    one-clock after all.

- **L3 — What paces each node. DECIDED 2026-11-29: A, capture paces node A,
  data paces node B.**
  - **Choice:**
    - Node A steps one block whenever its capture device delivers one, as
      the existing capture-driven `hardware::Run` does (capture is the
      primary boundary).
    - Node B steps when its explicit receive boundary has a block. It has
      no grid or clock of its own.
    - The loop has no UTC grid. The playback device's clock appears only as
      playback-queue slips, reported under L4.
  - **Why:**
    - It adds no clock beyond the two crystals L4 already accepts.
    - It respects the hardware contract's ban on a second wall-clock
      throttle (section 9).
    - It reuses the capture-first runner.
  - **Rejected:**
    - B, both nodes on the UTC grid: a third clock, and the throttle the
      contract forbids;
    - C, playback paces node A: capture overruns lose input, and the runner
      is capture-first;
    - D, measuring first.
  - **Reopen when:** in the opt-in live run, node B's queued blocks grow
    without bound (its boundary's `buffered_elements` keeps rising for 60 s
    at a steady input), or node A records a capture overrun while its graph
    is not over budget (boundary fault counters). Either means data pacing
    or capture pacing does not hold on that host.

- **L2 — What a late block from node B does. DECIDED 2026-11-29: D, strict
  by default, with an explicit concealment element available. Requirement
  (maintainer): clean sound, with no clicks and no added noise.**
  - **Default:** without the element, a late block faults the explicit
    receive boundary (`DEADLINE_MISSED`), node A's graph stops, the
    playback device's own underrun is reported, and the operator recovers
    with `RECOVER_STREAM`. Nothing is invented.
  - **The concealment element:** an element drawn in the diagram after
    node A's receive boundary. It uses established techniques:
    - **Jitter buffer:** a target depth of one to a few blocks, adapted to
      the measured arrival jitter, so ordinary jitter never reaches
      concealment.
    - **Packet-loss concealment:** the waveform continues by pitch-synchronous
      repetition with overlap-add, fades to silence over 10–20 ms if the gap
      lasts, and crossfades back into the real signal (raised cosine, a few
      ms) when data resumes. A block that arrives after it was concealed is
      discarded within that crossfade. Start and stop use fade ramps; there
      is never a hard switch to zero.
    - **Counted and reported:** concealed blocks, discarded late blocks and
      the jitter buffer's depth.
  - **Prior art for the techniques:** JackTrip (auto queue, packet-loss
    concealment), WebRTC NetEq (expand/merge), Opus packet-loss concealment,
    roc-toolkit, and PipeWire's RTP and roc modules.
  - **Rejected:**
    - A alone: one late block silences the loop until recovery;
    - B alone: concealment by default would hide faults;
    - C, implicit concealment in the transport: it invents values.
  - **Acceptance (fake-device test):**
    - Input: a 1 kHz sine and a log sweep, with late blocks injected at
      random.
    - Outside concealed spans, the output equals the reference equalizer of
      the input (bitwise against the one-process run).
    - At every transition, the largest sample-to-sample step stays below
      1.2 × the signal's own largest step.
    - Energy above 4 kHz in the 10 ms around a transition stays below
      −60 dB relative to the 1 kHz tone (no click energy).
    - The opt-in live run adds a listening check.
  - **Reopen when** either acceptance metric fails at the chosen block
    size, or the live run reports more than one concealment per minute on
    one host. Ordinary jitter should never reach concealment there; if it
    does, the jitter buffer or L1 needs revisiting.

- **L5 — Block size and jitter-buffer depth. DECIDED 2026-11-29: a simple
  fixed 256-sample block for 0.2.0; measured sizing recorded for 0.3.0.**
  - **0.2.0:** any loop experiment uses a fixed block of 256 samples
    (5.33 ms at 48 kHz) and a jitter-buffer target of one block. Nothing is
    tuned.
  - **Why:** the maintainer's direction (2026-11-29) is simple solutions in
    0.2.0, with hardware-oriented development in 0.3.0. The measured
    loopback round trip (about 1.0 ms at p99, idle host, 1-element packets)
    leaves 256 samples a wide margin on one host.
  - **Recorded for 0.3.0 (H0):** once the fake-device loop exists, measure
    the round-trip distribution at 64, 128 and 256 samples, on one host and
    host ↔ physical LAN peer, under a G2-style load. Choose defaults where p99.9
    stays below half the block deadline. The jitter buffer adapts to the
    measured arrival jitter.
  - **Rejected for 0.2.0:**
    - 64 samples: p99 uses about 75% of the deadline;
    - 128 samples with tuning, and measuring first: both are hardware-phase
      work.
  - **Reopen when** the 0.3.0 measurements exist, or a 0.2.0 experiment at
    256 samples records any `DEADLINE_MISSED` on one host.

- **L6 — Release. DECIDED 2026-11-29: 0.3.0, in the hardware-oriented phase
  (H0).**
  - **Choice:** the loop's implementation and qualification belong to
    0.3.0. Nothing of it is a 0.2.0 gate. This document and decisions
    L1–L5 are recorded as inputs to the 0.3.0 H0 work
    ([0.3.0 work plan](RELEASE_0.3.0_WORKPLAN.md)), including:
    - block execution at explicit boundaries;
    - capture pacing;
    - the concealment element;
    - the duplex session;
    - the adaptive resampler, a later item.
  - **Why:** the maintainer's direction, simple solutions in 0.2.0; and the
    loop needs H0's device-paced runs and session ownership.
  - **Reopen when** the maintainer moves a loop item into an earlier
    release.

## 10. AU02 single-node duplex contract

The offline AU02 runner implements the local device boundary that precedes
the network loop. One provider instance prepares both endpoints in a single
call. Equal-rate AudioSource and AudioSink must select the same backend and
device. Preparation checks each negotiated format, channel order, rate and
buffer size, plus a shared session ID and a shared, nonempty clock ID.

| Owner | Responsibility |
| --- | --- |
| Duplex provider | Reserve the session without starting it. Arming playback precedes capture activation. The device clock drives both directions. The provider owns bounded device queues and must account for any startup silence separately from graph output. |
| Graph execution thread | Advance one causal step per delivered input frame. Preserve state across reads, submit complete output frames in channel order, and retry only the unaccepted suffix of a short write. Graph execution takes place outside the device callback. |
| Run owner | Bound each transfer and the final drain by a deadline. After a successful finite run, drain all accepted output through the backend before stopping the endpoints. A drain failure is a run failure. |
| Cancellation or device fault | Wake blocked transfers or drain on cancellation. Account for a reported valid prefix and stop the session. Queued output may be discarded. Counters describe accepted frames. Physical presentation time requires separate measurement. |

The provider must allow both endpoints to stop safely during partial startup
and release the shared device once. Conventional single-direction providers
can continue implementing the existing provider interface. Same-rate runs
require the optional duplex capability. The previous slower-rate AudioSink
path retains independent device clocks.

The [AU02 fixture and checks](../education/mit-audio/VERIFICATION_MATRIX.md#au02-offline-evidence)
exercise this contract without opening a device. PortAudio also implements
the contract. The [ALC256 device checks](HARDWARE_IO_LIVE_TESTS.md#au02-portaudio-duplex-device-checks)
cover finite capture and silent playback. Physical loopback timing remains open.

### Capture blocks spanning network packets

The device-free `s7transport_in_memory_credit_smoke` regression submits one
129-frame stereo I16 block at a nominal 48 kHz through the runtime frame
endpoint. With a three-packet window it receives packets of 64, 64 and 1
frames and checks all 258 channel samples. With one packet of credit and a
stalled reader, the endpoint admits 64 frames to its send log and 64 to
staging, then reports backpressure with that 128-frame prefix. The producer
uses the original write deadline across the whole block.

### Equalizer peer on a local mTLS connection

The [saved two-node fixture](../s7net/tests/fixtures/local_audio_loop.s7diagram)
places mono I16 capture and playback on node A and the AU03 equalizer on node B.
Both directions have explicit frame source and sink elements. Each packet can
carry 64 simultaneous frames at 48 kHz. The diagram selects a fixture device.

`s7net_audio_loop_peer_smoke` runs the production planner, extracts both node
schemas and binds each graph to its own network endpoint. A single fixture
duplex session on A drives the production hardware runner. B runs on a
separate thread in the headless runtime service. Its runtime node entry selects
`"receive_from": "uplink_receive"`. The deployment checks that this is a
paired frame source on B and that B advertises `frame_receive_pacing`.
The service keeps the model rate and advances one step per received frame.
The deployment smoke restores that selection after restart and checks that
three queued frames run within the first slot of a one-second model grid.
Exhausting the bounded input wait faults the graph after the received prefix.
`GET_STREAM_STATUS` retains the consumer's `UNDERRUN` and
`SINK_UNDERFLOW` detail through graph rollback and close. A downstream
element failing after a frame has been consumed produces `STREAM_STATE_LOST`.
For frame consumers, `buffered_elements` counts queued channel samples;
divide by the channel count to obtain simultaneous frames. The two endpoints
use loopback WebSocket with the two node test certificates and the expected
server UUID.

A's runner identifies the capture-to-send dependencies, including causal
memory, before opening a provider. It admits a single scalar rate domain
with one send and one return. Device and network blocks must fit in 10 ms at
the model rate. A return-to-send path through any element, including a delay,
prevents the split. For each capture read the owner executes every send-side
sample, then executes the return-side samples in order. Bounded history
(32 MiB maximum) preserves the published send-side outputs for downstream
wires and per-step observations. A failure restores the last coherent
publication and faults the run. Recovery requires a new segment.

The fixture sends 513 frames in eight 64-frame blocks and a one-frame tail.
Impulses at indices 0 and 511 exercise filter state across blocks. The
provider accepts at most 17 playback frames per write. All 513 drained PCM
codes are compared with AU03's independent direct-form calculation. The
runner checks the capture observation at every commit and the sent prefix
at the first commit of each block. Host/VM timing under load, concealment
and physical audio loopback remain separate measurements.

### Strict return deadline

After a capture read, the duplex runner gives both network boundaries one
configured capture block period, measured on the host steady clock. Every
sample in that block shares the same absolute deadline. An uplink blocked
by a full send log stops at that deadline and reports the accepted prefix.
The stalled-uplink fixture permits one sealed frame and one staged frame
while the peer is idle, with a one-second configured backpressure timeout. A waiting or already
queued late return faults the frame or scalar packet consumer with
`DEADLINE_MISSED`. A shorter configured stream wait can still expire first
with `UNDERRUN`. The playback write uses the remaining block budget.
A fault stops both device directions and skips the final drain. The runtime
error carries the original stream cause and four counts: graph commits,
captured frames, accepted playback frames and emergency output reported by
the playback provider after stop. The stalled-peer test injects 17 emergency
frames at shutdown and verifies that all 17 are reported alongside zero
accepted playback frames.

The loopback regression connects the peer and deliberately leaves it idle.
It checks the return stream fault, zero accepted playback frames and both
device stops. The PCM comparison and benchmark use an explicit measurement
mode on the synthetic device so overruns can be observed across the whole
run. The headless live runner uses strict timing. Frame-stream recovery into
a fresh segment and explicit concealment remain open.

### One-host block timing, 2026-12-03

None of the three block sizes met L5's p99.9 target on the development host.
The two-phase mono 48 kHz graph used loopback mTLS and a synthetic duplex
device. The host ran Fedora 45, kernel 7.3.6, on an AMD Ryzen 7 4700U with
GCC 16.2.1 and a Release build. The paced fixture generated a 997 Hz tone
and accepted each full playback block. Each row covers 4,096 blocks after
128 warmup blocks. The loaded trials ran entirely within a separate 65 s,
48 kHz G2 two-node equalizer run on the same host. G2 passed its recording
and reference checks.

| Load | Frames | Half period (ms) | Read to playback p50 / p99 / p99.9 (ms) | Blocks over full period | Scheduled capture to playback p99.9 (ms) |
| --- | ---: | ---: | --- | ---: | ---: |
| Baseline | 64 | 0.667 | 1.078 / 1.497 / 1.741 | 847 | 2.829 |
| Baseline | 128 | 1.333 | 3.033 / 3.795 / 4.172 | 2823 | 479.017 |
| Baseline | 256 | 2.667 | 5.000 / 5.682 / 6.303 | 602 | 14.881 |
| G2 active | 64 | 0.667 | 1.152 / 1.539 / 1.946 | 1617 | 6.234 |
| G2 active | 128 | 1.333 | 3.193 / 4.121 / 4.312 | 3374 | 1524.582 |
| G2 active | 256 | 2.667 | 5.206 / 5.848 / 6.478 | 1296 | 9.046 |

Read-to-playback starts when capture returns a block and ends when playback
accepts its last frame. Scheduled capture uses the nominal capture instant
on the same steady clock, so a lagging graph accumulates lateness. The
fixture continues through timing overruns to collect the distribution. Counts
above the period are measured overruns. Recovery after a strict fault, physical
playback, jitter-buffer sizing and the Fedora VM still need qualification.
No block size was selected as a release default.

Run all sizes from the project directory after building the Release test
target. To repeat the load, start `tools/run_g2_audio_demo.py local` with
`--seconds 65` and the Release runtime and s7ctl executables. Start the
three measurements once node B starts recording and verify their interval
against G2's `deploy-metrics.json`.

```sh
for frames in 64 128 256; do
    ./build-release/s7net/s7net_audio_loop_peer_smoke \
        s7net/tests/fixtures/local_audio_loop.s7diagram --measure "$frames"
done
```

### Packet batching follow-up on the same host

At `b16493c`, the synthetic 48 kHz loop used a 256-frame capture block,
two 128-frame packets per block in each direction, four packets of window
credit and a 5 ms batch timeout. Each trial recorded 4,096 blocks after
128 warmup blocks. The loaded trial started 0.22 s after G2 activation
and finished 23.82 s after activation during a 35 s run. G2 passed its
recording and reference checks.

| G2 load | Read to playback p50 / p99 / p99.9 (ms) | Scheduled capture to playback p99.9 (ms) | Blocks over the 5.33 ms period, read / scheduled |
| --- | --- | ---: | ---: |
| Idle | 4.236 / 4.673 / 4.796 | 4.871 | 0 / 0 |
| Active | 3.584 / 4.684 / 4.933 | 5.010 | 0 / 0 |

Both trials exceeded the 2.667 ms half-period p99.9 target. For comparison,
the idle trial with the same block and packet sizes and a 1 ms batch
timeout had 6.202 ms read-to-playback p99.9 and 386 full-period overruns.
These are single-host fixture measurements. The VM and physical interface
gates remain open.

To reproduce with this benchmark version, make a temporary copy of
`s7net/tests/fixtures/local_audio_loop.s7diagram`. On all four network
boundaries remove `max_frames_per_packet` and set `max_batch_latency_ms`
to 5. The frame elements then use their 128-frame default. The benchmark
overrides an explicit packet size to match the selected capture block.
Run the command above on the temporary diagram with `--measure 256`.

In a follow-up, the WebSocket frame producer woke the socket sender only
when publication sealed a packet. The batching timer still sends short
tails. Two trials per binary used the same idle 256-frame fixture and the
same 128-frame packet configuration above, in old/new/new/old order.
GNU time counted 1.78–1.79 million voluntary context switches per run
before the change and 0.52–0.53 million after it. Read-to-playback p99.9
was 5.653 and 4.864 ms before, and 4.688 and 4.764 ms after. Median
latency rose from 3.79 to 4.16 ms. Both new runs missed the 2.667 ms
half-period target.

The benchmark also accepts an explicit packet limit after the block size.
For example, `--measure 256 64` uses the original fixture with 256-frame
capture blocks and at most 64 frames per network packet. Its JSON reports
each direction's compiled packet limit, batch timeout, window and observed
packet count. Packet counts include warmup. Timing percentiles exclude it.

With the original 1 ms timeout and four packets of credit, an idle sweep
gave the following results. Each run sent 1,081,344 frames in each direction,
including warmup. The 128-frame return used more packets than its uplink,
so its timing cannot be interpreted as two full packets per block both ways.

| Packet limit (frames) | Uplink packets | Return packets | Read to playback p99.9 (ms) | Blocks over full period |
| ---: | ---: | ---: | ---: | ---: |
| 32 | 33,792 | 33,792 | 5.800 | 209 |
| 64 | 16,896 | 16,897 | 4.615 | 1 |
| 128 | 8,448 | 12,599 | 5.743 | 345 |

All three exceeded the 2.667 ms half-period target.

Under a concurrent 36 s G2 run, the 64-frame packet configuration reached
5.580 ms read-to-playback p99.9 and missed seven full periods. The two
streams counted 16,906 uplink and 16,919 return packets. The measurement
ran from 0.21 s to 23.80 s after activation, and G2 passed its recording
and reference checks.

### Timing investigation and deadline recovery, 2026-12-10

The benchmark now timestamps the first host graph commit after each capture.
`read_to_first_commit` includes the send phase, the peer work and transport
needed for the first return, and the first receive-side step.
`first_commit_to_playback` includes any waits for later packets, the remaining
receive-side steps and the final playback write. The two durations sum to
the existing read-to-playback duration **per block**. Compute each percentile
from its own distribution. The PCM16-LE digest includes the warmup and is
computed after the timed run.

On the original transport, the 128-frame run sent 4,224 uplink packets but
returned 7,663 packets at the same 128-frame limit. Its median times were
1.836 ms to the first commit and 1.256 ms from there to playback. Partial
packets can leave the last samples waiting for a batch timer even when the
next capture block is ready. The Fedora host used the HPET clocksource.
The frame publisher now reads the monotonic clock once per append iteration
for batching and deadlines and refreshes it before retrying. A socket
receive with buffered data and no caller deadline completes without a
clock read. Strict capture-block deadlines still apply on both boundaries.

Review against [proposed ADR-031](../../doc/S7_Architectural_Decisions.md#adr-031)
found the same-rate path admits one backend and device, checks negotiated
descriptors and session/clock identity, arms playback before capture, and
preserves the accepted prefix on short writes. The network deadline begins
when the capture read returns. This makes startup and ordinary blocks
separately testable. A strict deadline miss reopens L1 under the recorded
decision. An explicit concealment element also needs a way to receive a
late-block indication while the device is still running. Today the strict
receive boundary throws and the duplex owner stops both streams before a
downstream element can act. The choice of buffering and its added sample
delay affects that interface.

The strict stall regression now exercises an operator restart after both
blocked uplink and stalled return. It checks the original deadline fault,
zero accepted playback and the final emergency-output count. It then checks
that scalar recovery refuses the frame stream, replaces both graph parts
on the same endpoints using two fresh stream IDs and reopens the duplex
session. The failed capture has a distinguishable first sample. All 513
samples of the replacement run, including the final tail, must match
AU03's independent equalizer calculation. This verifies a fresh graph and
new stream identities. Keeping a stream ID across a coordinated segment
change still needs a control operation carrying the agreed segment and
sequence boundary. The regression covers one replacement per fault.
Closed producers retain their sealed prefixes and terminal records for
peers. Repeated restarts on a long-lived endpoint also need an explicit
retirement policy for abandoned streams within its frame-buffer budget.
[Frame recovery contract](FRAME_TRANSPORT.md)

For a split timing run, build `s7net_audio_loop_peer_smoke` at the same
revision on both machines. Supply the same diagram, block size and packet
limit, the capture host's reachable numeric address, and a credential
directory on each machine containing its own node certificate/key and the
shared CA certificate. The role names are `s7_runtime_node` on the capture
host and `s7_runtime_node_b` on the peer. The certificate identities must
match the diagram. Start the capture host first.

```sh
# On the capture host
build-release/s7net/s7net_audio_loop_peer_smoke s7net/tests/fixtures/local_audio_loop.s7diagram \
    --measure 256 64 --host "$capture_address" 19201 "$host_certs"
# On the equalizer peer
build-release/s7net/s7net_audio_loop_peer_smoke s7net/tests/fixtures/local_audio_loop.s7diagram \
    --measure 256 64 --peer "$capture_address" 19201 "$peer_certs"
```

The capture host measures the complete round trip on its own monotonic
clock. Use `--strict` in place of `--measure` to stop at the first missed
deadline, including startup. For a one-process loopback run omit the role,
address, port and credential directory.

For ten minutes of timing measurements, pass `--measure-soak` on both
machines. To record each capture wait, set `S7_TEST_CAPTURE_TRACE` to a
CSV path on the capture host. Each row gives the zero-based block index
and four signed offsets from the block's scheduled capture time in
nanoseconds. The timestamps bracket the pacing wait, capture read and
playback completion. A negative entry offset records time available to
wait. The fixture buffers the trace in memory and writes it after the run,
including on a strict stop. An empty playback column indicates that the
block did not complete playback.

Two processes on the same Fedora 45 host produced the following results
at 48 kHz. Each row uses the original diagram with a packet limit equal to
the capture block, a four-packet window and a 1 ms batch timeout. G2 ran
in two additional processes throughout each loaded measurement. All PCM
digests matched the independent AU03 difference-equation reference for
the 997 Hz input.

| Frames | Half period (ms) | Idle p99.9 (ms) | Idle blocks over full period | G2 p99.9 (ms) | G2 blocks over full period |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 64 | 0.667 | 1.170 | 0 | 1.204 | 1 |
| 128 | 1.333 | 4.052 | 15 | 3.897 | 17 |
| 256 | 2.667 | 4.232 | 1 | 5.497 | 6 |

Strict one-process checks on the same configuration stopped at the return
boundary on all three sizes. At 64 and 128 frames the first block missed
its deadline. At 256 frames the host accepted 252,416 playback frames
before the miss and submitted none of the next 256. Startup preparation
alone cannot explain the 256-frame failure.

At 256 capture frames, two 128-frame packets per block with a 5 ms
batch timeout and four packets of credit lowered the idle median to
1.794 ms. The p99.9 was 2.982 ms idle and 6.353 ms under G2. With
32-frame packets and 32 packets of credit, p99.9 was 4.611 ms idle and
5.827 ms under G2. Neither profile satisfies L5 on this host.

**H0 remains open.** Reopen the L1 lockstep decision before implementing
the L2 concealment path. The first alternative in the decision record is
a pipelined return with explicit causal memory and declared sample delay.
Keep the strict fault and accepted-prefix checks as comparison cases.
The Fedora VM was unreachable at its documented SSH address during this
run. Two-process results above use loopback on one host.
[Machine-readable results and workload](performance/local_audio_loop_2026-12-10.json)

### Buffered return prototype (2026-12-10)

The saved two-node diagram declares `latency_samples = 256` on
`return_receive`. At 48 kHz the playback signal is shifted by exactly
5.333 ms of model time. Capture owns the clock, and the equalizer peer
requires a real uplink frame to advance. The first 256 host ticks emit
silence, followed by the equalizer's first output on tick 256 (zero-based).
The source uses the ordered receive queue. Both streams use
64-frame packets, a 1 ms batch timeout and a 16-packet window.
[Saved diagram](../s7net/tests/fixtures/buffered_audio_loop.s7diagram)

The finite-input test clocks 256 additional ticks and verifies the
entire 513-frame EQ response against AU03's independent difference equation.
The stalled-peer tests check the accepted playback prefix, the latched
deadline fault and clean restart with fresh stream IDs. The prototype uses
the existing audio-host schedule and wire format. Admission of general
feedback cycles through a delayed stream and L2 concealment remain open.
[Frame source contract](FRAME_ELEMENTS.md#ports-and-settings)

Two native processes exchanged mono I16 frames over loopback mTLS. Each row
covers 4,096 capture blocks after 128 warmup blocks. Service time starts at
the current capture read and ends at playback acceptance. Source age starts
at the capture read that supplied the last sample in that playback block.
The zero-delay control uses the same packet size, window, EQ and device
block as the buffered 256-frame case. G2 ran in two additional processes
throughout each loaded trial.

| Capture frames | Delay frames | Idle service p99.9 (ms) | G2 service p99.9 (ms) | Idle / G2 service blocks over period | Idle / G2 source age p99.9 (ms) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 64 | 256 | 0.788 | 0.642 | 0 / 0 | 6.168 / 6.030 |
| 128 | 256 | 6.861 | 2.330 | 109 / 3 | 12.836 / 8.147 |
| 256 | 256 | 2.067 | 2.478 | 0 / 0 | 7.402 / 7.809 |
| 256 | 0 | 4.691 | 6.431 | 2 / 18 | 4.691 / 6.431 |

At 256 capture frames, buffering brought p99.9 block service below the
2.667 ms half-period target on both runs. The signal itself arrived later
than in the zero-delay control. The 128-frame profile exceeded a full
period on 109 idle blocks and three loaded blocks. The original L5
round-trip target remains unmet.

Strict one-process runs stopped at all three sizes. At 64 frames, the
uplink missed the first block deadline. At 128, the graph completed the
first block but playback timed out before accepting it. At 256, playback
accepted 230,656 frames before a return deadline miss. These runs exercised
synthetic duplex on one host. H0 still needs a repeatable strict profile,
separate limits for service time and source age, host-to-VM measurements
and physical capture-to-playback latency.
[Machine-readable results and reproduction commands](performance/buffered_audio_loop_2026-12-10.json)

### Strict startup and return deadlines (2026-12-10)

Opening the host frame streams on the first graph tick put their pool
reservations inside the first device deadline. In a one-process baseline,
the 64-frame uplink expired before publishing any samples. At 128 frames,
the first commit took 3.372 ms against a 2.667 ms period. The device
accepted no playback. The 256-frame baseline completed that run.

The duplex owner now opens both frame streams at execution start before
arming playback and starting capture. Startup silence, sample counts and
strict deadlines still start at the same graph and device events. A
regression check inspects both streams at playback start and requires
zero transferred elements.

| Capture frames | One process, idle | Two processes, idle | Two processes, G2 | Two-process G2 p99.9 service / source age |
| ---: | --- | --- | --- | ---: |
| 64 | Completed | Completed | Completed | 0.675 / 6.091 ms |
| 128 | Completed | Completed | Completed | 1.216 / 6.538 ms |
| 256 | Miss at block 477 | Miss at block 2,307 | Miss at block 772 | Incomplete |

Each trial enforced deadlines during warmup and attempted 4,096 measured
blocks. All six completed trials matched the independent PCM digest.
The loaded 256-frame host committed 224 frames of the failed block and
submitted none of it to playback. In the two-process trials, 128 capture
frames met the 1.333 ms half-period threshold for *block service* both idle
and under G2. Its loaded source age was 6.538 ms.

In a subsequent strict two-process run, the 256-frame host stopped at
block 4,061. Its first return read for that block found the queue empty
and entered the wait. When the reader checked the deadline again, 256
frames were queued and the deadline had expired. By the time the host
reported the stop, 320 frames were queued. These observations narrow the
miss to the wait for return data and the reader's resumption. Distinguishing
late arrival from late resumption requires timestamps at packet admission
and at the return from the wait.

The 128-frame candidate also ran with `--strict-soak` on both processes,
which requests ten measured minutes after warmup. On the idle host it
stopped after 1,843,328 accepted frames (38.4 seconds of audio). The
uplink published 64 of the next 128 frames before its deadline expired.
The return still held 256 frames at stop. A deeper return buffer alone
cannot address this uplink failure. The documented Fedora VM also timed
out on SSH. **H0 remains open** pending sustained strict timing, VM and
physical duplex evidence. [Strict traces and commands](performance/strict_audio_startup_2026-12-10.json)

### Uplink publishing and return wakeup experiment (2026-12-10)

The capture-host harness accepts `--batch` and `--trace` before the optional
`--host` or `--peer` arguments. With `--batch`, the uplink sink still reads
its wired inputs at each scalar graph evaluation. It collects the interleaved
channel values in preallocated storage and calls the transport at the packet
limit or the end of the current capture read, including short final reads.
The local gather uses the capture block’s time budget. The transport batch
timer starts on submission. A failed graph abandons its staged suffix, and
the sealed prefix stays available to the peer. The experiment uses 128-frame capture reads, 64-frame packets,
and 256 frames of declared return delay. Ordinary diagrams use per-frame
publishing.

In this December 10 trial, `--trace` enabled a 1,024-event host ring protected by the transport
table mutex. The publish interval spans call entry to lock acquisition.
Packet seal and admission events identify the range of stream frames. A
receive-wait event spans entry to the condition-variable wait through mutex
reacquisition, with the requested frame and the number buffered on wake.
A failed receive also records when it entered the transport and first acquired
the mutex. The ring retains earlier admissions for buffered frames. Duplicate
packets add no admission event. On a strict stop the harness
reports the recent events relative to the failed capture read, the actual
deadline and a digest of all accepted playback frames. The performance
comparison runs with tracing off; separate traced trials diagnose misses.

| Host load | Uplink frames per call | Current block service p99.9 (ms) | Source age p99.9 (ms) | Audio accepted before first strict miss (s) |
| --- | ---: | ---: | ---: | ---: |
| Idle | 1 | 1.661 | 7.772 | 26.219 |
| Idle | 64 | 0.430 | 5.857 | 242.984 |
| G2 | 1 | 1.332 | 6.669 | 46.240 |
| G2 | 64 | 0.824 | 6.258 | 70.259 |

The timing columns use 4,096 measured capture blocks after 128 warmup
blocks, with one separate strict ten-minute attempt per row. Each attempt
stopped at the return boundary. The G2 consumer advanced over every loaded
trial. Time to first miss varied between runs; these four observations do
not establish a failure rate. In the traced idle failures the batched host
entered publish twice in the failing block versus 128 times in the scalar
case. In both cases the failed receive found frames queued and the read
deadline already expired without entering a data wait.

A further batched strict run captured an empty-queue wait for return frame
567,936. Relative to the capture read, the host entered the receive call at
1.000 ms, acquired the mutex at 1.002 ms and began waiting at 1.006 ms.
The packet containing that exact frame entered the ordered queue at 2.038 ms.
The deadline was 2.668 ms. By the time the wait returned with the mutex at
3.023 ms, the deadline had passed by 0.355 ms. Admission preceded the
deadline by 0.630 ms, and admission to reader resumption took 0.985 ms.
The run stopped with 568,192 playback frames accepted. All completed outputs
and every stopped trial's accepted prefix matched the independent EQ reference.

Keep batching opt-in. The next timing experiment should measure the
intervals from admission to notification, mutex release, reader scheduling
and mutex reacquisition. This one miss establishes a late return from the
wait with data already available; attributing the delay to the scheduler or
to a particular mutex owner requires those additional measurements.
[Raw event traces, trial settings and PCM digests](performance/uplink_batch_2026-12-10.json)

### H0 deadline code review (2026-12-10)

The strict two-process test drives capture with a synthetic clock and copies
playback into memory. A failure records a missed S7 graph deadline before
submission to playback. The run does not open a PipeWire stream.

Two Release reproductions used Linux task-switch records synchronized to
the host capture and transport timestamps. Both used 128-frame capture,
64-frame packets, batched uplink and the saved 256-frame return delay.

- After 627,328 accepted frames, the packet covering the failed read had
  already been admitted 4.047 ms before capture returned. The kernel
  preempted the graph thread from +0.499 to +2.595 ms and again from +2.604
  to +2.699 ms, across the +2.674 ms deadline. The read began at +2.705 ms
  and acquired the endpoint mutex in 0.978 µs. Playback depended on the
  graph thread getting CPU time even with the required samples queued.
- After 7,311,360 accepted frames, an earlier read in the same block waited
  from +0.297 to +2.446 ms. Its packet was admitted at +2.427 ms. The graph
  then processed 56 frames from that packet. With 72 frames still buffered,
  the next scalar read started 4.4 µs before the deadline and acquired the
  endpoint mutex 6.3 µs after it. The final lock acquisition crossed the
  deadline, but most of this block's budget had gone to waiting for data.

The return element calls the transport once per frame. Each call takes the
endpoint table mutex and the frame source mutex. The I/O thread shares the
table mutex for packet admission and outbound write scheduling. A bounded
per-stream packet handoff would let the graph consume consecutive frames
locally while preserving causal step order, ordered faults and the exact
consumed prefix. Playback would still need enough completed audio queued
to cover graph-thread scheduling delays. The two traces identify different
immediate causes and do not establish a failure rate.
[Correlated graph and scheduler events](performance/h0_scheduler_review_2026-12-10.json)

### Packet reads on the socket graph path (2026-12-10)

A WebSocket frame consumer now decodes the next admitted packet into a
bounded native buffer. The graph thread reads consecutive frames from it
without taking the endpoint or source mutex. It checks its block deadline
and publishes one atomic consumption position per frame. A concurrent
stream fault or close stops that cursor. The endpoint reconciles the exact
prefix on refill, ingress, status, fault, close or ACK processing. The
producer receives credit only for consumed packets. The per-frame graph
step, channel order, event offsets and segment-start indication are preserved.

The I/O pump obtains the next outbound message under the table mutex and
releases it before copying frame bytes or starting the socket write. The
receive-paced peer also snapshots pending activation and pacing together,
releases retired devices on a graph change and publishes retry metadata on
change. The device block deadline still applies to the complete graph run
and playback handoff.

With 128-frame capture, 64-frame packets and the 256-frame return delay,
the separate-process idle timing run completed 4,096 measured blocks with
read-to-playback p50 0.085 ms, p99 0.144 ms and p99.9 0.271 ms. The strict
ten-minute trial stopped at 14,944,512 accepted frames (311.344 s). Capture
had returned 2.657 ms late relative to its schedule. Within that block the
failed receive entered the table at +4.494 ms, after the +2.672 ms deadline,
and acquired it in 1.886 µs with 97 frames buffered. The trace does not
attribute the intervening delay to a specific thread or mutex owner.
Both PCM digests matched the independent EQ reference for their full accepted
prefix. H0 timing qualification remains open.
[Settings, packet timestamps and PCM evidence](performance/h0_packet_reader_2026-12-10.json)

### Packet handoff on the receive-paced EQ peer (2026-12-10)

The receive-paced service waits for its input outside the graph mutex.
It caches the stream handle for one graph generation and checks the generation and sample position after the wait. When
the pacing source and a frame sink are the graph's only network boundaries,
the service evaluates up to 64 samples already present in the front packet.
Each frame from the model-rate pacing input advances one model tick. The
compiled scheduler runs the rate domains due at that tick. The sink appends
one output per evaluation of its own domain and submits at the packet limit,
batch latency limit, or end of the burst. A
scheduled activation or a service stop can shorten the burst.

On the deployed duplex host the validated two-phase capture owner also
groups its uplink writes at packet and capture-read boundaries. A sink
outside a capture or receive burst still publishes its current frame.

The graph thread owns the decoded packet and its read cursor. The atomic
delivered position arbitrates a concurrent close or fault at a single frame
boundary. Acknowledgements cover fully consumed packets. In-memory delivery
uses the same reader and can return credit as soon as the last frame is
consumed. Buffer views share immutable bytes. Only the final release returns
a slot to the pool. A release wakes one allocator when any are waiting. Disk-backed frame producers wait
for a durable sequence range before sealing a packet, while the endpoint
continues serving other streams.

The ordinary scalar protocol also supports one-element explicit timestamps,
retry after a failed graph step and streams that can reopen after recovery.
Its socket sender wakes the I/O pump when a packet seals. Bound scalar reads
and writes still serialize through the endpoint table. The H0 fixture uses
frame streams in both directions.

The GStreamer 1.28.9 IIR equalizer takes its band lock twice per input buffer,
then runs the sample loop after releasing that lock. Its streaming pad still
serializes buffer delivery. A queue dequeues under its own lock and releases
it before calling downstream. The audio ring advances an atomic segment counter
and signals a waiting thread when needed. [Equalizer](https://github.com/GStreamer/gstreamer/blob/1.28.9/subprojects/gst-plugins-good/gst/equalizer/gstiirequalizer.c#L824-L867) · [Pad delivery](https://github.com/GStreamer/gstreamer/blob/1.28.9/subprojects/gstreamer/gst/gstpad.c#L4542-L4605) · [Queue handoff](https://github.com/GStreamer/gstreamer/blob/1.28.9/subprojects/gstreamer/plugins/elements/gstqueue.c#L1441-L1475) · [Audio ring](https://github.com/GStreamer/gstreamer/blob/1.28.9/subprojects/gst-plugins-base/gst-libs/gst/audio/gstaudioringbuffer.c#L2229-L2247)

FFmpeg 9.0.2 queues an audio frame on a filter link and marks the consumer
ready. The graph scheduler selects a ready filter to run. Its biquad filter
can reuse a writable frame and gives each channel job its own filter history
and the frame's sample count. S7 can keep its compiled causal order while
using the same distinction between buffer handoff and sample evaluation.
[Frame handoff](https://github.com/FFmpeg/FFmpeg/blob/n9.0.2/libavfilter/avfilter.c#L1111-L1117) · [Scheduler](https://github.com/FFmpeg/FFmpeg/blob/n9.0.2/libavfilter/avfiltergraph.c#L1616-L1633) · [Channel processing](https://github.com/FFmpeg/FFmpeg/blob/n9.0.2/libavfilter/af_biquads.c#L1240-L1265)

A receive-paced embedded node can have slower or faster domains joined by
resamplers. With 17 input samples, numbered 0 through 16 at 48 kHz,
the last admitted model time is 16/48,000 s. A 16 kHz sink emits six samples
through that time and a 96 kHz sink emits 33. The regression compares each
one to a scalar reference driven by the input samples due at its own time.
The distributed static planner separately admits one rate domain. Extending
that planner requires a cross-node schedule and credit bounds for each rate.
[Distributed schedule contract](DISTRIBUTED_CAUSAL_SCHEDULE.md)

On this host the GStreamer equalizer plugin processed 540,672 mono samples
at 48 kHz with a nonzero band gain. For buffers of 64, 128 and 256 samples,
a GLib mutex interposer counted 16,896, 8,448 and 4,224 acquisitions from
the EQ streaming thread's two band-lock sites. Pipeline setup, pads, devices
and network transport are outside those counts. FFmpeg's single-threaded
48 kHz biquad produced identical PCM hashes with the same three input frame
sizes. These offline checks isolate filter and buffer behavior.

On the instrumented 540,672-frame S7 EQ run, the peer stepping thread
acquired the publish mutex 8,448 times, the graph mutex 8,449 times and
the service-state mutex 8,449 times. The corresponding earlier counts were
540,672, 540,673 and 540,674. These are acquisitions at those call sites.
The transport also synchronizes packet admission, credit and recycling.

The first packet-handoff revision completed the ten-minute strict synthetic
profile on the ordinary Linux scheduler. All 28,816,384 playback frames,
including warmup, matched the independent reference. Read-to-playback
p99.9 was 0.621 ms and the maximum was 1.824 ms. The separate interval
from scheduled capture to playback reached 6.470 ms. With the follow-up
reader and writer changes, the same strict profile stopped after 9,673,088
accepted frames (201.523 s). Its complete prefix matched. The needed packet
had been admitted 4.511 ms before the failing capture read. At the deadline
check 136 frames were buffered. The read entered the table 2.006 µs after
the deadline and acquired its mutex in 0.978 µs. The trace locates the miss
but does not identify the cause of the preceding delay. [Trial data and reference checks](performance/h0_packet_handoff_2026-12-10.json)

In a separate run of the follow-up revision, only the synthetic capture
host's graph thread ran with Linux round-robin priority 1. The host socket
workers and all peer threads retained ordinary scheduling. The full
ten minutes passed with the same 28,816,384-frame digest. Read-to-playback
p99.9 was 0.355 ms and the maximum was 1.206 ms. Source-to-playback p99.9
was 6.125 ms, including the declared return delay. These are synthetic
loopback trials; repeatability under load and physical duplex latency remain open.

### Physical LAN peer on win.alhome (2026-12-11)

The capture/playback fixture ran on `al1` over Wi-Fi. The EQ ran natively
on `win.alhome` (Fedora 45), whose route back to the host used Ethernet.
Both used ordinary scheduling, 48 kHz, 128-frame capture blocks and
64-frame packets. Each strict ten-minute trial stopped during warmup.
The first accepted 12,800 playback frames (267 ms), the second 512
(10.7 ms). Both accepted prefixes matched the independent PCM reference.

At each miss the host acquired the return read mutex in under 2 µs,
then waited for the next return frame until its deadline with zero frames
buffered. The host trace cannot distinguish uplink delay, EQ peer
scheduling and return transit. The next measurement needs timestamps
at peer packet receipt and return send to separate those intervals.
Physical duplex latency remains unmeasured because the fixture synthesizes
capture and playback. [Trial data](performance/h0_physical_lan_2026-12-11.json)

#### Matched packet captures on the physical LAN

A third strict trial stopped at return frame 4544 after accepting 4,736
playback frames. Header captures on the peer Ethernet and host Wi-Fi
interfaces each recorded 310 packets with zero kernel capture drops.
The data connection carried 76 separate 238-byte return data segments of
64 frames each. Matching TCP sequence ranges identified return packets
71 and 72, starting at frames 4480 and 4544. Their spacing grew from
0.350 ms at peer egress to 6.923 ms at host ingress. The extra 6.573 ms
between capture points follows from differences measured on each host's
own clock. It does not require synchronized clocks.

The host admitted frame 4480 at 3.811 ms before the failing capture read.
The next packet was due 2.672 ms after that read. This left 6.483 ms
between the previous admission and the deadline. The EQ had already
produced the next packet. The return path stretched its arrival spacing
beyond the available headroom. The captures do not distinguish the AP,
radio, drivers or host receive scheduling within that interval.

Two short strict trials tested additional headroom. At 1,024 frames
of return delay (21.33 ms) and the original 16-packet window, the uplink
hit its publish deadline after 1,024 playback frames. With the window
raised to 64 packets on both streams, playback reached 281,728 frames
(5.87 s) before a return deadline miss. All three accepted prefixes
matched the independent EQ reference with the corresponding startup
delay. A larger fixed buffer alone has yet to qualify this path.
[Packet timings and headroom trials](performance/h0_physical_lan_2026-12-11.json)

#### Strict ten-minute physical LAN profile

Frame replay and receive pools now reserve each slot against the stream's
declared packet size. Previously, opening a 192-packet send and receive
window for 64-frame mono I16 audio exceeded the 64 MiB node budget. Each
receive slot reserved 256 KiB for at most 128 bytes of samples. The new
accounting keeps the same budget and admits the wider windows.

The [LAN fixture](../s7net/tests/fixtures/lan_audio_loop.s7diagram) uses
256-frame capture blocks at 48 kHz, up to 256 frames per packet, 256
packets of credit per stream and an explicit return delay of 12,288 frames
(256 ms). The EQ advances one causal graph step per input sample. The
peer's 64-step service slices produced four return packets per capture
block in the measured run. The shorter loopback fixture retains its own
delay and block size.

On `al1` and `win.alhome` the strict synthetic run completed ten minutes
on ordinary scheduling, with host Wi-Fi power saving enabled. All
28,832,768 rendered mono frames, including warmup and the declared startup
silence, matched the independent reference. Scheduled capture to playback
peaked at 2.410 ms within a 5.333 ms period. Source capture to playback
was 257.055 ms at p99.9. At 128-frame capture and 64-frame packets,
128 ms and 256 ms of return delay still produced strict misses. Both
the capture size and packet limit changed in the passing trial, so it
does not isolate either change.

To repeat, use the LAN fixture on both hosts with
`--strict-soak 256 256 --batch --trace`, followed on the capture host
by `--host <host-LAN-IP> <port> <host-cert-dir>` and on the EQ peer by
`--peer <host-LAN-IP> <port> <peer-cert-dir>`. Both processes must exit
successfully. Compare the rendered PCM digest including the 12,288-frame
delay. This qualifies one buffered synthetic run. Interactive latency,
repeatability under load, physical duplex and recovery remain open.
[Trials, latency distributions and PCM checks](performance/h0_lan_window_2026-12-11.json)

#### Reconnect credit and completed-playback deadlines (2026-12-11)

The socket transport now sends outstanding consumption credit on a replacement
route to the same producer even when RESUME requests no replay. At most one
cumulative ACK per stream occupies the connection's write FIFO at a time.
The capture benchmark checks scheduled capture through completed playback on
every block, including warmup. A late final write retains its accepted prefix
and ends the run with a timeout.

Both endpoints can retain 16,384 frame events with `--trace`. On failure, match
the stream and frame range across admission, sealing, socket enqueue and local
write completion. Enqueue records the socket queue and replay-log depths.
Compare durations on each endpoint's own clock. The receiver can admit a packet
later than the sender's local write completion for several reasons, including
TCP buffering and scheduling of the receiver.

On ordinary scheduling, the 128-frame capture / 64-frame packet run stopped
after 142,848 accepted frames. The failing read returned 3.054 ms after scheduled
capture, already beyond the 2.667 ms period. Playback completed at 3.276 ms
with 12,096 return frames still buffered. Under the earlier read-relative check
this block would have had a fresh period to finish.

With 256-frame capture and packet limits, the ordinary-scheduler run stopped
after 4,432,640 accepted frames (92.35 s). At the return deadline, the host
needed frame 4,420,416. The EQ peer completed that packet's local socket write
51.216 µs after the preceding return packet's write. At the host, 125.423 ms
elapsed from admission of the preceding packet to the missing packet's deadline.
The peer's write FIFO held a single entry at enqueue for the missing packet.
This separates the gap from EQ computation and queuing in the peer's S7 writer.
The two application traces cannot isolate TCP, radio transit or host I/O-thread
scheduling within the remaining interval.

A further 128/64 trial with only the capture graph thread at round-robin
priority 1 stopped after 9,909,760 accepted frames (206.45 s). The host
completed socket writes for adjacent uplink packets beginning at frames
9,897,408 and 9,897,472 just 2.693 ms apart. The EQ peer admitted them
318.365 ms apart. Its application took 0.423 ms from admission of the
needed packet through completion of the return socket write. The final host
TCP sample on the data connection showed a 51,516-byte send queue, RTO
backoff, a one-segment congestion window and 35 segments marked lost by TCP.
These measurements locate this stall before peer processing. They do not
establish which link or driver caused the TCP loss indication. Every
accepted PCM prefix in the three trials matched the independent reference.
[Matched events, TCP samples and reference digests](performance/h0_ack_deadline_2026-12-11.json)

### QUIC capture pacing on the physical LAN (2026-12-11)

With eight CPU load workers on the capture host, the synthetic 48 kHz
loop through `win.alhome` completed ten minutes using 256-frame blocks
and a 12,288-frame return delay. All 28,832,768 rendered samples matched
the independent reference. Six blocks exceeded the 5.333 ms scheduled
playback deadline. Four were already over budget when the capture wait
returned. Median wake lateness in each quarter stayed between 62 and
64 µs. The worst wake returned 9.325 ms late, followed by 4.059 ms and
0.065 ms on the next two blocks.

Two short loaded trials with the host main thread at round-robin priority
1 kept maximum wake lateness below 40 µs and met every playback deadline.
Two ordinary-scheduling trials substituting an absolute Linux monotonic
timer reached 4.475 ms and 6.762 ms. These tests exercise synthetic
capture and buffered playback. Device-clock drift, physical latency and
phase accuracy require measurements at the audio device.
[Capture wait trials and PCM reference checks](performance/h0_quic_capture_wait_2026-12-11.json)

### BOMGE physical duplex over QUIC (2026-12-11)

The capture host ran the production PortAudio duplex provider on the BOMGE at
48 kHz. A bench adapter emitted one low-level marker per second on the left
output. The left input fed the S7 graph. The right output played the EQ result
and the right input recorded its cable return. Subtracting the two capture
positions measures physical delay on one sample clock, including the return
buffer and analog recapture. Every submitted EQ sample in all thirteen S7
trials matched an independent calculation on the recorded input.

| Strict trial | Physical marker delay | Result |
| --- | --- | --- |
| Local EQ, eight host CPU workers, 256-frame blocks, 512-frame return delay | 45.917 ms | 22.5 s passed |
| LAN EQ, idle host, 256-frame blocks, 2,048-frame return delay | 83.250 ms | 22.5 s passed |
| LAN EQ, loaded host, 256-frame blocks, 4,096-frame return delay | 125.917 ms | Return deadline missed at 14.51 s. Adjacent return packets were admitted 105.567 ms apart. |
| LAN EQ, loaded host, 256-frame blocks, 8,192-frame return delay | 211.229 ms at all 600 markers | Ten minutes passed with 28,832,768 playback frames including warmup. |
| Same LAN setup, fresh run | 211.250 → 209.792 → 208.333 ms | Two 70-frame decreases followed by 454 markers at the last value. Return deadline missed at 589.75 s. |

The long runs used round-robin priority 1 for the capture graph owner and
device callback. Both reported zero emergency playback frames. The repeat
needed return frame 28,300,096 and had zero frames buffered at the deadline.
The nearest independent host and peer traces establish the missing return.
They cannot assign the delay to a specific network hop.

A direct PortAudio control ran both physical channels for ten minutes under
the same CPU load with F32 application samples. All 28,800,000 frames
completed with zero callback flags. Of 599 alternating markers, 558 had
an offset of 848 frames, 24 had 804 frames and 17 had 760 frames. The two
44-frame decreases appeared with S7 and the network absent. The transfers
alone cannot identify the component that changed the offset.

In a separate fault injection the host stopped after 183,808 submitted frames
when the EQ peer was paused for half a second. On resumption a QUIC write
exception escaped the peer's posted Asio pump and terminated the process
with SIGABRT. A fresh host and peer completed 1,081,344 frames with matching
PCM. Coordinated recovery within a running session remains open.
[Physical sweep, equalizer checks and peer backtrace](performance/h0_bomge_duplex_2026-12-11.json)

### QUIC transport and host deadline fixes on the BOMGE duplex loop

The physical test exposed three independent costs. The receive-paced peer
split a 256-frame input packet into four 64-frame handoffs. It now processes
the available causal prefix of the current packet, checking for interruption
at each graph step. Each output still applies its own packet and time limits,
including after a rate change.

OpenSSL's implicit QUIC event handling emitted separate UDP datagrams while
the HTTP/3 layer was submitting parts of the same message. The I/O thread
now queues messages, advances each connection inside its error handler and
flushes QUIC after a batch. Matched captures at both interfaces counted
17,070 host datagrams for approximately 3,044 audio blocks before this
change and 1,166 for approximately 728 afterwards. Wi-Fi still introduced
measurable delay. In the second capture two audio-sized return datagrams
left peer Ethernet 4.314 ms apart and arrived at host Wi-Fi 47.977 ms apart.
These are differences between intervals measured separately on each host.

A distinct uplink failure occurred with all 8,192 return frames buffered.
The real-time graph owner spent 5.531 ms acquiring the stream-table lock
while its block deadline was 5.333 ms. The Linux stream table now requests
priority inheritance so an ordinary transport thread holding the lock can
finish while a higher-priority device thread waits. The acquisition stays at
the packet boundary.

At the same 8,192-frame return delay, the first run with priority inheritance
completed all 28,832,768 frames under host CPU load. The recorded EQ output
matched the independent reference sample for sample. The physical delay
decreased in steps from 211.271 to 205.313 ms. The repeat stopped after
16,456,192 frames (342.837 s) when the duplex device reported lost continuity.
At shutdown the return still held 8,192 frames and the uplink send log was
empty. Every submitted sample matched and the device submitted zero emergency
frames. On this build, pausing the peer for 500 ms produced a strict host
deadline fault and an orderly benchmark failure on the peer. Fresh processes
then completed 1,081,344 frames with matching PCM.

The BOMGE USB Audio Class descriptors identify playback clock source 13
as synchronized to USB start-of-frame and capture clock source 15 as an
internal programmable clock. The physical marker offset changed even in the
direct PortAudio control. A shared application duplex session on this
interface therefore provides insufficient evidence of analog phase stability.

With the PortAudio latency request increased to 1,024 frames, direct ALSA
completed a ten-minute run alongside the release tests with zero callback
flags and exact PCM. Physical marker delay decreased from 227.250 to
224.333 ms. Through a process-local PipeWire route to the same cabled ports,
the short run completed with exact PCM and 268.271–268.292 ms measured
delay. The operator disconnected the interface during the long PipeWire
run, ending that trial before qualification.
[Recorded hardware and QUIC results](performance/h0_bomge_quic_fixes_2026-12-11.json)
