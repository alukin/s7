# SPDX-License-Identifier: GPL-3.0-or-later
"""Functional S7 graphs and the corresponding independent mathematical models."""
from dataclasses import dataclass
import math


INTEGRATORS = {
    "euler": "EulerIntegrator",
    "cromer": "SymplecticIntegrator",
    "trap": "TrapezoidIntegrator",
    "gauss": "GaussLegendreIntegrator",
}


@dataclass(frozen=True)
class Model:
    case: str
    variant: str
    initial: tuple
    parameters: tuple = ()
    lifted: bool = False

    def derivative(self, z):
        if self.case == "pendulum":
            q, v, *lift = z
            if lift:
                s, c = lift
                return v, -s, c*v, -s*v
            return v, -math.sin(q)
        if self.case == "duffing":
            q, v = z
            return v, -q-q*q*q
        if self.case == "harmonic":
            x, y = z
            return -y, x
        if self.case == "stuart":
            x, y = z
            a, omega = self.parameters
            gain = a*(1-x*x-y*y)
            return gain*x-omega*y, omega*x+gain*y
        if self.case == "logistic":
            x, = z
            r, = self.parameters
            return (r*x*(1-x),)
        raise ValueError(self.case)


def pendulum(delta=None, lifted=False):
    q, v = (1.5, 0.) if delta is None else (0., math.sqrt(4+2*delta))
    initial = (q, v, math.sin(q), math.cos(q)) if lifted else (q, v)
    return Model("pendulum", "ordinary" if delta is None else f"{delta:+g}", initial, (), lifted)


class Graph:
    def __init__(self):
        self.elements = []
        self.connections = []

    def node(self, name, kind, **params):
        self.elements.append(dict(id=name, type=kind, params=params))
        return name, 0

    def connect(self, source, target, index):
        name, port = source
        self.connections.append(dict(from_element=name, from_port=port,
                                     to_element=target, to_port=index))

    def operation(self, name, kind, inputs, **params):
        result = self.node(name, kind, **params)
        for index, source in enumerate(inputs):
            self.connect(source, name, index)
        return result

    def gain(self, name, source, factor):
        return self.operation(name, "Gain", [source], factor=factor)

    def add(self, name, inputs, weights):
        return self.operation(name, "Adder", inputs, weights=weights)

    def multiply(self, name, *inputs):
        return self.operation(name, "Multiply", inputs, factors=[1]*len(inputs))


def document(model, method, rate, horizon, *, name=None, reverse=False, sign=1):
    graph = Graph()
    kind = INTEGRATORS[method]
    if model.case in {"pendulum", "duffing"}:
        names = ["q", "v", "s", "c"] if model.lifted else ["q", "v"]
    elif model.case in {"stuart", "harmonic"}:
        names = ["x", "y"]
    else:
        names = ["x"]

    if method == "cromer":
        if model.lifted or model.case not in {"duffing", "pendulum"}:
            raise ValueError("Euler–Cromer requires a separable position/velocity model")
        q, v = model.initial
        graph.node("state", kind, initial_position=q, initial_velocity=v)
        state = {"q": ("state", 0), "v": ("state", 1)}
    else:
        items = list(zip(names, model.initial, strict=True))
        state = {key: graph.node(key, kind, initial_value=value)
                 for key, value in (reversed(items) if reverse else items)}

    if model.case == "pendulum":
        q, v = state["q"], state["v"]
        if model.lifted:
            s, c = state["s"], state["c"]
            ds = graph.multiply("ds", c, v)
            dc = graph.gain("dc", graph.multiply("sv", s, v), -1)
            graph.connect(ds, "s", 0)
            graph.connect(dc, "c", 0)
        else:
            s = graph.operation("sin_q", "Trig", [q], function="sin")
        dv = graph.gain("dv", s, -sign)
    elif model.case == "duffing":
        q, v = state["q"], state["v"]
        q3 = graph.multiply("q3", q, q, q)
        dv = graph.add("dv", [q, q3], [-1, -1])
    elif model.case == "harmonic":
        x, y = state["x"], state["y"]
        graph.connect(graph.gain("dx", y, -1), "x", 0)
        graph.connect(x, "y", 0)
    elif model.case == "stuart":
        x, y = state["x"], state["y"]
        a, omega = model.parameters
        one = graph.node("one", "Constant", value=1.)
        x2, y2 = graph.multiply("x2", x, x), graph.multiply("y2", y, y)
        gain = graph.add("gain", [one, x2, y2], [a, -a, -a])
        gx, gy = graph.multiply("gx", gain, x), graph.multiply("gy", gain, y)
        graph.connect(graph.add("dx", [gx, y], [1, -omega]), "x", 0)
        graph.connect(graph.add("dy", [x, gy], [omega, 1]), "y", 0)
    else:
        r, = model.parameters
        x = state["x"]
        one = graph.node("one", "Constant", value=1.)
        remaining = graph.add("remaining", [one, x], [1, -1])
        graph.connect(graph.gain("dx", graph.multiply("growth", x, remaining), r), "x", 0)

    if model.case in {"pendulum", "duffing"}:
        if method == "cromer":
            graph.connect(dv, "state", 0)
        else:
            graph.connect(v, "q", 0)
            graph.connect(dv, "v", 0)

    name = name or f"{model.case}_{method}"
    probes = [dict(name=key, element=state[key][0], port=state[key][1]) for key in names]
    return {
        "id": name, "document_kind": "s7.diagram", "dt": 1/rate,
        "studio_run": {"runtime_seconds": horizon, "clear_scope_traces": True},
        "schema": {"name": name, "elements": graph.elements, "connections": graph.connections},
        "probes": probes,
    }
