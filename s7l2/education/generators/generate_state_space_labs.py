#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: CC0-1.0
"""CT09–CT14: identification, state space, pole placement, LQR, observer, robustness.

Unlike the other education generators this one needs numpy and scipy: the
controller and observer gains are designed OFFLINE here, with published
library routines, and written into the diagrams as literal parameters:

  * exact zero-order-hold models     scipy.signal.cont2discrete(method='zoh')
  * pole placement (state feedback)  scipy.signal.place_poles
  * observer gains (the dual)        scipy.signal.place_poles on (Aᵀ, Cᵀ)
  * discrete LQR                     scipy.linalg.solve_discrete_are,
                                     K = (R + BᵀPB)⁻¹ BᵀPA
  * least squares                    numpy.linalg.lstsq
  * stability boundaries             scipy.optimize.brentq on the spectral radius

The same values, the derived quantities a student predicts (margins, costs,
ripple amplitudes, fitted parameters) and the library versions are written to
s7tests/fixtures/education_state_space_design.json. The C++ test recomputes
every one of them independently (closed-form ZOH, Ackermann's formula,
Riccati iteration, Jury bounds, normal equations) and compares.

    python3 -m venv /tmp/ref-venv && /tmp/ref-venv/bin/pip install numpy scipy
    /tmp/ref-venv/bin/python -B education/generators/generate_state_space_labs.py          # write
    /tmp/ref-venv/bin/python -B education/generators/generate_state_space_labs.py --check  # compare
"""
import argparse
import json
import math
import sys
from pathlib import Path

import numpy as np
import scipy
import scipy.linalg as la
import scipy.signal as sg
from scipy.optimize import brentq

from generate_foundations import diagram_path, Drawing
from generate_linear_labs import note_height

ROOT = Path(__file__).resolve().parents[2]
FIXTURE = ROOT / 's7tests' / 'fixtures' / 'education_state_space_design.json'
MIT = 'https://introcontrol.mit.edu/_static/fall26/lectures/{}.pdf'
FBS = 'http://www.cds.caltech.edu/~murray/books/AM08/pdf/fbs-{}_24Jul2020.pdf'
LABS = {
    'CT09': ('ct09_identification', 'CT09-identification', 'Which parameters can the data reveal?', .1, 20),
    'CT10': ('ct10_state_space_modes', 'CT10-state-space-modes', 'Two temperatures, two modes', .1, 40),
    'CT11': ('ct11_pole_placement', 'CT11-pole-placement', 'Where can feedback put the poles?', .1, 6),
    'CT12': ('ct12_lqr', 'CT12-lqr', 'What does a quadratic cost choose?', .1, 10),
    'CT13': ('ct13_state_observer', 'CT13-state-observer', 'Estimating the speed nobody measures', .1, 10),
    'CT14': ('ct14_robustness', 'CT14-robustness', 'How wrong may the model be?', .01, 10),
}

# ---------------------------------------------------------------- the physics
H = 0.1                       # controller and model sample interval, s
MOTOR_TAU, MOTOR_GAIN = .5, 2.0   # DC motor: τ ω' = −ω + K u, θ' = ω (s, rad/s per V)
PLACED = (-4 + 4j, -4 - 4j)   # CT11 desired continuous poles, 1/s (ζ = 0.707)
TANK_TAU, TANK_TARGET = 1.0, .6   # CT11 twin tanks; the only pole feedback can move
LQR_Q, LQR_R = ((1.0, 0.0), (0.0, 0.0)), (1.0, .01)   # CT12: Q = diag(1, 0), two R
OBSERVERS = {'fast': (.2, .3), 'slow': (.8, .85)}   # CT13 observer poles (z-plane)
SPEED_ONLY_POLE = .5
RIPPLE, INPUT_HZ, RIPPLE_HZ = .02, .2, 2.5          # CT13 sensor ripple rad, input and ripple Hz
FINE = .01                    # CT14 model rate: a 100 Hz "continuous" plant
THERMAL = np.array([[-1.1, 1.0], [1.0, -1.1]]), np.array([[1.0], [0.0]])   # CT10, 1/s and K/(W·s)
PRBS = dict(order=7, seed=91, bit_time=.2, low=-1.0, high=1.0)


def zoh(ac, bc, h):
    n = len(ac)
    a, b, *_ = sg.cont2discrete((np.asarray(ac, float), np.asarray(bc, float), np.eye(n), np.zeros((n, 1))), h, method='zoh')
    return a, b


def motor(tau=MOTOR_TAU, gain=MOTOR_GAIN, h=H):
    return zoh([[0, 1], [0, -1 / tau]], [[0], [gain / tau]], h)


def rho(m):
    return float(max(abs(np.linalg.eigvals(m))))


def rows(m):
    return [[float(v) for v in row] for row in np.atleast_2d(m)]


def prbs_bits(n):
    """The documented LFSR (docs/SIGNAL_SOURCES.md), only to design CT09's data."""
    order, state, per_bit = PRBS['order'], PRBS['seed'], round(PRBS['bit_time'] / H)
    mask, out = (1 << order) - 1, []
    for k in range(n):
        out.append(PRBS['high'] if state >> (order - 1) & 1 else PRBS['low'])
        if (k + 1) % per_bit == 0:
            state = ((state << 1) | ((state >> (order - 1) ^ state >> (order - 2)) & 1)) & mask
    return np.array(out)


