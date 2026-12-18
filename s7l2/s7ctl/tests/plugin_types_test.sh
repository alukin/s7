#!/usr/bin/env bash
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

# s7ctl types the network boundaries it inserts from plugin elements' outputs
# once it loads the plugin; check reports the explicit pair.
# Usage: plugin_types_test.sh <s7ctl> <test plugin .so>
set -euo pipefail
# In a cross build, S7_RUN runs the target's programs (Wine); run drops the
# \r of their \r\n output on stdout and stderr (progress lines go to stderr).
run() {
  if [ -z "${S7_RUN:-}" ]; then "$@"; return; fi
  local err status
  err="$(mktemp)"
  "$S7_RUN" "$@" 2> "$err" | tr -d '\r'
  status=${PIPESTATUS[0]}
  tr -d '\r' < "$err" >&2
  rm -f "$err"
  return "$status"
}
CTL="$1"
PLUGIN="$2"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/s7ctl-plugin.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
cd "$WORK" # no ./plugins here

A="aaaaaaaa-0000-4000-8000-000000000001"
B="bbbbbbbb-0000-4000-8000-000000000002"
cat > diagram.json <<JSON
{
  "document_kind": "s7.diagram",
  "runtime_nodes": [ { "node_uuid": "$A", "endpoint": "ws://127.0.0.1:1" }, { "node_uuid": "$B", "endpoint": "ws://127.0.0.1:2" } ],
  "schema": {
    "name": "plugin_stream",
    "elements": [
      { "id": "p", "type": "TestPluginConstant", "node": "$A" },
      { "id": "g", "type": "Gain", "params": { "factor": 2 }, "node": "$B" }
    ],
    "connections": [ { "from_element": "p", "from_port": 0, "to_element": "g", "to_port": 0 } ]
  }
}
JSON

# The wire between nodes needs an explicit boundary; insert-boundaries types it
# from the plugin element's output, so it needs the plugin.
if S7_PLUGIN_PATH= HOME="$WORK" run "$CTL" insert-boundaries diagram.json --write explicit.json > without.log 2>&1; then
  echo "FAIL: a diagram with an unknown element type passed"; cat without.log; exit 1
fi
grep -q "TestPluginConstant" without.log || { echo "FAIL: the unknown type is not named"; cat without.log; exit 1; }
if run "$CTL" check diagram.json --plugin "$PLUGIN" > wired.log 2>&1; then echo "FAIL: a wire between nodes passed"; exit 1; fi
grep -q "crosses nodes" wired.log || { echo "FAIL: the wire between nodes is not named"; cat wired.log; exit 1; }

S7_PLUGIN_PATH= HOME="$WORK" run "$CTL" insert-boundaries diagram.json --plugin "$PLUGIN" --write explicit.json > insert.log 2> plugin.log \
  || { echo "FAIL: insert-boundaries with the plugin"; cat insert.log plugin.log; exit 1; }
grep -q "^inserted p_send$" plugin.log || { echo "FAIL: no boundary inserted"; cat plugin.log; exit 1; }
python3 -c "import json,sys; d=json.load(open('explicit.json')); s=[e for e in d['schema']['elements'] if e['id']=='p_send']; assert s[0]['params']['type']=='F64'" \
  || { echo "FAIL: the boundary is not typed F64"; exit 1; }
S7_PLUGIN_PATH= HOME="$WORK" run "$CTL" check explicit.json --plugin "$PLUGIN" --write deployed.json > with.log 2> plugin.log \
  || { echo "FAIL: check with the plugin"; cat with.log plugin.log; exit 1; }
grep -q "^stream .* F64 p_send ($A) -> p_receive_2 ($B)$" with.log || { echo "FAIL: explicit pair not reported"; cat with.log; exit 1; }
grep -q "^node $A 2 elements$" with.log || { echo "FAIL: node A part"; cat with.log; exit 1; }
python3 -c "import json,sys; d=json.load(open('deployed.json')); assert d['causal_schedule']['version']==1 and 'streams' not in d" \
  || { echo "FAIL: --write"; exit 1; }
if grep -q "Plugin" with.log; then echo "FAIL: plugin progress on stdout"; cat with.log; exit 1; fi

# The same through a plugin directory.
mkdir plugins-dir && cp "$PLUGIN" plugins-dir/
S7_PLUGIN_PATH= HOME="$WORK" run "$CTL" insert-boundaries diagram.json --plugin-dir plugins-dir --write dir.json > dir.log 2>/dev/null \
  || { echo "FAIL: insert-boundaries with --plugin-dir"; cat dir.log; exit 1; }
grep -q '"type":"F64"' dir.json || { echo "FAIL: boundary not typed through --plugin-dir"; cat dir.json; exit 1; }
# A failed local save must fail the command, even after successful planning.
for command in check insert-boundaries; do
  input=explicit.json
  if [ "$command" = insert-boundaries ]; then input=diagram.json; fi
  if run "$CTL" "$command" "$input" --plugin "$PLUGIN" --write missing/result.json > save.log 2>&1; then
    echo "FAIL: $command reported a successful write in a missing directory"; exit 1
  fi
  grep -q 'result.json' save.log || { cat save.log; exit 1; }
done
echo "s7ctl plugin types: OK"
