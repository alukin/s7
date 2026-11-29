#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: CC0-1.0
"""Update saved diagrams to the current format, in place.

Before 0.2.0 the diagram format is not versioned and Studio keeps no
compatibility code: when the format changes, every saved diagram in the
repository is updated with this script instead. Migrations:

  * drop "diagram_version" (top level and nested schemas);
  * record "design_rate_hz" on rate-designed elements (metadata declares
    the parameter, e.g. FirFilter/IirFilter) that have none, from the dt of
    the schema they were written in (ADR-022), as Studio does on save;
  * drop "sample_rate_hz" from WindowedFFT, FmModulator, FmDemodulator and
    FmStereoDecoder, which follow the run's rate since 2026-11-29. A rate
    that differed from its schema's dt moves to the nearest upstream
    Resampler without one, as its "output_rate_hz" (the stage that set that
    domain's rate); with no such Resampler the file must be updated by hand.

  * replace wires between elements placed on different runtime nodes, and
    the "streams" list earlier versions generated from them, by explicit
    NetSink / NetSource pairs (network boundaries are explicit,
    S7_Architecture_Overview.md; 2026-11-29). The conversion is
    `s7ctl insert-boundaries` (it needs the element types), so --write
    needs --s7ctl; a saved stream keeps its id and settings. Studio routes
    the changed wires again and places the new elements below the others.

Files keep their formatting where the change allows: removals are textual,
and rewritten files keep the JSON indentation they were written with.

Without --write nothing is changed: the files that need an update are
listed and the exit status is 1 if there are any (usable as a check).
"""

import argparse
import json
from fractions import Fraction
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]  # repository root (s7/)
SUFFIXES = (".s7diagram", ".s7schema")
VERSION_FIELD = re.compile(r'\s*"diagram_version"\s*:\s*-?\d+(\.\d+)?\s*,|,\s*"diagram_version"\s*:\s*-?\d+(\.\d+)?(?=\s*\})')


def tracked_diagrams():
    result = subprocess.run(["git", "-C", str(ROOT), "ls-files", "-z"], capture_output=True)
    if result.returncode != 0:
        raise SystemExit(f"git ls-files failed ({result.returncode}): {result.stderr.decode(errors='replace').strip()}")
    out = result.stdout
    return [ROOT / name for name in out.decode().split("\0") if name.endswith(SUFFIXES)]


def design_rate_types():
    types = set()
    for metadata in ROOT.glob("s7l2/*/resources/element_metadata.json"):
        document = json.loads(metadata.read_text(encoding="utf-8"))
        for element in document.get("elements", []):
            names = {p.get("name") for p in element.get("parameters", [])}
            if "design_rate_hz" in names:
                types.add(element.get("type_name") or element.get("name"))
    return types


def without_versions(value):
    if isinstance(value, dict):
        return {k: without_versions(v) for k, v in value.items() if k != "diagram_version"}
    if isinstance(value, list):
        return [without_versions(v) for v in value]
    return value


def rate_hz(dt):
    """Hz of the simple rational period Rate::from_seconds(dt) recovers."""
    period = Fraction(1.0 / (1.0 / dt)).limit_denominator(10**12)
    hz = 1 / period
    return float(hz.numerator) if hz.denominator == 1 else float(hz)


def record_design_rates(schema, dt, types):
    """Mirror of s7::record_design_rates (s7core/src/schema_library.cpp)."""
    changed = False
    own = schema.get("dt")
    rate_dt = own if isinstance(own, (int, float)) and not isinstance(own, bool) and own > 0 else dt
    for element in schema.get("elements", []):
        nested = element.get("schema")
        if isinstance(nested, dict):
            changed = record_design_rates(nested, rate_dt, types) or changed
        if element.get("type") not in types or not rate_dt:
            continue
        params = element.setdefault("params", {})
        if params.get("design_rate_hz") is not None:
            continue
        params["design_rate_hz"] = rate_hz(rate_dt)
        changed = True
    return changed


RATE_PIN_TYPES = {"WindowedFFT", "FmModulator", "FmDemodulator", "FmStereoDecoder"}


def move_rate_pins(schema, dt):
    """Drop sample_rate_hz from elements that now follow the run's rate."""
    changed = False
    own = schema.get("dt")
    rate_dt = own if isinstance(own, (int, float)) and not isinstance(own, bool) and own > 0 else dt
    elements = {e.get("id"): e for e in schema.get("elements", [])}
    sources = {}
    for c in schema.get("connections", []):
        sources.setdefault(c.get("to_element"), []).append(c.get("from_element"))
    for element in schema.get("elements", []):
        nested = element.get("schema")
        if isinstance(nested, dict):
            changed = move_rate_pins(nested, rate_dt) or changed
    for element in schema.get("elements", []):
        params = element.get("params") or {}
        if element.get("type") not in RATE_PIN_TYPES or "sample_rate_hz" not in params:
            continue
        pinned = float(params.pop("sample_rate_hz"))
        changed = True
        if rate_dt and abs(pinned - rate_hz(rate_dt)) <= 1e-9 * pinned:
            continue  # the run's rate: nothing else to state
        # Walk upstream to the Resampler that feeds this domain.
        frontier, seen, resampler = list(sources.get(element.get("id"), [])), set(), None
        while frontier and resampler is None:
            current = frontier.pop(0)
            if current in seen or current not in elements:
                continue
            seen.add(current)
            if elements[current].get("type") == "Resampler":
                resampler = elements[current]
            else:
                frontier.extend(sources.get(current, []))
        if resampler is None:
            raise ValueError(f"{element.get('id')} pinned {pinned:g} Hz and no Resampler feeds it; update it by hand")
        resampler_params = resampler.setdefault("params", {})
        existing = resampler_params.get("output_rate_hz")
        if existing is None:
            resampler_params["output_rate_hz"] = int(pinned) if pinned.is_integer() else pinned
        elif abs(float(existing) - pinned) > 1e-9 * pinned:
            raise ValueError(f"{element.get('id')} pinned {pinned:g} Hz but {resampler.get('id')} declares {existing} Hz")
    return changed


