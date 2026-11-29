# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""s7py's core elements against the C++ runtime, sample by sample.

tests/fixtures/elements.json holds what s7runtime computed for each graph
(tools/gen_element_fixtures.py, simulation mode, RecordingSink). Each graph runs
here at the same rate. The rate-following elements appear at two rates, so a
fixed step or increment would fail one of them.

Equality is bitwise: s7py computes in binary64 with the same operations in the
same order and the same libm functions as s7core (README, "Elements").
For floating-point results that is reproducibility on one platform's libm;
across platforms, compare within the tolerance documented by the element's
numerical tests instead.

Run from s7py: python3 -m unittest discover -s tests
"""
import json
import sys
import unittest
from fractions import Fraction
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from s7node.graph import Graph  # noqa: E402

FIXTURE = ROOT / "tests" / "fixtures" / "elements.json"


class CppConformanceTest(unittest.TestCase):
    def test_every_case_matches_the_cpp_runtime(self):
        cases = json.loads(FIXTURE.read_text())["cases"]
        self.assertGreaterEqual(len(cases), 11)
        for name, case in cases.items():
            with self.subTest(name):
                graph = Graph(case["schema"], Fraction(case["rate_hz"]))
                seen = {probe: [] for probe in case["outputs"]}
                for _ in range(case["steps"]):
                    graph.step()
                    for probe in seen:
                        seen[probe].append(graph.sample(probe))
                for probe, expected in case["outputs"].items():
                    mismatch = next((n for n, (a, b) in enumerate(zip(seen[probe], expected)) if a != b), None)
                    self.assertIsNone(mismatch, f"{name} {probe}: step {mismatch}: s7py "
                                      f"{seen[probe][mismatch] if mismatch is not None else ''!r}, C++ "
                                      f"{expected[mismatch] if mismatch is not None else ''!r}")
                    self.assertEqual(len(seen[probe]), len(expected))


if __name__ == "__main__":
    unittest.main()
