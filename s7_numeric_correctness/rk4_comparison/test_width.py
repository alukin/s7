# SPDX-License-Identifier: GPL-3.0-or-later
import unittest

from flint import arb, ctx

from width import binary128


class Binary128ReaderTest(unittest.TestCase):
    def test_bit_below_binary64_precision_is_preserved(self):
        with ctx.workprec(192):
            adjacent = 1+arb((1, -112))
            self.assertEqual(binary128(1, 0x3fff000000000000), adjacent)
            self.assertEqual(binary128(1, 0xbfff000000000000), -adjacent)

    def test_subnormal_and_nonfinite(self):
        with ctx.workprec(192):
            self.assertEqual(binary128(1, 0), arb((1, -16494)))
            self.assertEqual(binary128(0, 0), 0)
            with self.assertRaises(ArithmeticError):
                binary128(0, 0x7fff000000000000)


if __name__ == "__main__":
    unittest.main()