def design():
    d = {'versions': {'numpy': np.__version__, 'scipy': scipy.__version__}, 'h': H}
    # CT09: motor speed alone, y[n+1] = a y[n] + b u[n].
    a, b = (float(v[0, 0]) for v in zoh([[-1 / MOTOR_TAU]], [[MOTOR_GAIN / MOTOR_TAU]], H))
    n = round(LABS['CT09'][4] / H)
    u = {'prbs': prbs_bits(n), 'step': np.where(np.arange(n) >= 5, 1.0, 0.0), 'rest': np.ones(n)}
    fits = {}
    for name, inp in u.items():
        y = np.zeros(n)
        y[0] = MOTOR_GAIN if name == 'rest' else 0.0
        for k in range(n - 1):
            y[k + 1] = a * y[k] + b * inp[k]
        phi = np.column_stack([y[:-1], inp[:-1]])
        theta, _, rank, sv = np.linalg.lstsq(phi, y[1:])
        fits[name] = dict(estimate=[float(v) for v in theta], rank=int(rank), singular_values=[float(v) for v in sv])
    d['ct09'] = dict(a=a, b=b, rest_level=MOTOR_GAIN, guess=[1 - H / MOTOR_TAU, MOTOR_GAIN * H / MOTOR_TAU], fits=fits, prbs=PRBS)
    # CT10: two thermal masses; modes from numpy.linalg.eig, scaled so v = (1, ±1).
    ad, bd = zoh(*THERMAL, H)
    lam, vec = np.linalg.eig(ad)
    order = np.argsort(-lam.real)
    lam, vec = lam[order].real, vec[:, order].real
    vec = vec / vec[0]
    beta = np.linalg.solve(vec, bd).ravel()
    q0 = np.linalg.solve(vec, [2.0, 0.0])
    d['ct10'] = dict(A=rows(ad), B=[float(v) for v in bd.ravel()], eigenvalues=[float(v) for v in lam],
                     eigenvectors=rows(vec.T), beta=[float(v) for v in beta], q0=[float(v) for v in q0],
                     x0=[2.0, 0.0], heater=.5, euler_A=rows(np.eye(2) + H * THERMAL[0]), euler_B=[float(v) for v in (H * THERMAL[1]).ravel()],
                     steady_state=[float(v) for v in (-np.linalg.solve(THERMAL[0], THERMAL[1]) * .5).ravel()])
    # CT11: pole placement on the motor; the twin tanks are uncontrollable.
    am, bm = motor()
    z = np.exp(np.array(PLACED) * H)
    k = sg.place_poles(am, bm, z).gain_matrix
    p, bt = (float(v[0, 0]) for v in zoh([[-1 / TANK_TAU]], [[1 / TANK_TAU]], H))
    tank_a, tank_b = np.diag([p, p]), np.array([[bt], [bt]])
    tank_k = (p - TANK_TARGET) / (2 * bt)
    # place_poles is not told the system is uncontrollable: record what it returns.
    try:
        attempt = sg.place_poles(tank_a, tank_b, [.6, .7])
        tank_place = dict(raised=False, max_abs_gain=float(abs(attempt.gain_matrix).max()),
                          max_pole_error=float(max(abs(attempt.computed_poles - np.array([.6, .7])))))
    except Exception as error:  # noqa: BLE001 — a refusal is a valid outcome too
        tank_place = dict(raised=True, error=type(error).__name__)
    d['ct11'] = dict(A=rows(am), B=[float(v) for v in bm.ravel()], desired=[[float(v.real), float(v.imag)] for v in z],
                     K=[float(v) for v in k.ravel()], closed=sorted([[float(v.real), float(v.imag)] for v in np.linalg.eigvals(am - bm @ k)]),
                     rank_motor=int(np.linalg.matrix_rank(np.hstack([bm, am @ bm]))),
                     tank_p=p, tank_b=bt, tank_k=tank_k, rank_tanks=int(np.linalg.matrix_rank(np.hstack([tank_b, tank_a @ tank_b]))),
                     tank_closed=sorted(float(v.real) for v in np.linalg.eigvals(tank_a - tank_b @ np.array([[tank_k, tank_k]]))),
                     tank_place_poles=tank_place)
    # CT12: discrete LQR for two R; costs of each gain under both weightings.
    q = np.array(LQR_Q)
    x0 = np.array([1.0, 0.0])
    loops = {}
    for name, r in zip(('gentle', 'aggressive'), LQR_R):
        pm = la.solve_discrete_are(am, bm, q, np.array([[r]]))
        kk = la.solve(r + bm.T @ pm @ bm, bm.T @ pm @ am)
        acl = am - bm @ kk
        angle = la.solve_discrete_lyapunov(acl.T, q)
        effort = la.solve_discrete_lyapunov(acl.T, kk.T @ kk)
        loops[name] = dict(R=r, P=rows(pm), K=[float(v) for v in kk.ravel()], poles=sorted([[float(v.real), float(v.imag)] for v in np.linalg.eigvals(acl)]),
                           sum_angle_sq=float(x0 @ angle @ x0), sum_effort_sq=float(x0 @ effort @ x0), peak_command=float(abs(kk @ x0)[0]))
    for name, loop in loops.items():
        loop['cost'] = {other: loop['sum_angle_sq'] + loops[other]['R'] * loop['sum_effort_sq'] for other in loops}
    d['ct12'] = dict(Q=[list(r) for r in LQR_Q], x0=list(x0), loops=loops)
    # CT13: Luenberger observers by pole placement on the dual system.
    c = np.array([[1.0, 0.0]])
    observers = {}
    w = 2 * math.pi * RIPPLE_HZ * H
    for name, poles in OBSERVERS.items():
        ll = sg.place_poles(am.T, c.T, poles).gain_matrix.T
        al = am - ll @ c
        g = -np.linalg.solve(np.exp(1j * w) * np.eye(2) - al, ll).ravel()
        observers[name] = dict(L=[float(v) for v in ll.ravel()], poles=sorted(float(v.real) for v in np.linalg.eigvals(al)),
                               A=rows(al), B=rows(np.hstack([bm, ll])),
                               ripple_gain=[[float(v.real), float(v.imag)] for v in g],
                               ripple_amplitude=[float(abs(v) * RIPPLE) for v in g])
    ls = np.array([[am[0, 1]], [am[1, 1] - SPEED_ONLY_POLE]])
    cs = np.array([[0.0, 1.0]])
    observers['speed_only'] = dict(L=[float(v) for v in ls.ravel()], A=rows(am - ls @ cs), B=rows(np.hstack([bm, ls])),
                                   poles=sorted(float(v.real) for v in np.linalg.eigvals(am - ls @ cs)),
                                   rank_observability=int(np.linalg.matrix_rank(np.vstack([cs, cs @ am]))))
    d['ct13'] = dict(observers=observers, x0=[.5, 0.0], ripple=RIPPLE, ripple_hz=RIPPLE_HZ, input_hz=INPUT_HZ,
                     rank_observability=int(np.linalg.matrix_rank(np.vstack([c, c @ am]))))
    # CT14: the CT11 gains at a 100 Hz plant model, held by a slower clock.
    robust = {}
    for name, tau in (('nominal', MOTOR_TAU), ('light', MOTOR_TAU / 2), ('heavy', 2 * MOTOR_TAU)):
        a1, b1 = motor(tau)

        def loop(hc, g=1.0, tau=tau):
            ah, bh = motor(tau, h=hc)
            return rho(ah - g * bh @ k)
        af, bf = motor(tau, h=FINE)
        unstable_m = next(m for m in range(10, 400) if loop(m / 100) >= 1)   # first unstable whole-sample interval
        stable_m = unstable_m - 1
        robust[name] = dict(tau=tau, A=rows(af), B=[float(v) for v in bf.ravel()], rho=loop(H),
                            gain_max=brentq(lambda g: rho(a1 - g * b1 @ k) - 1, 1, 50, xtol=1e-14),
                            interval_max=brentq(lambda hc: loop(hc) - 1, stable_m / 100, unstable_m / 100, xtol=1e-14),
                            last_stable_m=stable_m, rho_last_stable=loop(stable_m / 100), rho_first_unstable=loop((stable_m + 1) / 100))
    d['ct14'] = dict(fine=FINE, robust=robust, clock_phase=.005, controller_scale_edit=3.5)
    return d


