#!/usr/bin/env bash
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# Deploys one diagram across two s7runtime nodes over mTLS with s7ctl, checks
# that node B computes from node A's stream, then redeploys a changed diagram
# and checks that the stream continues without a fault; finally restarts the
# producer node, which restores its deployment, and recovers the stream.
#
# Usage: test_two_node_deployment.sh <build dir> <source dir> [shared|mtls|trusted_plaintext] [cpp-cpp|cpp-py|py-cpp|py-py]
# S7_TEST_KEEP=1 keeps the work directory (node logs, diagrams) for inspection.
#
# The fourth argument picks each node's implementation: s7runtime (cpp) or
# the s7py headless node (py, needs Python's cryptography package). With an
# s7py node the stream is F64 (s7py carries F64 graphs), the feedback graph is
# flat (s7py has no nested schemas) and only C++ nodes record values.
set -euo pipefail
# In a cross build, S7_RUN runs the target's programs (Wine) and
# S7_EXE_SUFFIX is their file suffix; run drops the \r of their \r\n output.
RUN=()
[ -n "${S7_RUN:-}" ] && RUN=("$S7_RUN")
run() { if [ -n "${S7_RUN:-}" ]; then "$S7_RUN" "$@" | tr -d '\r'; else "$@"; fi; }

BUILD="$(cd "$1" && pwd)"
SRC="$(cd "$2" && pwd)"
DATA_SECURITY="${3:-shared}"
KINDS="${4:-cpp-cpp}"
KIND_A="${KINDS%-*}"
KIND_B="${KINDS#*-}"
for kind in "$KIND_A" "$KIND_B"; do
  case "$kind" in cpp|py) ;; *) echo "node kinds must be cpp-cpp, cpp-py, py-cpp or py-py, not $KINDS" >&2; exit 2;; esac
done
S7PY="$SRC/../s7py"
WITH_PY=false
if [ "$KIND_A" = py ] || [ "$KIND_B" = py ]; then WITH_PY=true; fi
CERTS="$SRC/s7runtime/examples/certs"
RUNTIME="$BUILD/s7runtime/s7runtime${S7_EXE_SUFFIX:-}"
CTL="$BUILD/s7ctl/s7ctl${S7_EXE_SUFFIX:-}"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/s7-two-node.XXXXXX")"
PIDS=() STOP_SIGNALS=()
cleanup() {
  for pid in "${PIDS[@]}"; do kill "$pid" 2>/dev/null || true; done
  wait 2>/dev/null || true
  if [ -n "${S7_TEST_KEEP:-}" ]; then echo "kept $WORK"; else rm -rf "$WORK"; fi
}
trap cleanup EXIT

# Ports below the Linux ephemeral range, so outgoing connections cannot hold them.
# Each profile/node-kind combination has its own block of 400 ports in
# 20000-24799, so the combinations can run in parallel (ctest -j) without
# colliding; other S7 test scripts use 25000 and up. A node uses PORT_x and,
# for a separate data listener, PORT_x + 2.
SLOT=0
for combination in shared-cpp-cpp mtls-cpp-cpp trusted_plaintext-cpp-cpp shared-cpp-py mtls-cpp-py \
    trusted_plaintext-cpp-py shared-py-cpp mtls-py-cpp trusted_plaintext-py-cpp shared-py-py mtls-py-py trusted_plaintext-py-py; do
  [ "$combination" = "$DATA_SECURITY-$KINDS" ] && break
  SLOT=$((SLOT + 1))
done
PORT_A=$((20000 + SLOT * 400 + (RANDOM % 100) * 4))
PORT_B=$((PORT_A + 1))
NODE_A="11111111-2222-3333-4444-555555555555"
NODE_B="33333333-4444-5555-6666-777777777777"
OID="2.25.4266950079767543379770189370854073200"
STUDIO_FP="$(python3 - "$CERTS/s7_studio.cert.pem" <<'PY'
import hashlib, ssl, sys
from pathlib import Path
print(hashlib.sha256(ssl.PEM_cert_to_DER_cert(Path(sys.argv[1]).read_text())).hexdigest())
PY
)"
TLS=(--cert "$CERTS/s7_studio.cert.pem" --key "$CERTS/s7_studio.key.pem" --ca "$CERTS/s7_root_ca.cert.pem")
cd "$WORK" # recordings and any relative graph I/O stay in the test directory

