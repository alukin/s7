# SPDX-License-Identifier: GPL-3.0-or-later
import math
import unittest

from flint import arb, ctx

from score import dense_stuart, score_stuart, upper
from models import Model


class ObservationRateTest(unittest.TestCase):
    def test_small_principal_increment_can_hide_a_full_turn(self):
        with ctx.workprec(160):
            samples = [(1, 0), (0, 1), (-1, 0), (0, -1)] * 2 + [(1, 0)]
            samples = [tuple(map(arb, point)) for point in samples]
            model = Model("stuart", "quadrants", (1., 0.), (2., math.tau))
            dense = dense_stuart(samples, model, [arb(1)] * len(samples), 4)
            coarse = score_stuart(samples, dense, 4, 1, 1, False)
            fine = score_stuart(samples, dense, 4, 4, 1, False)
        self.assertEqual(coarse["signed_missed_turns"], 2)
        self.assertEqual(coarse["aliased_intervals"], 2)
        self.assertEqual(coarse["intervals_exceeding_dense_margin"], 2)
        self.assertEqual(coarse["intervals_exceeding_principal_margin"], 0)
        self.assertGreater(upper(coarse["principal_only_phase_rad"]), 12)
        self.assertLess(upper(coarse["windows"]["overall"]["dense_unwrapped_phase_rad"]), 1e-14)
        self.assertEqual(fine["aliased_intervals"], 0)

    def test_radius_offset_extrema_include_a_peak_missed_by_default(self):
        samples = [tuple(map(arb, point)) for point in ((1, 0), (3, 0), (1, 0))]
        model = Model("stuart", "peak", (1., 0.), (2., 0.))
        dense = dense_stuart(samples, model, [arb(1)] * len(samples), 2)
        measurement = score_stuart(samples, dense, 2, 1, 1, True)
        self.assertEqual(upper(measurement["windows"]["overall"]["radius"]), 0)
        offsets = measurement["radius_offset_extremes"]
        self.assertEqual(offsets["min_lower"], "0")
        self.assertEqual(offsets["max_upper"], "2")
        self.assertEqual(offsets["largest_upper_offset_steps"], 1)


if __name__ == "__main__":
    unittest.main()
