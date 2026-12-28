# SPDX-License-Identifier: GPL-3.0-or-later
import math
from fractions import Fraction
import unittest

from flint import arb, ctx
import mpmath as mp

from certificate import absolute_error, compare, odd_pi_band, positive_ratio, verdict
from models import Model, pendulum
from reference import ball_reference, crosscheck, point_oracle


class CertificateTest(unittest.TestCase):
    def test_error_bounds(self):
        self.assertEqual(absolute_error(0,(0,0)),(0,0))
        self.assertEqual(absolute_error(2,(1,3)),(0,1))
        self.assertEqual(absolute_error(4,(1,3)),(1,3))
        self.assertEqual(absolute_error(0,(1,3)),(1,3))
        with self.assertRaises(ValueError):
            absolute_error(0,(3,1))

    def test_boundaries(self):
        self.assertEqual(verdict((1,2),2),"pass")
        self.assertEqual(verdict((1,2),1),"inconclusive")
        self.assertEqual(verdict((1,2),0),"fail")
        self.assertEqual(compare((0,1),(1,2)),"inconclusive")
        self.assertEqual(compare((0,2),(1,3)),"inconclusive")
        self.assertEqual(compare((0,1),(2,3)),"a")
        with self.assertRaises(ValueError):
            positive_ratio((0,1),(0,Fraction(1,10**80)))

    def test_ambiguous_branch(self):
        with ctx.workprec(160):
            self.assertEqual(odd_pi_band(arb(1),arb.pi()),0)
            with self.assertRaises(ArithmeticError):
                odd_pi_band(arb.pi(),arb.pi())
            with self.assertRaises(ArithmeticError):
                ball_reference(Model("pendulum","exact separatrix",(0.,2.)))

    def test_independent_references(self):
        for model in (pendulum(-1e-7),pendulum(1e-7),pendulum(),
                      Model("duffing","A4",(4.,0.)),Model("stuart","a8",(2.,0.),(8.,math.tau)),
                      Model("logistic","r16",(2.,),(16.,))):
            crosscheck(model,160,2401)

    def test_pendulum_time_of_flight(self):
        with mp.workdps(70):
            for delta in (-1e-5,1e-5):
                model=pendulum(delta)
                v0=mp.mpf(model.initial[1])
                k=v0/2
                # Separated energy integral, independent of theta evaluation.
                q,_=point_oracle(model,Fraction(1,2))
                travel=mp.quad(lambda x:1/mp.sqrt(4*k*k-4*mp.sin(x/2)**2),[0,q])
                self.assertLess(abs(travel-mp.mpf(".5")),mp.mpf("1e-64"))
                modulus=k if delta<0 else 1/k
                travel=mp.quad(lambda x:1/mp.sqrt(1-modulus**2*mp.sin(x)**2),
                               [0,mp.pi/4,mp.pi/2])
                target=mp.ellipk(modulus**2)
                self.assertLess(abs(travel-target),mp.mpf("1e-63"))
                if delta<0:
                    _,speed=point_oracle(model,Fraction(str(travel)))
                    self.assertLess(abs(speed),mp.mpf("1e-63"))


if __name__=="__main__":
    unittest.main()
