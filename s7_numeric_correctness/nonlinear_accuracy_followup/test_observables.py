# SPDX-License-Identifier: GPL-3.0-or-later
import math
from pathlib import Path
import sys
import unittest
from fractions import Fraction

from flint import arb, ctx

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from models import Model
from observables import Duffing, Stuart, hermite_crossing, reference_grid


class ObservablesTest(unittest.TestCase):
    def test_hermite_before_and_at_sample(self):
        with ctx.workprec(160):
            result = hermite_crossing(arb(1), arb(-4), arb(-3), arb(-4), 1)
            self.assertTrue(result.contains(arb("0.25")))
            self.assertTrue(hermite_crossing(arb(1), arb(-1), arb(0), arb(-1), 1) == 1)

    def test_hermite_rejects_nonmonotone_bracket(self):
        with self.assertRaises(ArithmeticError):
            hermite_crossing(arb(1), arb(2), arb(-1), arb(2), 1)

    def test_phase_accumulates_across_argument_branch(self):
        with ctx.workprec(160):
            model = Model("stuart", "cycle", (1.0, 0.0), (8., math.pi/2))
            actual = Stuart(model, [arb(1)]*5, 1, 1, 8)
            for n, point in enumerate(((1,0), (0,1), (-1,0), (0,-1), (1,0))):
                actual.push(n, tuple(map(arb,point)))
            result = actual.report()
            self.assertEqual(result["observable_issues"], [])
            self.assertEqual(Fraction(result["radius"]["interval"][1]), 0)
            self.assertLess(Fraction(result["phase_rad"]["interval"][1]), Fraction("3e-16"))
            self.assertEqual(result["windows"]["late"]["phase_rad"]["count"], 4)

    def test_exact_duffing_samples_recover_observer_bias(self):
        with ctx.workprec(160):
            model = Model("duffing", "A1", (1.,0.))
            states = reference_grid(model,40,20)
            actual = Duffing(model,states,40,1,20)
            for n,point in enumerate(states):
                actual.push(n,point)
            result = actual.report()
            self.assertEqual(result["observable_issues"], [])
            self.assertGreater(result["observed_downward_crossings"], 0)
            self.assertEqual(result["phase_rad"],result["analytic_crossing_interpolation_rad"])
            self.assertLess(Fraction(result["amplitude_normalized_position"]["interval"][1]),Fraction("1e-42"))


if __name__=="__main__":
    unittest.main()