# start_node <cpp|py> <a|b> <log name>: one node process in the background.
start_node() {
  if [ "$1" = py ]; then
    PYTHONPATH="$S7PY" python3 -B -m s7node --schema "$WORK/$2.json" --state-dir "$WORK/state-$2" --serve-seconds 60 \
      > "$WORK/$3.log" 2>&1 &
  else
    "${RUN[@]}" "$RUNTIME" --schema "$WORK/$2.json" --state-dir "$WORK/state-$2" --serve-seconds 60 > "$WORK/$3.log" 2>&1 &
  fi
  PIDS+=($!)
  # The signal that stops it cleanly: Wine ends a Windows program at once on
  # SIGTERM but delivers SIGINT to its handler (as Ctrl+C), which flushes.
  if [ "$1" = cpp ] && [ -n "${S7_RUN:-}" ]; then STOP_SIGNALS+=(INT); else STOP_SIGNALS+=(TERM); fi
}

# node_config <cert name> <port>: a node's startup schema (an idle graph).
node_config() {
  cat <<EOF
{
  "name": "idle",
  "elements": [ { "id": "idle", "type": "Constant", "params": { "value": 0 } } ],
  "connections": [],
  "websocket": { "server": { "enabled": true, "port": $2, "tls": {
    "enabled": true, "cert_file": "$CERTS/$1.cert.pem", "key_file": "$CERTS/$1.key.pem",
    "ca_file": "$CERTS/s7_root_ca.cert.pem", "require_client_cert": true } } },
  "control": { "studio_key_purpose_oid": "$OID", "studio_certificate_sha256": "$STUDIO_FP" },
  "clock": { "assume_synchronized": true },
  "execution": { "step_rate_hz": 50 }
}
EOF
}
node_config s7_runtime_node "$PORT_A" > "$WORK/a.json"
node_config s7_runtime_node_b "$PORT_B" > "$WORK/b.json"

# source (A) -> double (A) -> send (A) ... receive (B) -> scale (B) -> out (B):
# the network boundary is explicit (S7_Architecture_Overview.md).
STREAM_ID=5a4b3c2d-1e0f-4a9b-8c7d-6e5f4a3b2c1d
diagram() {
  cat <<EOF
{
  "document_kind": "s7.diagram",
  "runtime_nodes": [
    { "node_uuid": "$NODE_A", "name": "a", "endpoint": "wss://127.0.0.1:$PORT_A" },
    { "node_uuid": "$NODE_B", "name": "b", "endpoint": "wss://127.0.0.1:$PORT_B" }
  ],
  "schema": {
    "name": "two_nodes",
    "elements": [
      { "id": "source", "type": "Constant", "params": { $SOURCE_TYPE"value": 21 }, "node": "$NODE_A" },
      { "id": "double", "type": "Gain", "params": { "factor": 2 }, "node": "$NODE_A" },
      { "id": "send", "type": "NetSink", "params": { "type": "$STREAM_TYPE", "stream_id": "$STREAM_ID" }, "node": "$NODE_A" },
      { "id": "receive", "type": "NetSource", "params": { "type": "$STREAM_TYPE", "stream_id": "$STREAM_ID" }, "node": "$NODE_B" },
      { "id": "scale", "type": "Gain", "params": { "factor": $1 }, "node": "$NODE_B" },
      { "id": "out", "type": "Gain", "params": { "factor": 1 }, "node": "$NODE_B" }
    ],
    "connections": [
      { "from_element": "source", "from_port": 0, "to_element": "double", "to_port": 0 },
      { "from_element": "double", "from_port": 0, "to_element": "send", "to_port": 0 },
      { "from_element": "receive", "from_port": 0, "to_element": "scale", "to_port": 0 },
      { "from_element": "scale", "from_port": 0, "to_element": "out", "to_port": 0 }
    ]
  },
  "dt": 0.02
}
EOF
}
STREAM_TYPE=I32
SOURCE_TYPE='"type": "I32", '
if $WITH_PY; then STREAM_TYPE=F64; SOURCE_TYPE=''; fi
diagram 10 > "$WORK/diagram.json"

if [ "$DATA_SECURITY" != shared ]; then
  python3 - "$WORK" "$DATA_SECURITY" "$PORT_A" "$PORT_B" <<'PY'
