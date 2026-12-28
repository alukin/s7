# SPDX-License-Identifier: GPL-3.0-or-later
"""Exact one-step accuracy comparisons and corresponding F64 replays."""

from fractions import Fraction
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))

from controls import native
from models import Graph, Model
from run import read, trace_native, write_json


def exact_endpoints(c4, c6):
    # Integrate over u in [-1/2, 1/2]. RK4 uses Simpson weights for y'=p(u).
    # Two-stage Gauss samples at u=±sqrt(3)/6, where u²=1/12.
    return {
        "analytic": c4*Fraction(1, 80)+c6*Fraction(1, 448),
        "native-rk4": c4*Fraction(1, 48)+c6*Fraction(1, 192),
        "native-gauss": c4*Fraction(1, 144)+c6*Fraction(1, 1728),
    }


def diagram(case, c4, c6, initial):
    graph = Graph()
    u = graph.node("u", "GaussLegendreIntegrator", initial_value=initial[0])
    graph.node("y", "GaussLegendreIntegrator", initial_value=initial[1])
    graph.connect(graph.node("one", "Constant", value=1), "u", 0)
    u2 = graph.multiply("u2", u, u)
    u4 = graph.multiply("u4", u2, u2)
    if c6:
        u6 = graph.multiply("u6", u4, u2)
        polynomial = graph.add("polynomial", [u4, u6], [c4, c6])
    else:
        polynomial = graph.gain("polynomial", u4, c4)
    graph.connect(polynomial, "y", 0)
    return {
        "id": case, "document_kind": "s7.diagram", "dt": 1,
        "studio_run": {"runtime_seconds": 1, "clear_scope_traces": True},
        "schema": {"name": case, "elements": graph.elements, "connections": graph.connections},
        "probes": [{"name": name, "element": name, "port": 0} for name in ("u", "y")],
    }


def replay(build, out, plan):
    witness = plan["quadrature_witness"]
    results = []
    out.mkdir(parents=True, exist_ok=True)
    for c4, c6 in witness["forms"]:
        name = f"quadrature-{c4}-{c6}"
        initial = tuple(map(float, witness["initial"]))
        model = Model("quadrature", name, initial, (c4, c6))
        graph = diagram(name, c4, c6, initial)
        schema, probes = out/f"{name}.s7diagram", out/f"{name}.probes.json"
        write_json(schema, graph)
        write_json(probes, {"probes": graph["probes"]})
        published = witness["step_hz"]*witness["endpoint"]+1
        _, rows, end = trace_native(build/"s7-research-trace", schema, probes, published,
                                    out/f"{name}-s7-gauss.jsonl")
        if end["status"] != "complete" or len(rows) != published:
            raise ValueError(f"S7 failed the polynomial witness: {end}")
        endpoint = [float.fromhex(value) for value in rows[-1]["values"]]
        values = {"s7-gauss": endpoint}
        for method in ("gauss", "rk4"):
            info, samples = native(build/"s7-research-control", model, method, witness["step_hz"], published,
                                   out/f"{name}-native-{method}.txt")
            if info["status"] != "complete":
                raise ValueError(f"{method} failed the polynomial witness: {info}")
            values[f"native-{method}"] = list(samples[-1])
        theory = exact_endpoints(c4, c6)
        errors = {}
        for method, (u, y) in values.items():
            expected_discrete = theory["native-gauss" if method == "s7-gauss" else method]
            if (abs(Fraction(u)-Fraction(1, 2)) > Fraction("1e-14")
                    or abs(Fraction(y)-expected_discrete) > Fraction("1e-14")):
                raise ArithmeticError(f"{method} differs from its predicted one-step endpoint")
            errors[method] = {"endpoint_hex": float(y).hex(), "absolute_error": str(abs(Fraction(y)-theory["analytic"]))}
        results.append({"case": name, "coefficients": [c4, c6], "exact_endpoints": {k: str(v) for k, v in theory.items()},
                        "exact_errors": {k: str(abs(v-theory["analytic"])) for k, v in theory.items() if k != "analytic"},
                        "f64": errors})
    write_json(out/"witnesses.json", results)
    return results


if __name__ == "__main__":
    replay(Path(sys.argv[1]), Path(sys.argv[2]), read(HERE/"plan.json"))
