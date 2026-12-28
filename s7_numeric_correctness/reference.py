# SPDX-License-Identifier: GPL-3.0-or-later
"""Analytic reference formulas with an independent point evaluator and Arb balls."""
from fractions import Fraction
from functools import lru_cache

from flint import acb, arb, ctx, fmpq
import mpmath as mp
import numpy as np
from scipy.special import ellipj, ellipk


def rational(value):
    value = Fraction(value)
    return arb(fmpq(value.numerator, value.denominator))


def bounds(ball):
    if not ball.is_finite():
        raise ArithmeticError("nonfinite enclosure")
    result = []
    for endpoint in (ball.lower(), ball.upper()):
        mantissa, exponent = map(int, endpoint.man_exp())
        result.append(Fraction(mantissa) * Fraction(2)**exponent)
    return tuple(result)


class Elliptic:
    def __init__(self, m):
        if not (0 < m < 1):
            raise ArithmeticError("elliptic parameter not certified in (0,1)")
        self.k = acb(m).elliptic_k().real
        self.tau = acb(0, acb(1-m).elliptic_k().real / self.k)
        self.theta0 = acb(0).modular_theta(self.tau)

    def jacobi(self, u):
        a, b, c, d = acb(u / (2*self.k)).modular_theta(self.tau)
        _, b0, c0, d0 = self.theta0
        return ((c0*a/(b0*d)).real, (d0*b/(b0*d)).real, (d0*c/(c0*d)).real)

    def winding(self, u):
        integer = ((u+self.k)/(2*self.k)).floor().unique_fmpz()
        if integer is None:
            raise ArithmeticError("rotation winding ambiguous")
        return int(integer)


def ball_reference(model):
    z = [rational(v) for v in model.initial]
    parameters = [rational(v) for v in model.parameters]
    if model.case == "logistic":
        return lambda t: (1/(1+(1/z[0]-1)*(-parameters[0]*t).exp()),)
    if model.case == "stuart":
        radius, _ = z
        a, omega = parameters

        def stuart(t):
            r = (1/(1+(1/(radius*radius)-1)*(-2*a*t).exp())).sqrt()
            angle = omega*t
            return r*angle.cos(), r*angle.sin()

        return stuart
    if model.case == "duffing":
        A = z[0]
        omega = (1+A*A).sqrt()
        elliptic = Elliptic(A*A/(2*omega*omega))

        def duffing(t):
            sn, cn, dn = elliptic.jacobi(omega*t)
            return A*cn, -A*omega*sn*dn

        return duffing

    q0, v0 = z[:2]
    if model.initial[1] == 0:
        k = (q0/2).sin()
        elliptic = Elliptic(k*k)

        def ordinary(t):
            sn, cn, _ = elliptic.jacobi(elliptic.k-t)
            return 2*(k*sn).asin(), -2*k*cn

        evaluate = ordinary
    else:
        k = v0/2
        energy_offset = v0*v0/2-2
        if energy_offset < 0:
            elliptic = Elliptic(k*k)

            def libration(t):
                sn, cn, _ = elliptic.jacobi(t)
                return 2*(k*sn).asin(), 2*k*cn

            evaluate = libration
        elif energy_offset > 0:
            elliptic = Elliptic(1/(k*k))

            def rotation(t):
                u = k*t
                winding = elliptic.winding(u)
                sn, _, dn = elliptic.jacobi(u-2*winding*elliptic.k)
                return 2*sn.asin()+2*winding*arb.pi(), 2*k*dn

            evaluate = rotation
        else:
            raise ArithmeticError("energy offset relative to saddle is ambiguous")

    def pendulum(t):
        q, v = evaluate(t)
        # Lifted initial components are independent represented inputs. The
        # x'=f(x) lift reference is used only for bottom-launch initial data.
        return (q, v, q.sin(), q.cos()) if model.lifted else (q, v)

    return pendulum


def empirical_reference(model, t):
    """Fast plotting oracle, independently checked at selected points."""
    z = model.initial
    if model.case == "logistic":
        r, = model.parameters
        return (1/(1+(1/z[0]-1)*np.exp(-r*t)))[:, None]
    if model.case == "stuart":
        a, omega = model.parameters
        r = np.sqrt(1/(1+(1/z[0]**2-1)*np.exp(-2*a*t)))
        return np.column_stack((r*np.cos(omega*t), r*np.sin(omega*t)))
    if model.case == "duffing":
        A = z[0]
        omega = np.sqrt(1+A*A)
        sn, cn, dn, _ = ellipj(omega*t, A*A/(2*omega*omega))
        return np.column_stack((A*cn, -A*omega*sn*dn))
    if z[1] == 0:
        k = np.sin(z[0]/2)
        sn, cn, _, _ = ellipj(ellipk(k*k)-t, k*k)
        q, v = 2*np.arcsin(k*sn), -2*k*cn
    else:
        k = z[1]/2
        if k < 1:
            sn, cn, _, _ = ellipj(t, k*k)
            q, v = 2*np.arcsin(k*sn), 2*k*cn
        else:
            m = 1/(k*k)
            K = ellipk(m)
            cycles = np.floor((k*t+K)/(2*K))
            _, _, dn, phi = ellipj(k*t-2*cycles*K, m)
            q, v = 2*phi+2*np.pi*cycles, 2*k*dn
    return (np.column_stack((q, v, np.sin(q), np.cos(q))) if model.lifted
            else np.column_stack((q, v)))


