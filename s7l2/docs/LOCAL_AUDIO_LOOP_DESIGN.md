# Local audio loop: microphone → equalizer node → speakers

**Status:** design reviewed with the maintainer on 2026-11-29; decisions
L1–L6 are recorded in section 9 and supersede the recommendations in
sections 4–8 where they differ (notably L1: blocks at explicit network
boundaries, not a pipelined stream). Nothing here is implemented; it is
an input to 0.3.0 H0. The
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
    - the opt-in host → Fedora-45 VM loop at the chosen block size has
      more than 1 deadline miss in 10 minutes, or its block round trip p99
      (`STREAM_STATUS` latency of the two streams) exceeds the block
      period.

    Either reopens L1 for that topology; option A is then the first
    candidate.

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
    host ↔ Fedora-45 VM, under a G2-style load. Choose defaults where p99.9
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