import json, sys
from pathlib import Path
directory, security = Path(sys.argv[1]), sys.argv[2]
assert security in ('mtls', 'trusted_plaintext')
diagram = json.loads((directory / 'diagram.json').read_text())
for index, (name, control_port) in enumerate(zip(('a', 'b'), map(int, sys.argv[3:]))):
    path = directory / (name + '.json')
    schema = json.loads(path.read_text())
    data_port = control_port + 2
    schema['websocket']['server']['bind_address'] = '127.0.0.1'
    schema['websocket']['data_server'] = {'enabled': True, 'port': data_port, 'bind_address': '127.0.0.1', 'security': security}
    path.write_text(json.dumps(schema))
    node = diagram['runtime_nodes'][index]
    node['data_endpoint'] = ('wss' if security == 'mtls' else 'ws') + '://127.0.0.1:' + str(data_port)
    node['data_security'] = security
(directory / 'diagram.json').write_text(json.dumps(diagram))
PY
fi

if [ "$DATA_SECURITY" = trusted_plaintext ]; then
  for spec in "$KIND_A:a" "$KIND_B:b"; do
    kind=${spec%:*}
    role=${spec#*:}
    if [ "$kind" = py ]; then cmd=(env "PYTHONPATH=$S7PY" python3 -B -m s7node); else cmd=("${RUN[@]}" "$RUNTIME"); fi
    if "${cmd[@]}" --schema "$WORK/$role.json" --state-dir "$WORK/state-$role" --serve-seconds 1 >"$WORK/$role.log" 2>&1; then
      echo "Legacy trusted_plaintext listener was accepted" >&2; exit 1
    fi
    grep -q "security must be 'mtls'" "$WORK/$role.log" || { cat "$WORK/$role.log"; exit 1; }
  done
  exit 0
fi

start_node "$KIND_A" a a
start_node "$KIND_B" b b

fail() {
  echo "FAIL: $*"
  for log in a a2 b; do [ -f "$WORK/$log.log" ] && { echo "--- node $log"; cat "$WORK/$log.log"; }; done
  exit 1
}

# Before deployment, the node has no such stream. Its JSON refusal must also
# reach the operator as a failing command, including through the Wine wrapper.
if run "$CTL" recover "wss://127.0.0.1:$PORT_B" "$STREAM_ID" "${TLS[@]}" > "$WORK/no-stream.json"; then
  fail "s7ctl reported successful recovery of an unknown stream"
fi
python3 - "$WORK/no-stream.json" <<'PYTHON'
import json, sys
with open(sys.argv[1]) as stream:
    response = json.load(stream)
assert response["type"] == "RECOVER_STREAM_RESULT" and response["recovered"] is False, response
PYTHON

# 0) Endpoints swapped in the diagram: each node's certificate names the other
#    node, so nothing is prepared anywhere.
python3 - "$WORK/diagram.json" "$WORK/swapped.json" <<'EOF2'
import json, sys
d = json.load(open(sys.argv[1]))
a, b = d["runtime_nodes"]
a["endpoint"], b["endpoint"] = b["endpoint"], a["endpoint"]
json.dump(d, open(sys.argv[2], "w"))
EOF2
if run "$CTL" deploy "$WORK/swapped.json" "${TLS[@]}" > "$WORK/swapped.log" 2>&1; then fail "deployed to nodes with the wrong identity"; fi
grep -q "is node $NODE_B, not node $NODE_A" "$WORK/swapped.log" || fail "identity mismatch not reported: $(cat "$WORK/swapped.log")"
run "$CTL" config "wss://127.0.0.1:$PORT_A" "${TLS[@]}" > "$WORK/config-none.json" || true
grep -q REVISION_NOT_FOUND "$WORK/config-none.json" || fail "a node was deployed despite the mismatch: $(cat "$WORK/config-none.json")"

if [ "$DATA_SECURITY" != shared ]; then
  python3 - "$WORK/diagram.json" "$WORK/wrong-policy.json" <<'PY'
import json, sys
diagram = json.load(open(sys.argv[1]))
node = diagram['runtime_nodes'][0]
node['data_security'] = 'mtls' if node['data_security'] == 'trusted_plaintext' else 'trusted_plaintext'
node['data_endpoint'] = node['data_endpoint'].replace('ws://', 'wss://') if node['data_security'] == 'mtls' else node['data_endpoint'].replace('wss://', 'ws://')
json.dump(diagram, open(sys.argv[2], 'w'))
PY
  if run "$CTL" deploy "$WORK/wrong-policy.json" "${TLS[@]}" > "$WORK/wrong-policy.log" 2>&1; then fail "deployed a mismatched data policy"; fi
  grep -q 'data listener policy\|security must be 'mtls'' "$WORK/wrong-policy.log" || fail "data policy mismatch not reported: $(cat "$WORK/wrong-policy.log")"
fi

# 1) Deploy; keep the deployed diagram for the next deployment. With
#    dt both nodes step on one 20 ms UTC grid from the same activation time.
run "$CTL" deploy "$WORK/diagram.json" "${TLS[@]}" --write "$WORK/deployed.json" > "$WORK/deploy1.log" || fail "first deployment: $(cat "$WORK/deploy1.log")"
ACTIVATE_AT="$(sed -n 's/^activate_at_ns //p' "$WORK/deploy1.log")"
[ -n "$ACTIVATE_AT" ] || fail "no activation time: $(cat "$WORK/deploy1.log")"
sleep 1
run "$CTL" info "wss://127.0.0.1:$PORT_A" "${TLS[@]}" > "$WORK/info-a.json"
run "$CTL" info "wss://127.0.0.1:$PORT_B" "${TLS[@]}" > "$WORK/info-b.json"
if [ "$DATA_SECURITY" != shared ]; then
  python3 "$SRC/tools/check_split_listeners.py" "wss://127.0.0.1:$PORT_A" "$CERTS" "$NODE_A" || fail "Python split-listener peer (node A, $KIND_A)"
  python3 "$SRC/tools/check_split_listeners.py" "wss://127.0.0.1:$PORT_B" "$CERTS" "$NODE_B" || fail "Python split-listener peer (node B, $KIND_B)"
  python3 - "$WORK/info-a.json" "$WORK/info-b.json" "$DATA_SECURITY" <<'PY' || fail "split transport not advertised"
import json, sys
for path in sys.argv[1:3]:
    network = json.load(open(path))['network']
    assert network['listen_url'].startswith('wss://'), network
    assert network['data_security'] == sys.argv[3] and network['separate_data_listener'], network
    assert network['data_listen_url'].startswith('wss://' if sys.argv[3] == 'mtls' else 'ws://'), network
    assert network['data_listen_url'] != network['listen_url'], network
PY
fi
python3 - "$WORK/info-a.json" "$WORK/info-b.json" "$ACTIVATE_AT" <<'EOF2' || fail "the nodes do not share the grid: $(cat "$WORK/info-a.json" "$WORK/info-b.json")"
import json, sys
a, b = (json.load(open(path))["state"]["timing"] for path in sys.argv[1:3])
at = int(sys.argv[3])
assert a["pacing"] == b["pacing"] == "grid" and a["period_ns"] == b["period_ns"] == 20000000, (a, b)
assert a["origin_utc_ns"] == b["origin_utc_ns"] == at, (a, b, at)
# Each node keeps time on the shared grid (its steps are read at different moments).
assert a["lag_ns"] < 2 * a["period_ns"] and b["lag_ns"] < 2 * b["period_ns"], (a, b)
assert a["steps"] >= 20, a["steps"]  # about 1 s after activation, at 50 Hz
EOF2


# json_check <file> <python expression over `r`>
json_check() { python3 -c "import json,sys; r=json.load(open(sys.argv[1])); sys.exit(0 if ($2) else 1)" "$1"; }

run "$CTL" streams "wss://127.0.0.1:$PORT_B" "${TLS[@]}" > "$WORK/streams-b.json"
json_check "$WORK/streams-b.json" \
  "len(r['streams'])==1 and r['streams'][0]['role']=='consumer' and r['streams'][0]['data_type']=='$STREAM_TYPE' and r['streams'][0]['fault']=='NONE' and r['streams'][0]['elements']>10" \
  || fail "node B consumes the $STREAM_TYPE stream: $(cat "$WORK/streams-b.json")"
json_check "$WORK/streams-b.json" "r['streams'][0]['stream_id']=='$STREAM_ID'" \
  || fail "node B consumes the explicit boundary's stream: $(cat "$WORK/streams-b.json")"
json_check "$WORK/streams-b.json" \
  "r['streams'][0]['latency']['samples']>0 and 0<=r['streams'][0]['latency']['p50_ns']<1000000000" \
  || fail "node B measures the stream's latency: $(cat "$WORK/streams-b.json")"

run "$CTL" config "wss://127.0.0.1:$PORT_B" "${TLS[@]}" > "$WORK/config-b.json"
json_check "$WORK/config-b.json" \
  "r['type']=='NETWORK_CONFIGURATION' and r['revision']==1 and any(e['id']=='receive' and e['params']['producer_node']=='$NODE_A' for e in r['node_schema']['elements']) and not any(e['id']=='double' for e in r['node_schema']['elements'])" \
  || fail "node B returns the deployed diagram and its part: $(cat "$WORK/config-b.json")"

# 2) Redeploy a change on both nodes: the same stream continues.
python3 - "$WORK/deployed.json" <<'EOF'
import json, sys
d = json.load(open(sys.argv[1]))
for e in d["schema"]["elements"]:
    if e["id"] == "scale":
        e["params"]["factor"] = 100
json.dump(d, open(sys.argv[1], "w"))
EOF
BEFORE="$(python3 -c "import json; print(json.load(open('$WORK/streams-b.json'))['streams'][0]['elements'])")"
run "$CTL" deploy "$WORK/deployed.json" "${TLS[@]}" > "$WORK/deploy2.log" || fail "redeployment: $(cat "$WORK/deploy2.log")"
ACTIVATE_AT2="$(sed -n 's/^activate_at_ns //p' "$WORK/deploy2.log")"
sleep 1
run "$CTL" streams "wss://127.0.0.1:$PORT_B" "${TLS[@]}" > "$WORK/streams-b2.json"
json_check "$WORK/streams-b2.json" \
  "len(r['streams'])==1 and r['streams'][0]['stream_id']=='$STREAM_ID' and r['streams'][0]['state']=='active' and r['streams'][0]['fault']=='NONE' and r['streams'][0]['elements']>$BEFORE" \
  || fail "the stream continues across the redeployment: $(cat "$WORK/streams-b2.json")"
run "$CTL" streams "wss://127.0.0.1:$PORT_A" "${TLS[@]}" > "$WORK/streams-a.json"
json_check "$WORK/streams-a.json" \
  "r['streams'][0]['role']=='producer' and r['streams'][0]['fault']=='NONE' and r['streams'][0]['lost_resumes']==0" \
  || fail "the producer has no fault: $(cat "$WORK/streams-a.json")"
run "$CTL" config "wss://127.0.0.1:$PORT_A" "${TLS[@]}" > "$WORK/config-a.json"
json_check "$WORK/config-a.json" "r['revision']==2" || fail "node A runs revision 2"
run "$CTL" deployments "wss://127.0.0.1:$PORT_A" "${TLS[@]}" > "$WORK/deployments-a.json"
json_check "$WORK/deployments-a.json" \
  "r['active_revision']==2 and sorted(h['revision'] for h in r['history'] if h['outcome']=='committed' and 'message' not in h)==[1,2]" \
  || fail "s7ctl deployments lists both commits, persisted: $(cat "$WORK/deployments-a.json")"

grep -q "runtime.execution.stopped=error" "$WORK/a.log" "$WORK/b.log" && fail "a node stopped stepping"

# 3) Restart node A: it restores revision 2 from its state directory. Its
#    stream continues beyond its sequence reservation, so node B sees the
#    gap and faults (a process restart loses data in flight); recovery
#    resumes it.
kill "${PIDS[0]}"
wait "${PIDS[0]}" 2>/dev/null || true
start_node "$KIND_A" a a2
run "$CTL" info "wss://127.0.0.1:$PORT_A" "${TLS[@]}" >/dev/null || fail "restarted QUIC listener unavailable"
grep -q "deployment.restored deployment_id=.* revision=2" "$WORK/a2.log" || fail "node A did not restore its deployment: $(cat "$WORK/a2.log")"
run "$CTL" config "wss://127.0.0.1:$PORT_A" "${TLS[@]}" > "$WORK/config-a2.json"
json_check "$WORK/config-a2.json" "r['revision']==2" || fail "the restarted node A runs revision 2: $(cat "$WORK/config-a2.json")"
run "$CTL" info "wss://127.0.0.1:$PORT_A" "${TLS[@]}" > "$WORK/info-a2.json"
json_check "$WORK/info-a2.json" \
  "(lambda t: t['pacing']=='grid' and t['origin_utc_ns']>$ACTIVATE_AT2 and (t['origin_utc_ns']-$ACTIVATE_AT2)%20000000==0)(r['state']['timing'])" \
  || fail "the restarted node A is back on the deployment's grid: $(cat "$WORK/info-a2.json")"
for _ in $(seq 50); do
  run "$CTL" streams "wss://127.0.0.1:$PORT_B" "${TLS[@]}" > "$WORK/streams-b3.json"
  json_check "$WORK/streams-b3.json" "r['streams'][0]['fault']=='SEQUENCE_GAP'" && break
  sleep 0.1
done
json_check "$WORK/streams-b3.json" "r['streams'][0]['fault']=='SEQUENCE_GAP'" \
  || fail "node B reports the producer restart as a gap: $(cat "$WORK/streams-b3.json")"
run "$CTL" recover "wss://127.0.0.1:$PORT_B" "$STREAM_ID" "${TLS[@]}" > /dev/null || fail "recovery"
GAP_ELEMENTS="$(python3 -c "import json; print(json.load(open('$WORK/streams-b3.json'))['streams'][0]['elements'])")"
sleep 1
run "$CTL" streams "wss://127.0.0.1:$PORT_B" "${TLS[@]}" > "$WORK/streams-b4.json"
json_check "$WORK/streams-b4.json" \
  "r['streams'][0]['fault']=='NONE' and r['streams'][0]['elements']>$GAP_ELEMENTS and r['streams'][0]['recent_faults'][-1]['code']=='SEQUENCE_GAP'" \
  || fail "the stream resumes after recovery and the gap stays reported: $(cat "$WORK/streams-b4.json")"

# 4) Deploy an actual feedback graph through Studio/s7ctl's shared planner.
# Nested memory on A closes the loop; recordings independently verify values.
python3 - "$WORK" "$NODE_A" "$NODE_B" "$KIND_A" "$KIND_B" <<'PY'
import copy, json, sys
from pathlib import Path
work, a, b, kind_a, kind_b = Path(sys.argv[1]), sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5]
d = json.loads((work / 'deployed.json').read_text())
def element(id, type, node, params=None, **extra):
    return dict(id=id, type=type, node=node, params=params or {}, **extra)
