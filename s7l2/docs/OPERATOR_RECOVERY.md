# Operator recovery for distributed S7 graphs (0.2.0)

What to do when a deployed diagram fails, in one place. The rules come from
the [control protocol](../../doc/S7_Control_Protocol_MVP.md), the
[wire protocol](../../doc/S7_Network_Wire_Protocol_v1.md) (section 12.1,
items 2 and 3), the [Net element contract](../../doc/S7_Net_Element_Contract.md)
and ADR-029. The scenarios were run with `tools/run_g2_audio_demo.py failure`
([G2 audio chain, section 5](G2_AUDIO_CHAIN.md#5-failure-and-recovery-2026-11-29)),
on one host.

**What S7 guarantees:** a stream is lossless and in order while both nodes run,
across dropped connections. A fault is reported, never hidden: a missing value
faults the stream (`UNDERRUN`) instead of being invented, and a retried step
keeps one value per committed step. **What it does not:** deployment across
nodes is not atomic, packets already sent are not recalled, and a crashed
process loses its stream state.

## Commands

The Studio certificate authorizes changes; read-only commands need only TLS.
`tls` is `--cert <pem> --key <pem> --ca <pem>`.

| Command | Shows or does |
| --- | --- |
| `s7ctl info <url> tls` | the node: identity, clock, pacing, `causal_schedule_versions` |
| `s7ctl streams <url> tls` | every stream: `state`, `fault`, positions, `replayed`, `lost_resumes`, `recent_faults` (kept across recovery), and `execution` (inexact retries) |
| `s7ctl deployments <url> tls` | the active revision and the deployment history: `committed`, `aborted`, `restored`, `restore_failed`, with a message when something went wrong |
| `s7ctl config <url> tls` | the deployed diagram and its revision |
| `s7ctl recover <url> <stream_id> tls` | Clears a scalar stream fault and allows the node to resume stepping. The current frame endpoint returns `recovered: false`. |
| `s7ctl deploy <diagram> tls` | a new revision on every node of the diagram |

The node's log says the same in one line each: `runtime.execution.stopped=error`
(a step failed), `runtime.execution=resumed`,
`runtime.execution.retry_inexact elements=...`, `control.denied ...`,
`deployment.restore_failed ...`, `deployment.persist_failed ...`.

## Failures and what to do

| What happened | What you see | What to do | What is lost |
| --- | --- | --- | --- |
| Connection dropped or stalled, shorter than the consumer's `max_wait_ms` | `replayed` grows on the producer; no fault | Nothing | Nothing: the consumer RESUMEs and the producer replays |
| Path down longer than `max_wait_ms` | Consumer stream `UNDERRUN`; the consumer node stops stepping; the producer keeps producing into its send log | Restore the path, then `s7ctl recover <consumer> <stream>` | Nothing while the producer still holds the data: the recovered consumer RESUMEs from its position and the producer resends. What the producer no longer holds stays lost and counted (`lost_resumes`, `recent_faults`) |
| Consumer too slow or frozen | Producer stream `blocked`, then `SEND_LOG_OVERFLOW` after `max_block_ms`; often an `UNDERRUN` on the consumer too | Remove the cause, then `s7ctl recover` each faulted end (`s7ctl streams` on both nodes shows which) | Nothing, if every end recovers before data leaves the producer's log ([support matrix, section 4](DISTRIBUTED_SUPPORT_MATRIX_0.2.0.md#4-recovery-after-an-overflow-caused-by-a-faulted-consumer)) |
| Producer process crashed | Consumer `UNDERRUN` or `SEQUENCE_GAP` | Restart the node: it restores its deployment from its state directory at the same revision, and its sequence numbers jump past its reservation. Then either `s7ctl recover` the consumer, which accepts the gap and continues, or deploy a new revision for a clean start | The data the crashed process had not delivered; the gap stays reported |
| A step failed and is retried after `recover` | `runtime.execution.retry_inexact elements=...` when an element with private state had already stepped | Nothing for the streams: the retry reuses the values sent or received in the failed attempt (ADR-029 amendment). Judge whether the named elements' results may differ from an uninterrupted run | Nothing on the stream; the named elements' state advanced once more |
| A commit was not confirmed (network loss during deployment, or `PREPARE_TOKEN_INVALID` after a node restart) | Unclear whether the new revision runs | `s7ctl deployments` on every node: the active revision and digest show whether the commit took effect. Deploy again if not | Nothing: commits are idempotent, and a node runs its previous graph until it activates the new one |
| The node restarted but did not restore its deployment | `s7ctl deployments`: `restore_failed` with the reason; active revision 0; the node runs its startup schema | Fix the reason (a damaged or tampered `deployment.json` fails its digest), then deploy again | The deployment on that node until redeployed |
| A commit could not be saved | `s7ctl deployments`: `committed` with "not persisted, so not restored after a restart"; `deployment.persist_failed` in the log | The deployment runs. Fix the state directory (disk full, permissions), then deploy again, or it will not survive a restart | Nothing now; the deployment after a restart |
| A change is refused | `UNAUTHORIZED` or `CERTIFICATE_REQUIRED`; the node logs `control.denied` with the peer's certificate fingerprint | Use the Studio certificate the node is pinned to (`control.studio_certificate_sha256`, with the Studio key purpose) | Nothing |
| A connection reaches the wrong node | `identity mismatch` (deployment, data peers, Studio, the runtime client) | Correct the node's endpoint or certificate; a node is identified by `spiffe://s7/node/<uuid>`, not by its address | Nothing: nothing is sent to the wrong node |
| Studio's Run refuses a placed diagram | "NetSink '…' on node … is not deployed" | Deploy the diagram first; Run receives only from deployed producers | Nothing |

## Limits of this evidence

For the device-paced audio loop, a missed frame deadline stops the duplex
run. Inspect both nodes and preserve the transferred, committed, accepted
and emergency-output counts. To start a fresh run, give each explicit
boundary pair a new stream ID, deploy both updated graph parts and restart
capture with fresh processing state. This abandons the unplayed suffix of
the previous capture. [Loop restart regression](LOCAL_AUDIO_LOOP_DESIGN.md#timing-investigation-and-deadline-recovery-2026-12-10)

- The failure scenarios ran with both nodes on one host and, on 2026-11-30,
  with node B on a second host, a VM on the same machine
  ([results](G2_FAILURE_RESULTS_2026-11-30.json)), not on two physical hosts.
- Detection times are bounded by `max_wait_ms` plus what the consumer has
  buffered; recovery is an operator action, not automatic.
- Process crashes are detected, not recovered: the restarted node's
  restored deployment and a recovery or a new revision are the remedy.
