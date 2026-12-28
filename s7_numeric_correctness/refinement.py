#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Evaluate the lifted Gauss discrete scheme at high precision near its error plateau."""
import argparse
from pathlib import Path

import mpmath as mp

from models import pendulum
from reference import scored_grid
from run import write_json


def lifted_gauss_states(model, rate, duration, *, digits=55, represented_tableau=False):
    """Yield the high-precision states and preceding Picard iteration counts."""
    if rate<40:
        raise ValueError("high-precision Picard stage replay is scoped to >=40 Hz")
    with mp.workdps(digits):
        h=mp.mpf(1/rate)
        q,v,s,c=map(mp.mpf,model.initial)
        a11=mp.mpf(".25")
        if represented_tableau:
            a12=mp.mpf(.25-0.28867513459481288225)
            a21=mp.mpf(.25+0.28867513459481288225)
        else:
            a12=a11-mp.sqrt(3)/6
            a21=a11+mp.sqrt(3)/6
        h11,h12,h21=h*a11,h*a12,h*a21
        tolerance=mp.mpf(10)**(11-digits)
        yield (q,v,s,c), 0
        for n in range(rate*duration):
            va,sa,ca=vb,sb,cb=v,s,c
            for j in range(60):
                fsa,fca=ca*va,-sa*va
                fsb,fcb=cb*vb,-sb*vb
                proposal=(v-h11*sa-h12*sb,s+h11*fsa+h12*fsb,c+h11*fca+h12*fcb,
                          v-h21*sa-h11*sb,s+h21*fsa+h11*fsb,c+h21*fca+h11*fcb)
                error=max(abs(left-right) for left,right in zip(proposal,(va,sa,ca,vb,sb,cb),strict=True))
                va,sa,ca,vb,sb,cb=proposal
                if error<tolerance:
                    break
            else:
                raise ArithmeticError(f"high-precision stages did not converge at {n}")
            q += h*(va+vb)/2
            v -= h*(sa+sb)/2
            s += h*(ca*va+cb*vb)/2
            c -= h*(sa*va+sb*vb)/2
            yield (q,v,s,c), j+1


def lifted_gauss(delta, rate, duration):
    model=pendulum(delta,True)
    scores=scored_grid(model,rate,rate*duration+1)
    maximum=0.
    iterations=0
    for (state,count),exact in zip(lifted_gauss_states(model,rate,duration),scores,strict=True):
        maximum=max(maximum,float(abs(state[0]-float(exact[0]))))
        iterations=max(iterations,count)
    return {"delta":delta,"rate":rate,"duration":duration,"step_binary64":(1/rate).hex(),
            "digits":55,"stage_picard_tol":"1.0e-44",
            "max_iterations":iterations,"max_abs_angle_error":maximum}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--delta",type=float,default=-1e-5)
    parser.add_argument("--rate",type=int,default=160)
    parser.add_argument("--seconds",type=int,default=100)
    parser.add_argument("--output",type=Path,required=True)
    args=parser.parse_args()
    write_json(args.output,lifted_gauss(args.delta,args.rate,args.seconds))


if __name__=="__main__":
    main()