def wire(src, dst, port=0):
    return dict(from_element=src, from_port=0, to_element=dst, to_port=port)
# The loop crosses the nodes twice, through explicit boundaries.
FIRST, SUM = '6b5c4d3e-2f10-4b8a-9c7d-5e4f3a2b1c0d', '7c6d5e4f-3a21-4c9b-8d7e-6f5a4b3c2d1e'
def boundary(id, type, node, stream):
    return element(id, type, node, dict(type='F64', stream_id=stream))
d['schema'] = dict(name='nested_feedback', elements=[
    element('state', 'Schema', a, schema=dict(name='memory',
        elements=[dict(id='hold', type='Delay', params=dict(initial_value=0))], connections=[],
        exposed_inputs=[dict(name='u', type='F64', element='hold', port=0)],
        exposed_outputs=[dict(name='y', type='F64', element='hold', port=0)])),
    element('first', 'Gain', a, dict(factor=1)),
    element('one', 'Constant', b, dict(value=1)), element('sum', 'Adder', b),
    boundary('first_out', 'NetSink', a, FIRST), boundary('first_in', 'NetSource', b, FIRST),
    boundary('sum_out', 'NetSink', b, SUM), boundary('sum_in', 'NetSource', a, SUM),
    element('record_a', 'RecordingSink', a, dict(file_path='feedback-a.gnuplot', sample_rate_hz=50, format='gnuplot-text')),
    element('record_b', 'RecordingSink', b, dict(file_path='feedback-b.gnuplot', sample_rate_hz=50, format='gnuplot-text'))],
    connections=[wire('state','first'),wire('first','first_out'),wire('first_in','sum'),wire('one','sum',1),
        wire('sum','sum_out'),wire('sum_in','state'),wire('first','record_a'),wire('sum','record_b')])