# ------------------------------------------------------------------ drawings
class Lab(Drawing):
    def wire_from(self, source, port_out, target, port_in=0, *, observer=False):
        if not observer:
            self.connections.append(dict(from_element=source, from_port=port_out, to_element=target, to_port=port_in))
        self.wires.append(dict(id=f'w{len(self.wires)}', **{'from': {'port': [source, 'out', port_out]},
                                                            'to': {'port': [target, 'in', port_in]}}, bends=[]))

    def scope(self, channels, x, y, ident, title):
        """channels: (name, source, source_port, unit)."""
        self.nodes.append(dict(id=ident, position=[x, y], observer=True, type='Scope', title=title,
                               params=dict(channel_count=len(channels), channel_names=[c[0] for c in channels],
                                           channel_units=[c[3] for c in channels])))
        for port, (_, source, out, _) in enumerate(channels):
            self.wire_from(source, out, ident, port, observer=True)

    def state_space(self, ident, a, b, c, x0, inputs, outputs, rate, x, y, title):
        self.element(ident, 'StateSpace', dict(A=rows(a), B=rows(b), C=rows(c), initial_state=[float(v) for v in x0],
                                               input_names=inputs, output_names=outputs, design_rate_hz=rate), x, y, title)


def g(v):
    return f'{v:.6g}'