def json_style(text, document):
    for ensure_ascii in (False, True):
        for indent in (2, 1, 4, None):
            out = json.dumps(document, indent=indent, ensure_ascii=ensure_ascii)
            if text in (out, out + "\n"):
                return indent, ensure_ascii, text.endswith("\n")
    return None


def updated(path, types):
    """Returns the updated text, or None when the file is current."""
    text = path.read_text(encoding="utf-8")
    original = json.loads(text)
    new_text = VERSION_FIELD.sub("", text)
    if json.loads(new_text) != without_versions(original):
        raise ValueError("removing diagram_version textually changed other content")
    document = json.loads(new_text)
    schema = document.get("schema", document)
    dt = document.get("dt")
    run_dt = dt if isinstance(dt, (int, float)) else None
    if isinstance(schema, dict) and (record_design_rates(schema, run_dt, types) | move_rate_pins(schema, run_dt)):
        style = json_style(new_text, json.loads(new_text))
        if style is None:
            raise ValueError("needs an update but its formatting cannot be preserved; update it by hand")
        indent, ensure_ascii, newline = style
        new_text = json.dumps(document, indent=indent, ensure_ascii=ensure_ascii) + ("\n" if newline else "")
    return None if new_text == text else new_text


def shown(path):
    """The path relative to the repository when it is inside it."""
    return str(path.relative_to(ROOT)) if path.is_relative_to(ROOT) else str(path)


def needs_boundaries(path):
    """Whether the diagram wires across nodes or keeps a generated 'streams' list."""
    document = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(document, dict):
        return False
    if document.get("streams"):
        return True
    schema = document.get("schema", document)
    if not isinstance(schema, dict):
        return False
    node = {e.get("id"): e.get("node") for e in schema.get("elements", []) if isinstance(e, dict)}
    return any(isinstance(c, dict) and node.get(c.get("from_element")) and node.get(c.get("to_element"))
               and node[c["from_element"]] != node[c["to_element"]] for c in schema.get("connections", []))


def insert_boundaries(path, s7ctl):
    """Runs s7ctl insert-boundaries on the file, keeping its JSON style."""
    text = path.read_text(encoding="utf-8")
    style = json_style(text, json.loads(text)) or (2, False, True)
    result = subprocess.run([str(s7ctl), "insert-boundaries", str(path)], capture_output=True, text=True, timeout=120)
    if result.returncode != 0:
        raise ValueError(f"s7ctl insert-boundaries failed: {result.stderr.strip() or result.stdout.strip()}")
    indent, ensure_ascii, newline = style
    path.write_text(json.dumps(json.loads(result.stdout), indent=indent, ensure_ascii=ensure_ascii) + ("\n" if newline else ""),
                    encoding="utf-8")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("paths", nargs="*", type=Path, help="diagrams to update (default: every tracked .s7diagram/.s7schema)")
    parser.add_argument("--write", action="store_true", help="rewrite the files (default: only report them)")
    parser.add_argument("--s7ctl", type=Path, help="s7ctl executable, for inserting explicit network boundaries")
    args = parser.parse_args(argv)
    if args.s7ctl and not args.s7ctl.is_file():
        parser.error(f"{args.s7ctl} not found")
    paths = [p.resolve() for p in args.paths] if args.paths else tracked_diagrams()
    for path in paths:
        if not path.is_file() or path.suffix not in SUFFIXES:
            parser.error(f"not a diagram file: {path}")
    types = design_rate_types()
    pending, failed = [], []
    for path in paths:
        try:
            text = updated(path, types)
            boundaries = needs_boundaries(path)
            if boundaries and args.write and not args.s7ctl:
                raise ValueError("wires between nodes need explicit network boundaries: pass --s7ctl <s7ctl>")
        except (ValueError, json.JSONDecodeError) as error:
            failed.append(path)
            print(f"error: {shown(path)}: {error}", file=sys.stderr)
            continue
        if text is None and not boundaries:
            continue
        pending.append(path)
        if args.write:
            if text is not None:
                path.write_text(text, encoding="utf-8")
            if boundaries:
                try:
                    insert_boundaries(path, args.s7ctl)
                except (ValueError, json.JSONDecodeError, subprocess.TimeoutExpired) as error:
                    failed.append(path)
                    print(f"error: {shown(path)}: {error}", file=sys.stderr)
                    continue
        print(("updated " if args.write else "needs update ") + shown(path))
    print(f"{len(paths)} diagram(s) checked, {len(pending)} {'updated' if args.write else 'need an update'}, {len(failed)} failed")
    if failed:
        return 2
    return 1 if pending and not args.write else 0


if __name__ == "__main__":
    sys.exit(main())