if 'py' in (kind_a, kind_b):
    # s7py: no nested schemas, and RecordingSink only on C++ nodes. The flat Delay on A is
    # the loop's causal memory; A's record of `first` is n only if B computed sum = first + 1.
    elements = [e for e in d['schema']['elements'] if not (e['id'] == 'record_a' and kind_a == 'py')
                and not (e['id'] == 'record_b' and kind_b == 'py')]
    elements[0] = element('state', 'Delay', a, dict(initial_value=0))
    d['schema']['elements'] = elements
    d['schema']['connections'] = [c for c in d['schema']['connections'] if c['to_element'] in {e['id'] for e in elements}]
(work / 'feedback.json').write_text(json.dumps(d))
bad = copy.deepcopy(d)
if 'py' in (kind_a, kind_b):
    bad['schema']['elements'][0] = element('state', 'Gain', a, dict(factor=1))
else:
    bad['schema']['elements'][0]['schema']['elements'][0] = dict(id='hold', type='Gain', params=dict(factor=1))
(work / 'invalid-loop.json').write_text(json.dumps(bad))
PY
CYCLE_PATTERN='loop through network boundaries is a direct-feedthrough cycle.*state/hold'
if $WITH_PY; then CYCLE_PATTERN="loop through network boundaries is a direct-feedthrough cycle.*state"; fi
for command in check deploy; do
  if run "$CTL" "$command" "$WORK/invalid-loop.json" "${TLS[@]}" > "$WORK/invalid-$command.log" 2>&1; then fail "$command accepted an uninitialized loop"; fi
  grep -q "$CYCLE_PATTERN" "$WORK/invalid-$command.log" || fail "missing cycle diagnostic: $(cat "$WORK/invalid-$command.log")"