def point_oracle(model, time):
    """mpmath cross-check. Rotation is signed using cn, with explicit winding."""
    z = tuple(mp.mpf(value) for value in model.initial)
    t = mp.mpf(time.numerator)/time.denominator
    if model.case == "logistic":
        # Equivalent separated odds form, using a positive exponential.
        odds = mp.exp(mp.mpf(model.parameters[0])*t)
        return (z[0]*odds/(1+z[0]*(odds-1)),)
    if model.case == "stuart":
        a, w = map(mp.mpf, model.parameters)
        e = mp.exp(2*a*t)
        u = z[0]*mp.sqrt(e/(1+z[0]**2*(e-1)))*mp.exp(mp.j*w*t)
        return u.real, u.imag
    if model.case == "duffing":
        A = z[0]
        omega = mp.sqrt(1+A*A)
        m = A*A/(2*omega**2)
        q = lambda u: A*mp.ellipfun("cn", omega*u, m)
        return q(t), mp.diff(q, t)
    if z[1] == 0:
        k = mp.sin(z[0]/2)
        q = lambda u: 2*mp.asin(k*mp.ellipfun("sn", mp.ellipk(k*k)-u, k*k))
        angle, v = q(t), mp.diff(q, t)
    else:
        k = z[1]/2
        if k < 1:
            q = lambda u: 2*mp.asin(k*mp.ellipfun("sn", u, k*k))
            angle, v = q(t), mp.diff(q, t)
        else:
            m = 1/k**2
            K = mp.ellipk(m)
            winding = mp.floor((k*t+K)/(2*K))
            u = k*t-2*K*winding
            sn, cn, dn = (mp.ellipfun(kind, u, m) for kind in ("sn", "cn", "dn"))
            angle, v = 2*mp.atan2(sn, cn)+2*mp.pi*winding, 2*k*dn
    if model.lifted:
        return angle, v, mp.sin(angle), mp.cos(angle)
    return angle, v


def crosscheck(model, rate, count):
    """Check start, midpoints, and endpoint against higher-precision mpmath."""
    starts = [rational(x) for x in model.initial]
    times = [Fraction(n, rate) for n in sorted({0, 1, count//4, count//2, count-1}) if n < count]
    with ctx.workprec(160), mp.workdps(75):
        evaluate = ball_reference(model)
        for enclosure, value in zip(evaluate(arb(0)), starts, strict=True):
            if not enclosure.contains(value):
                raise ArithmeticError("analytic reference does not enclose the initial state")
        for t in times:
            reference = evaluate(rational(t))
            expected = point_oracle(model, t)
            for ball, x in zip(reference, expected, strict=True):
                lo, hi = bounds(ball)
                lower, upper = (mp.mpf(v.numerator)/v.denominator for v in (lo, hi))
                guard = mp.mpf("1e-68")
                if not lower-guard <= x <= upper+guard:
                    raise ArithmeticError(f"independent reference discrepancy at {t}")


def scored_grid(model, rate, count):
    """Read an exact rational slice of the common validated reference grid."""
    common_rates = {"pendulum":160,"stuart":320,"duffing":320,"logistic":128}
    common_horizons = {"pendulum":100,"stuart":50,"duffing":200,"logistic":16}
    common_rate = common_rates[model.case]
    horizon = common_horizons[model.case]
    if common_rate%rate or (count-1)/rate>horizon:
        return _ball_grid(model,rate,count)
    stride=common_rate//rate
    return _cached_grid(model,common_rate,common_rate*horizon+1)[:count*stride:stride]


def _ball_grid(model,rate,count):
    points=np.empty((count,len(model.initial)))
    crosscheck(model,rate,count)
    with ctx.workprec(160):
        evaluate=ball_reference(model)
        radius_limit=rational(Fraction("5e-31"))
        for n in range(count):
            balls=evaluate(arb(fmpq(n,rate)))
            for i,ball in enumerate(balls):
                if not ball.is_finite() or ball.rad() > radius_limit:
                    raise ArithmeticError(f"reference ball width exceeds budget at {n}/{rate}")
                points[n,i]=float(ball.mid())
    points[0]=model.initial
    return points


_cached_grid=lru_cache(maxsize=28)(_ball_grid)


@lru_cache(maxsize=32)
def period(model):
    """Analytic period (a rotation period is a 2π advance)."""
    with ctx.workprec(160):
        q0,v0=map(rational,model.initial[:2])
        if model.case=="duffing":
            omega=(1+q0*q0).sqrt()
            parameter=q0*q0/(2*omega*omega)
            return float((4*acb(parameter).elliptic_k().real/omega).mid())
        if model.case!="pendulum":
            raise ValueError("period is defined here for the pendulum and Duffing models")
        k=(q0/2).sin() if model.initial[1]==0 else v0/2
        if k<1:
            return float((4*acb(k*k).elliptic_k().real).mid())
        if k>1:
            return float((2*acb(1/(k*k)).elliptic_k().real/k).mid())
        raise ArithmeticError("period branch is ambiguous")