def make(lab, d):
    ident, slug, title, h, duration = LABS[lab]
    L = Lab()
    y0 = 0  # rows are placed relative to the notes below
    if lab == 'CT09':
        c = d['ct09']
        a, b = c['a'], c['b']
        one = dict(A=[[a]], B=[[b]], C=[[1.0]])
        L.element('prbs', 'PRBSGenerator', dict(PRBS), 4, 0, 'PRBS7 voltage, ±1 V, 0.2 s bits')
        L.state_space('motor_prbs', one['A'], one['B'], one['C'], [0], ['voltage'], ['speed'], 10, 22, 0, 'Motor speed (unknown a, b)')
        L.element('step', 'StepGenerator', dict(initial_value=0, final_value=1, start_time=.5), 4, 8, 'Step 0 → 1 V at 0.5 s')
        L.state_space('motor_step', one['A'], one['B'], one['C'], [0], ['voltage'], ['speed'], 10, 22, 8, 'Same motor, step input')
        L.element('hold', 'Constant', dict(value=1), 4, 16, 'Constant 1 V')
        L.state_space('motor_rest', one['A'], one['B'], one['C'], [c['rest_level']], ['voltage'], ['speed'], 10, 22, 16,
                      'Same motor, already at rest at 2 rad/s')
        L.wire('prbs', 'motor_prbs'); L.wire('step', 'motor_step'); L.wire('hold', 'motor_rest')
        L.element('a_hat', 'Gain', dict(factor=c['guess'][0]), 40, 0, 'Your â: Euler guess 1 − h/τ')
        L.element('b_hat', 'Gain', dict(factor=c['guess'][1]), 40, 8, 'Your b̂: Euler guess K h/τ')
        L.element('one_step', 'Adder', dict(weights=[1, 1]), 54, 4, 'â·y[n] + b̂·u[n]')
        L.element('prediction', 'Delay', dict(initial_value=0), 68, 4, 'Prediction of y[n+1]: starts 0')
        L.element('residual', 'Adder', dict(weights=[1, -1]), 82, 4, 'Residual y − prediction')
        L.wire('motor_prbs', 'a_hat'); L.wire('prbs', 'b_hat'); L.wire('a_hat', 'one_step'); L.wire('b_hat', 'one_step', 1)
        L.wire('one_step', 'prediction'); L.wire('motor_prbs', 'residual'); L.wire('prediction', 'residual', 1)
        L.scope([('prbs', 'prbs', 0, 'V'), ('prbs_speed', 'motor_prbs', 0, 'rad/s'), ('step', 'step', 0, 'V'),
                 ('step_speed', 'motor_step', 0, 'rad/s'), ('rest_speed', 'motor_rest', 0, 'rad/s')], 40, 16, 'data_scope',
                'Recorded data: inputs (V) and speeds (rad/s)')
        L.scope([('speed', 'motor_prbs', 0, 'rad/s'), ('prediction', 'prediction', 0, 'rad/s'), ('residual', 'residual', 0, 'rad/s')],
                68, 16, 'model_scope', 'One-step prediction and residual (rad/s)')
        question = 'Fit y[n+1] = a·y[n] + b·u[n] to three records. Which ones determine both a and b?'
        prediction = (f'True motor: a = e^(−h/τ) = {g(a)}, b = K(1 − a) = {g(b)}. The Euler guess (0.8, 0.4) leaves a residual. '
                      'The rest record has y = 2u at every sample: only the ratio b/(1 − a) = 2 rad/s per V is identifiable.')
        experiment = f'Select a_hat, F4, enter {a!r}, then b_hat {b!r}. Rerun: the residual vanishes.'
        third = ('PRBS excitation', 'qrc:/s7studio/help/docs/SIGNAL_SOURCES.md')
        handout = 'Linearity_Parameter_Identification'
        sheet = (520, 330)
    elif lab == 'CT10':
        c = d['ct10']
        A, B, lam, beta, q0 = c['A'], c['B'], c['eigenvalues'], c['beta'], c['q0']
        L.element('heater', 'Constant', dict(value=c['heater']), 4, 6, 'Heater power 0.5 W into mass 1')
        L.element('next_T1', 'Adder', dict(weights=[A[0][0], A[0][1], B[0]]), 22, 0, 'T1 next = row 1 of [A | B]')
        L.element('T1', 'Delay', dict(initial_value=c['x0'][0]), 38, 0, 'T1: starts 2 K')
        L.element('next_T2', 'Adder', dict(weights=[A[1][0], A[1][1], B[1]]), 22, 10, 'T2 next = row 2 of [A | B]')
        L.element('T2', 'Delay', dict(initial_value=c['x0'][1]), 38, 10, 'T2: starts 0 K')
        for row in ('T1', 'T2'):
            L.wire('T1', 'next_' + row, 0); L.wire('T2', 'next_' + row, 1); L.wire('heater', 'next_' + row, 2); L.wire('next_' + row, row)
        L.state_space('block', A, [[v] for v in B], np.eye(2), c['x0'], ['heater'], ['T1', 'T2'], 10, 22, 20,
                      'StateSpace block: same A, B; C = I')
        L.wire('heater', 'block')
        L.element('next_common', 'Adder', dict(weights=[lam[0], beta[0]]), 56, 0, f'Common mode: λ₁ = {g(lam[0])}')
        L.element('common', 'Delay', dict(initial_value=q0[0]), 72, 0, 'q₁: starts 1 K')
        L.element('next_difference', 'Adder', dict(weights=[lam[1], beta[1]]), 56, 10, f'Difference mode: λ₂ = {g(lam[1])}')
        L.element('difference', 'Delay', dict(initial_value=q0[1]), 72, 10, 'q₂: starts 1 K')
        for mode in ('common', 'difference'):
            L.wire(mode, 'next_' + mode); L.wire('heater', 'next_' + mode, 1); L.wire('next_' + mode, mode)
        L.element('modal_T2', 'Adder', dict(weights=[1, -1]), 86, 5, 'T2 = q₁ − q₂ (eigenvectors)')
        L.element('residual', 'Adder', dict(weights=[1, -1]), 86, 14, 'T2 minus modal T2')
        L.wire('common', 'modal_T2'); L.wire('difference', 'modal_T2', 1); L.wire('T2', 'residual'); L.wire('modal_T2', 'residual', 1)
        L.scope([('T1', 'T1', 0, 'K'), ('T2', 'T2', 0, 'K'), ('block_T1', 'block', 0, 'K'), ('block_T2', 'block', 1, 'K')],
                40, 22, 'temperature_scope', 'Temperatures above ambient (K)')
        L.scope([('common', 'common', 0, 'K'), ('difference', 'difference', 0, 'K'), ('modal_T2', 'modal_T2', 0, 'K'),
                 ('residual', 'residual', 0, 'K')], 70, 22, 'mode_scope', 'Modes and their superposition (K)')
        question = 'Two coupled masses: can the response be split into two independent exponentials?'
        prediction = (f'λ₁ = e^(−0.1h) = {g(lam[0])} (both masses together), λ₂ = e^(−2.1h) = {g(lam[1])} (their difference). '
                      'T2 = q₁ − q₂, so the residual is 0 K. q₁: 1 → 2.5 K, q₂: 1 → 0.119 K; T1 → 2.619 K, T2 → 2.381 K.')
        experiment = 'Set heater 0 and both T1/T2 and block start values to 1 K, common to 1, difference to 0: only λ₁ remains.'
        third = ('Feedback Systems ch. 6', FBS.format('linsys'))
        handout = 'Second_Order_Systems_Matrix_Powers_and_Evalues'
        sheet = (540, 330)
    elif lab == 'CT11':
        c = d['ct11']
        k1, k2 = c['K']
        L.element('reference', 'StepGenerator', dict(initial_value=0, final_value=1, start_time=.5), 4, 0, 'Reference: 1 rad at 0.5 s')
        L.element('error', 'Adder', dict(weights=[1, -1]), 18, 0, 'Angle error r − θ')
        L.element('k1', 'Gain', dict(factor=k1), 32, 0, f'k₁ = {g(k1)} V/rad')
        L.element('k2', 'Gain', dict(factor=k2), 32, 10, f'k₂ = {g(k2)} V·s/rad')
        L.element('command', 'Adder', dict(weights=[1, -1]), 46, 4, 'Voltage u = k₁(r − θ) − k₂ω')
        L.state_space('motor', c['A'], [[v] for v in c['B']], np.eye(2), [0, 0], ['voltage'], ['angle', 'speed'], 10, 60, 4,
                      'Motor, exact ZOH at h = 0.1 s')
        L.wire('reference', 'error'); L.wire_from('motor', 0, 'error', 1); L.wire('error', 'k1'); L.wire_from('motor', 1, 'k2')
        L.wire('k1', 'command'); L.wire('k2', 'command', 1); L.wire('command', 'motor')
        L.state_space('tanks', np.diag([c['tank_p']] * 2), [[c['tank_b']], [c['tank_b']]], np.eye(2), [1, 0], ['pump'],
                      ['level_1', 'level_2'], 10, 60, 20, 'Twin tanks, one pump: uncontrollable')
        L.element('tank_k1', 'Gain', dict(factor=c['tank_k']), 32, 18, f'Tank gain on level 1: {g(c["tank_k"])}')
        L.element('tank_k2', 'Gain', dict(factor=c['tank_k']), 32, 26, f'Tank gain on level 2: {g(c["tank_k"])}')
        L.element('pump', 'Adder', dict(weights=[-1, -1]), 46, 22, 'Pump = −(k₁ℓ₁ + k₂ℓ₂)')
        L.element('tank_difference', 'Adder', dict(weights=[1, -1]), 76, 18, 'ℓ₁ − ℓ₂')
        L.element('tank_common', 'Adder', dict(weights=[.5, .5]), 76, 26, '(ℓ₁ + ℓ₂)/2')
        L.wire_from('tanks', 0, 'tank_k1'); L.wire_from('tanks', 1, 'tank_k2'); L.wire('tank_k1', 'pump'); L.wire('tank_k2', 'pump', 1)
        L.wire('pump', 'tanks'); L.wire_from('tanks', 0, 'tank_difference'); L.wire_from('tanks', 1, 'tank_difference', 1)
        L.wire_from('tanks', 0, 'tank_common'); L.wire_from('tanks', 1, 'tank_common', 1)
        L.scope([('reference', 'reference', 0, 'rad'), ('angle', 'motor', 0, 'rad'), ('speed', 'motor', 1, 'rad/s'),
                 ('command', 'command', 0, 'V')], 76, 4, 'motor_scope', 'Motor: placed poles')
        L.scope([('level_1', 'tanks', 0, 'm'), ('level_2', 'tanks', 1, 'm'), ('difference', 'tank_difference', 0, 'm'),
                 ('common', 'tank_common', 0, 'm'), ('pump', 'pump', 0, 'm')], 90, 22, 'tank_scope', 'Tanks: the difference ignores the pump')
        zr, zi = c['desired'][0]
        question = 'Feedback u = −Kx moves the poles of A − BK. Which poles can it move?'
        prediction = (f'Motor: rank [B AB] = 2; K = ({g(k1)}, {g(k2)}) puts both poles at {zr:.4f} ± {abs(zi):.4f}j = e^((−4±4j)h). '
                      f'Tanks: rank 1; ℓ₁ − ℓ₂ decays as {g(c["tank_p"])}ⁿ whatever the gains; only (ℓ₁+ℓ₂)/2 moves, to 0.6ⁿ.')
        experiment = 'Select tank_k1, F4, change it to 5 and rerun. Which tank curve changes, and which does not?'
        third = ('Feedback Systems ch. 7', FBS.format('statefbk'))
        handout = 'Metric_Based_Design_and_State_Space'
        sheet = (560, 330)
    elif lab == 'CT12':
        c = d['ct12']
        for row, (name, loop) in enumerate(c['loops'].items()):
            y = 14 * row
            k1, k2 = loop['K']
            L.state_space(name + '_motor', d['ct11']['A'], [[v] for v in d['ct11']['B']], np.eye(2), c['x0'], ['voltage'],
                          ['angle', 'speed'], 10, 4, y + 3, f'{name.capitalize()} loop motor: θ(0) = 1 rad')
            L.element(name + '_k1', 'Gain', dict(factor=k1), 20, y, f'k₁ = {g(k1)} (R = {loop["R"]:g})')
            L.element(name + '_k2', 'Gain', dict(factor=k2), 20, y + 7, f'k₂ = {g(k2)}')
            L.element(name + '_command', 'Adder', dict(weights=[-1, -1]), 34, y + 3, 'u = −k₁θ − k₂ω')
            L.wire_from(name + '_motor', 0, name + '_k1'); L.wire_from(name + '_motor', 1, name + '_k2')
            L.wire(name + '_k1', name + '_command'); L.wire(name + '_k2', name + '_command', 1); L.wire(name + '_command', name + '_motor')
            L.element(name + '_angle_sq', 'Multiply', {}, 48, y, 'θ²')
            L.element(name + '_effort_sq', 'Multiply', {}, 48, y + 7, 'u²')
            L.wire_from(name + '_motor', 0, name + '_angle_sq'); L.wire_from(name + '_motor', 0, name + '_angle_sq', 1)
            L.wire(name + '_command', name + '_effort_sq'); L.wire(name + '_command', name + '_effort_sq', 1)
            L.element(name + '_angle_sum', 'Accumulator', {}, 62, y, 'Σθ² (rad²)')
            L.element(name + '_effort_sum', 'Accumulator', {}, 62, y + 7, 'Σu² (V²)')
            L.wire(name + '_angle_sq', name + '_angle_sum'); L.wire(name + '_effort_sq', name + '_effort_sum')
            L.element(name + '_cost', 'Adder', dict(weights=[1, loop['R']]), 76, y + 3, f'J = Σθ² + {loop["R"]:g}·Σu²')
            L.wire(name + '_angle_sum', name + '_cost'); L.wire(name + '_effort_sum', name + '_cost', 1)
        L.scope([('gentle_angle', 'gentle_motor', 0, 'rad'), ('aggressive_angle', 'aggressive_motor', 0, 'rad')], 92, 0,
                'angle_scope', 'Angles (rad)')
        L.scope([('gentle_command', 'gentle_command', 0, 'V'), ('aggressive_command', 'aggressive_command', 0, 'V')], 92, 9,
                'command_scope', 'Voltages (V)')
        L.scope([('gentle_cost', 'gentle_cost', 0, 'rad²'), ('aggressive_cost', 'aggressive_cost', 0, 'rad²'),
                 ('gentle_angle_sum', 'gentle_angle_sum', 0, 'rad²'), ('gentle_effort_sum', 'gentle_effort_sum', 0, 'V²'),
                 ('aggressive_angle_sum', 'aggressive_angle_sum', 0, 'rad²'), ('aggressive_effort_sum', 'aggressive_effort_sum', 0, 'V²')],
                92, 18, 'cost_scope', 'Running costs')
        gl, ag = c['loops']['gentle'], c['loops']['aggressive']
        question = 'J = Σ(θ² + R u²). What does making the voltage cheaper (smaller R) buy, and what does it cost?'
        prediction = (f'Riccati: J* = P₁₁ = {gl["P"][0][0]:.4f} (R = 1) and {ag["P"][0][0]:.4f} (R = 0.01). '
                      f'First voltage −k₁: −{gl["K"][0]:.3f} V versus −{ag["K"][0]:.3f} V. Each loop is cheapest under its own R.')
        experiment = 'Select gentle_k1, F4, change it to 2 and rerun. Does gentle_cost end above or below 9.168?'
        third = ('Feedback Systems ch. 7', FBS.format('statefbk'))
        handout = 'Weighted_Optimizaton_and_LQR'
        sheet = (560, 330)
    elif lab == 'CT13':
        c = d['ct13']
        L.element('input', 'AnalogOscillator', dict(amplitude=1, frequency_hz=c['input_hz']), 4, 0, 'Voltage: 1 V sine, 0.2 Hz')
        L.state_space('motor', d['ct11']['A'], [[v] for v in d['ct11']['B']], np.eye(2), c['x0'], ['voltage'], ['angle', 'speed'],
                      10, 18, 0, 'Motor: θ(0) = 0.5 rad, unknown to observers')
        L.element('ripple', 'AnalogOscillator', dict(amplitude=c['ripple'], frequency_hz=c['ripple_hz']), 4, 10,
                  'Sensor ripple 0.02 rad, 2.5 Hz')
        L.element('sensor', 'Adder', dict(weights=[1, 1]), 32, 10, 'Measured angle y = θ + ripple')
        L.wire('input', 'motor'); L.wire_from('motor', 0, 'sensor'); L.wire('ripple', 'sensor', 1)
        for row, name in enumerate(('fast', 'slow', 'speed_only')):
            o = c['observers'][name]
            y = 18 + 9 * row
            label = (f'{name.replace("_", "-").capitalize()} observer: poles {", ".join(g(p) for p in o["poles"])}'
                     if name != 'speed_only' else 'Speed-only observer: measures ω, poles 0.5 and 1')
            L.state_space(name + '_observer', o['A'], o['B'], np.eye(2), [0, 0], ['voltage', 'measurement'],
                          ['angle_estimate', 'speed_estimate'], 10, 46, y, label)
            L.wire('input', name + '_observer')
            if name == 'speed_only':
                L.wire_from('motor', 1, name + '_observer', 1)
            else:
                L.wire('sensor', name + '_observer', 1)
            L.element(name + '_angle_error', 'Adder', dict(weights=[1, -1]), 64, y, 'Angle error θ − θ̂')
            L.wire_from('motor', 0, name + '_angle_error'); L.wire_from(name + '_observer', 0, name + '_angle_error', 1)
            if name != 'speed_only':
                L.element(name + '_speed_error', 'Adder', dict(weights=[1, -1]), 78, y, 'Speed error ω − ω̂')
                L.wire_from('motor', 1, name + '_speed_error'); L.wire_from(name + '_observer', 1, name + '_speed_error', 1)
        L.scope([('angle', 'motor', 0, 'rad'), ('measured', 'sensor', 0, 'rad'), ('fast_angle', 'fast_observer', 0, 'rad'),
                 ('slow_angle', 'slow_observer', 0, 'rad')], 64, 0, 'signal_scope', 'Angle, measurement and estimates (rad)')
        L.scope([('fast', 'fast_angle_error', 0, 'rad'), ('slow', 'slow_angle_error', 0, 'rad'),
                 ('speed_only', 'speed_only_angle_error', 0, 'rad')], 92, 18, 'angle_error_scope', 'Angle estimation errors (rad)')
        L.scope([('fast', 'fast_speed_error', 0, 'rad/s'), ('slow', 'slow_speed_error', 0, 'rad/s')], 92, 28,
                'speed_error_scope', 'Speed estimation errors (rad/s)')
        f, s = c['observers']['fast'], c['observers']['slow']
        question = 'Only the angle is measured. Can an observer recover the speed, and what does a fast observer cost?'
        prediction = (f'Errors obey e[n+1] = (A − LC)e[n] − L·ripple. Fast: decays as 0.3ⁿ, speed ripple {f["ripple_amplitude"][1]:.4f} rad/s. '
                      f'Slow: 0.85ⁿ, ripple {s["ripple_amplitude"][1]:.5f} rad/s. Speed-only: the 0.5 rad angle error never decays.')
        experiment = 'Select ripple, F4, set amplitude 0 and rerun. Which error curves become pure geometric decays?'
        third = ('Feedback Systems ch. 8', FBS.format('outputfbk'))
        handout = 'State_Estimation_with_Luenberger_Observers'
        sheet = (560, 340)
    else:
        c = d['ct14']
        k1, k2 = d['ct11']['K']
        nominal = c['robust']['nominal']
        L.element('reference', 'StepGenerator', dict(initial_value=0, final_value=1, start_time=.5), 4, 8, 'Reference: 1 rad at 0.5 s')
        for row, name in enumerate(('nominal', 'test')):
            y = 18 * row
            hold_x, motor_x = (62, 78) if name == 'nominal' else (76, 104)
            L.element(name + '_clock', 'PulseGenerator', dict(low=0, high=1, frequency_hz=10, duty=.5, phase=c['clock_phase']),
                      hold_x, y + 10, f'{name.capitalize()} controller clock: 10 Hz')
            L.element(name + '_error', 'Adder', dict(weights=[1, -1]), 20, y, 'r − θ')
            L.element(name + '_k1', 'Gain', dict(factor=k1), 34, y, f'k₁ = {g(k1)}')
            L.element(name + '_k2', 'Gain', dict(factor=k2), 34, y + 7, f'k₂ = {g(k2)}')
            L.element(name + '_demand', 'Adder', dict(weights=[1, -1]), 48, y + 3, 'Demand k₁(r − θ) − k₂ω')
            L.element(name + '_hold', 'SampleHold', dict(mode='rising_edge', threshold=.5, initial_value=0), hold_x, y + 3,
                      'Sampled and held voltage')
            plant_title = 'Motor at 100 Hz: the continuous plant' if name == 'nominal' else 'Test motor at 100 Hz (same τ, K)'
            L.state_space(name + '_motor', nominal['A'], [[v] for v in nominal['B']], np.eye(2), [0, 0], ['voltage'], ['angle', 'speed'],
                          100, motor_x, y + 3, plant_title)
            L.wire('reference', name + '_error'); L.wire_from(name + '_motor', 0, name + '_error', 1); L.wire(name + '_error', name + '_k1')
            L.wire_from(name + '_motor', 1, name + '_k2'); L.wire(name + '_k1', name + '_demand'); L.wire(name + '_k2', name + '_demand', 1)
            if name == 'nominal':
                L.wire('nominal_demand', 'nominal_hold'); L.wire('nominal_hold', 'nominal_motor')
            else:
                L.element('controller_scale', 'Gain', dict(factor=1), 62, y + 3, 'Controller gain factor g_c')
                L.element('motor_gain_ratio', 'Gain', dict(factor=1), 90, y + 3, 'Plant gain ratio g_p = K_true/K')
                L.wire('test_demand', 'controller_scale'); L.wire('controller_scale', 'test_hold')
                L.wire('test_hold', 'motor_gain_ratio'); L.wire('motor_gain_ratio', 'test_motor')
            L.wire(name + '_clock', name + '_hold', 1)
        L.scope([('reference', 'reference', 0, 'rad'), ('nominal_angle', 'nominal_motor', 0, 'rad'), ('test_angle', 'test_motor', 0, 'rad')],
                34, 34, 'angle_scope', 'Angles (rad)')
        L.scope([('nominal_voltage', 'nominal_hold', 0, 'V'), ('test_voltage', 'test_hold', 0, 'V')], 62, 34, 'command_scope',
                'Held voltages (V)')
        question = 'The CT11 gains assume τ = 0.5 s, K = 2 rad/s/V and h = 0.1 s. How far can each be wrong?'
        prediction = (f'Stable for 0 < g_c·g_p < {nominal["gain_max"]:.4f} ({20 * math.log10(nominal["gain_max"]):.2f} dB) and controller '
                      f'interval below {nominal["interval_max"]:.4f} s (10 → 2.7778 Hz stable, 2.7027 Hz grows). Run 10 s at 100 Hz.')
        experiment = 'Select controller_scale, F4, change 1 to 3.5 and rerun; then try 4. Then test_clock frequency 10 → 2.5 Hz.'
        third = ('Feedback Systems ch. 13', FBS.format('robperf'))
        handout = None
        sheet = (640, 330)

    notes = (f'**{lab} — {title}**  \n'
             f'**{question}** Run **{duration:g} s at {1 / h:g} Hz**, then open the Scopes.  \n'
             f'{prediction}  \n{experiment}  \n'
             f'[Open {lab} student lab](qrc:/s7studio/help/education/labs/{slug}/README.md)'
             + (f' · [MIT 6.3100 handout]({MIT.format(handout)})' if handout else
                ' · [MIT 6.3100 Fall 2026 calendar](https://introcontrol.mit.edu/fall26/)')
             + f' · [{third[0]}]({third[1]})')
    frame_width = int(sheet[0] * 96 / 25.4) - 100
    height = max(240, note_height(notes, 18, frame_width))
    top = 2 + math.ceil(height / 20) + 3
    for node in L.nodes:
        node['position'] = [node['position'][0], node['position'][1] + top]
    bottom = max(n['position'][1] for n in L.nodes) + 8
    sheet = (sheet[0], max(sheet[1], math.ceil(bottom * 20 * 25.4 / 96)))
    return dict(id=ident, dt=h, description=f'Original S7 lesson {lab}; see its linked student guide.',
                document_kind='s7.diagram',
                studio_run=dict(runtime_seconds=duration, clear_scope_traces=True),
                sheet=dict(orientation='landscape', width_mm=sheet[0], height_mm=sheet[1]),
                schema=dict(name=f'{lab} — {title}', dt=h, elements=L.elements, connections=L.connections),
                probes=[], diagram=dict(grid=dict(step=20, mm_per_step=5.291666666666667), nodes=L.nodes, wires=L.wires,
                                        text_frames=[dict(id='notes', position=[2, 1],
                                                          params=dict(text=notes, text_format='markdown', width=frame_width,
                                                                      height=height, font_size=18))]))


def outputs():
    d = design()
    files = {FIXTURE: json.dumps(dict(generator='education/generators/generate_state_space_labs.py', **d), indent=1) + '\n'}
    for lab, (ident, *_) in LABS.items():
        files[diagram_path(ident + '.s7diagram')] = json.dumps(make(lab, d), indent=2) + '\n'
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--check', action='store_true', help='compare with the files on disk instead of writing them')
    args = parser.parse_args()
    stale = []
    for path, text in outputs().items():
        if args.check:
            if not path.is_file() or path.read_text() != text:
                stale.append(path)
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
    for path in stale:
        print(f'out of date: {path.relative_to(ROOT)}', file=sys.stderr)
    return 1 if stale else 0


if __name__ == '__main__':
    sys.exit(main())
