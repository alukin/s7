#!/usr/bin/env bash
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

# Placement and explicit network boundaries survive Studio's editor round
# trip, and Studio checks and plans the diagram as "Deploy to Nodes" does
# (offscreen). A wire between nodes is refused: nothing is inserted.
set -euo pipefail
# In a cross build, S7_RUN runs the target's programs (Wine); run drops the
# \r of their \r\n output.
run() { if [ -n "${S7_RUN:-}" ]; then "$S7_RUN" "$@" | tr -d '\r'; else "$@"; fi; }
STUDIO="$1" TESTS="$2"
export QT_QPA_PLATFORM=offscreen
OUT="$(mktemp)"
trap 'rm -f "$OUT" "$OUT.1" "$OUT.2"' EXIT

python3 - "$TESTS/deployment_diagram.json" "$OUT.1" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
d["dt"] = 1 / 44100
d["schema"]["dt"] = 0.001
d["description"] = "44.1 kHz deployment"
d["sheet"] = {"orientation": "portrait", "width_mm": 210, "height_mm": 297}
json.dump(d, open(sys.argv[2], "w"))
PY
run "$STUDIO" --deployment-diagram "$OUT.1" "$OUT"
python3 - "$OUT" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
nodes = {e["id"]: e.get("node") for e in d["schema"]["elements"]}
A, B = "11111111-2222-3333-4444-555555555555", "33333333-4444-5555-6666-777777777777"
assert nodes == {"src": A, "send": A, "receive": B, "gain": B}, nodes
assert [n["name"] for n in d["runtime_nodes"]] == ["a", "b"], d["runtime_nodes"]
assert "streams" not in d, "nothing generated"
assert d["causal_schedule"]["nodes"] == {A: ["src", "send"], B: ["receive", "gain"]}, d["causal_schedule"]
assert "nodes" in d["diagram"], "layout kept"
assert d["dt"] == 1 / 44100 and d["schema"]["dt"] == 0.001, "model-time settings kept"
assert d["description"] == "44.1 kHz deployment" and d["sheet"]["orientation"] == "portrait", "document metadata kept"
PY

# A second pass plans the same schedule.
run "$STUDIO" --deployment-diagram "$OUT" "$OUT.2"
python3 -c "import json,sys; a=json.load(open(sys.argv[1])); b=json.load(open(sys.argv[2])); assert a['causal_schedule']==b['causal_schedule']" "$OUT" "$OUT.2"

# A wire between nodes is refused, with the hint to place a boundary.
python3 - "$TESTS/deployment_diagram.json" "$OUT" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
d["schema"]["elements"].append({"id": "sum", "type": "Adder", "node": "33333333-4444-5555-6666-777777777777"})
d["schema"]["connections"] += [{"from_element": "src", "from_port": 0, "to_element": "sum", "to_port": 0},
                               {"from_element": "receive", "from_port": 0, "to_element": "sum", "to_port": 1}]
json.dump(d, open(sys.argv[2], "w"))
PY
if out=$(run "$STUDIO" --deployment-diagram "$OUT" "$OUT.2"); then echo "wire between nodes accepted"; exit 1; fi
grep -q "^error: Connection src:0 -> sum:0 crosses nodes" <<< "$out" || { echo "missing crossing error: $out"; exit 1; }

# An element without a node is reported.
python3 - "$TESTS/deployment_diagram.json" "$OUT" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
del d["schema"]["elements"][3]["node"]
json.dump(d, open(sys.argv[2], "w"))
PY
if out=$(run "$STUDIO" --deployment-diagram "$OUT" "$OUT.2"); then echo "unplaced element accepted"; exit 1; fi
grep -q "^error: Element 'gain' is not placed" <<< "$out" || { echo "missing placement error: $out"; exit 1; }
echo "deployment diagram: OK"