done
run "$CTL" config "wss://127.0.0.1:$PORT_A" "${TLS[@]}" > "$WORK/config-unchanged.json"
json_check "$WORK/config-unchanged.json" "r['revision']==2" || fail "invalid loop changed the active revision"
run "$CTL" check "$WORK/feedback.json" --write "$WORK/feedback-planned.json" > "$WORK/check-feedback.log" || fail "feedback preflight"
python3 - "$WORK/feedback-planned.json" <<'PY'
import json, sys
from pathlib import Path
p=Path(sys.argv[1]);d=json.loads(p.read_text())
assert d['causal_schedule']['version']==1
for e in d['schema']['elements']:
    if e['type'] in ('NetSink', 'NetSource'):
        e['params']['max_elements_per_packet']=1
    if e['type'] == 'NetSink':
        e['params']['send_log_max_packets']=64
p.write_text(json.dumps(d))
PY
run "$CTL" deploy "$WORK/feedback-planned.json" "${TLS[@]}" > "$WORK/deploy-feedback.log" || fail "feedback deployment"
sleep 1.5
for role in a b; do
  if [ "$role" = a ]; then port="$PORT_A"; else port="$PORT_B"; fi
  run "$CTL" streams "wss://127.0.0.1:$port" "${TLS[@]}" > "$WORK/feedback-streams-$role.json"
  python3 - "$WORK/feedback-planned.json" "$WORK/feedback-streams-$role.json" <<'PY' || fail "feedback did not progress without faults"
import json, sys
d, status = (json.load(open(p)) for p in sys.argv[1:])
ids={e['params']['stream_id'] for e in d['schema']['elements'] if e['type']=='NetSink'}
active=[s for s in status['streams'] if s['stream_id'] in ids]
assert len(active)==2 and all(s['fault']=='NONE' and s['elements']>=20 for s in active),active
PY
done
# Finish both processes so buffered recording tails are flushed. Accepted
# prefixes need not have equal lengths: a network step is not globally atomic.
for i in "${!PIDS[@]}"; do kill -s "${STOP_SIGNALS[i]}" "${PIDS[i]}" 2>/dev/null || true; done
wait 2>/dev/null || true
python3 - "$WORK" "$KIND_A" "$KIND_B" <<'PY' || fail "feedback values differ from the independent recurrence"
from pathlib import Path
import sys
for name, offset, kind in [('a',0,sys.argv[2]),('b',1,sys.argv[3])]:
    if kind == 'py':
        continue  # recorded on the C++ node only
    rows=[line.split() for line in (Path(sys.argv[1])/f'feedback-{name}.gnuplot').read_text().splitlines() if line and not line.startswith('#')]
    assert len(rows)>=20,(name,len(rows))
    assert all(int(index)==n and float(value)==n+offset for n,(index,value) in enumerate(rows)),(name,rows[:10])
PY
echo "two-node deployment ($KINDS, $DATA_SECURITY): OK (stream $STREAM_ID; feedback checked)"
