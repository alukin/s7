#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Render the separatrix figures from the compact saved results."""

import argparse
from fractions import Fraction
import json
from pathlib import Path
import shutil

from flint import ctx
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.ticker import ScalarFormatter
import numpy as np

from solve import HERE, RESEARCH
from models import pendulum
from reference import ball_reference, rational
from run import read, write_json

BLUE = "#0072B2"
ORANGE = "#D55E00"
GREEN = "#008760"
INK = "#182530"

plt.rcParams.update({
    "font.family": "DejaVu Sans", "font.size": 11, "axes.labelcolor": INK,
    "axes.titlecolor": INK, "axes.titleweight": "bold", "text.color": INK,
    "axes.spines.top": False, "axes.spines.right": False,
    "axes.grid": True, "grid.alpha": 0.24, "legend.frameon": False,
    "svg.fonttype": "none", "svg.hashsalt": "s7-separatrix-followup",
})


def number(exact):
    return float(Fraction(exact))


def save(fig, out, stem):
    fig.savefig(out / f"{stem}.svg", bbox_inches="tight", metadata={"Date": None})
    fig.savefig(out / f"{stem}.png", dpi=220, bbox_inches="tight")
    plt.close(fig)


def pilot_plot(data, out):
    rows = read(data / "pilot-window.json")
    t = np.array([row["time"] for row in rows])
    numerical = np.array([row["discrete"] for row in rows])
    exact = np.array([row["analytic"] for row in rows])
    pilot = read(data / "pilot.json")["primary"]
    turn = sum(map(number, pilot["exact_first_reversal"])) / 2
    left, right = map(number, pilot["first_crossing"]["time_bracket"])
    fig, axes = plt.subplots(1, 2, figsize=(10.8, 4.2), layout="constrained", sharex=True)
    titles = ("Angle relative to the saddle", "Velocity through the first encounter")
    names = ("q − π (rad)", "v (rad per time unit)")
    for i, ax in enumerate(axes):
        shift = np.pi if i == 0 else 0
        ax.axvspan(left, right, color=ORANGE, alpha=0.16, label="First sampled crossing")
        ax.axvline(turn, color=INK, lw=1, ls=":", label="Analytic reversal")
        ax.axhline(0, color=INK, lw=0.9, alpha=0.65)
        ax.plot(t, numerical[:, i] - shift, color=ORANGE, ls="--", lw=2, label="Real-arithmetic trapezoid")
        ax.plot(t, exact[:, i] - shift, color=BLUE, lw=2, label="Analytic solution")
        ax.set(title=titles[i], xlabel="Physical reference time", ylabel=names[i], xlim=(2, 8))
    axes[0].set_ylim(-0.65, 1.45)
    axes[1].set_ylim(-0.16, 1.4)
    axes[0].legend(loc="upper left", fontsize=9)
    fig.suptitle("A false crossing survives the high-precision trapezoid solve · 10 Hz")
    save(fig, out, "first-false-crossing")


def regime_plot(ax, data):
    rows = read(data / "regime.json") + [read(data / "boundary-confirmation.json")["result"]]
    negatives = [row for row in rows if row["delta_label"] < 0]
    for state, color, marker, label in (("positive_rotation", ORANGE, "x", "False rotation"),
                                         ("libration", BLUE, "o", "Libration")):
        subset = [row for row in negatives if row["observed"] == state]
        ax.scatter([row["rate"] for row in subset], [-row["delta_label"] for row in subset],
                   color=color, marker=marker, label=label, s=33, zorder=3)
    margin = np.logspace(-7, -3, 120)
    ax.plot(1 / np.sqrt(3 * margin), margin, ls="--", lw=1.2, color=INK,
            label=r"Leading estimate $f_s=1/\sqrt{3|\Delta E|}$")
    ax.set(title="1  ·  Sampled regime below the separatrix", xlabel="Step rate (Hz)",
           ylabel=r"Launch energy deficit $|\Delta E|$", xscale="log", yscale="log")
    ax.legend(fontsize=8.5)


def convergence_plot(ax, rows, window, data):
    # Real-arithmetic trapezoid covers the complete window even where the F64 trace aborts.
    for method, key, color, marker, label in (
        ("trap", f"real_trapezoid_{window}", ORANGE, "o", "Trapezoid, real discrete map"),
        ("gauss", f"s7_{window}", BLUE, "s", "Lifted Gauss, S7 F64"),
    ):
        series = [row for row in rows if row["method"] == method and key in row["errors"]]
        ax.loglog([row["rate"] for row in series],
                  [number(row["errors"][key]["interval_rad"][1]) for row in series],
                  color=color, marker=marker, ms=4, lw=1.7, label=label)
    if window == "full":
        series = [row for row in rows if row["method"] == "trap" and row["status"] == "complete"]
        ax.loglog([row["rate"] for row in series],
                  [number(row["errors"]["arithmetic_full"]["interval_rad"][1]) for row in series],
                  color=GREEN, ls=":", marker="^", ms=4, lw=1.5, label="Trapezoid: F64 vs real map")
        controls = sorted(read(data / "gauss-high-precision.json"), key=lambda row: row["rate"])
        ax.loglog([row["rate"] for row in controls], [row["max_abs_angle_error"] for row in controls],
                  color="#76528C", ls="--", marker="D", ms=4, lw=1.5, label="Lifted Gauss, 55-digit control")
    ax.set(xlabel="Step rate (Hz)", ylabel="Max sampled angle error (rad)",
           title="2  ·  First 2 time units" if window == "short" else "3  ·  First 100 time units")
    ax.legend(fontsize=8)


def cost_plot(ax, data):
    rows = read(data / "timing.json")
    locations = np.arange(len(rows))
    medians = np.array([row["timing"]["median_ns"] / 1e6 for row in rows])
    small = np.array([row["timing"]["min_ns"] / 1e6 for row in rows])
    large = np.array([row["timing"]["max_ns"] / 1e6 for row in rows])
    labels = [
        f'{"Below" if row["delta"] < 0 else "Above"} · '
        f'{"Trapezoid" if row["method"] == "trap" else "Lifted Gauss"} · {row["rate"]:,} Hz'
        for row in rows
    ]
    for i, row in enumerate(rows):
        clr = ORANGE if row["method"] == "trap" else BLUE
        ax.errorbar(medians[i], i, xerr=[[medians[i] - small[i]], [large[i] - medians[i]]],
                    color=clr, marker="o", capsize=4, lw=1.7, ms=6)
        ax.annotate(f"{medians[i]:.2f} ms", (large[i], i), xytext=(7, 0),
                    textcoords="offset points", va="center", fontsize=9)
    ax.set(title="4  ·  Measured cost at the 0.1 rad target", xlabel="Median native stepping time (ms)",
           yticks=locations, yticklabels=labels, xscale="log", xlim=(0.65, 130), ylim=(-0.55, len(rows)-0.45))
    ax.xaxis.set_major_formatter(ScalarFormatter())
    ax.grid(axis="y", visible=False)
    ax.invert_yaxis()


def summary_plot(data, out):
    plt.rcParams["axes.titlesize"] = 12
    fig, axes = plt.subplots(2, 2, figsize=(12, 8), layout="constrained")
    regime_plot(axes[0, 0], data)
    rows = read(data / "precision.json")
    convergence_plot(axes[0, 1], rows, "short", data)
    convergence_plot(axes[1, 0], rows, "full", data)
    cost_plot(axes[1, 1], data)
    fig.suptitle("Pendulum accuracy depends on frequency, time horizon, and integrator",
                 fontsize=16, fontweight="bold")
    save(fig, out, "frequency-accuracy-cost")


def refresh_data(raw, data):
    data.mkdir(parents=True, exist_ok=True)
    for relative_path in ("pilot.json", "regime.json", "boundary-confirmation.json", "precision/precision.json",
                          "cost/accuracy-scan.json", "cost/timing.json"):
        source = raw / relative_path
        shutil.copyfile(source, data / source.name)
    controls = [read(raw / "gauss-high-precision-80.json"),
                read(RESEARCH / "results/lifted-gauss-refinement.json"),
                read(raw / "gauss-high-precision-320.json")]
    write_json(data / "gauss-high-precision.json", controls)
    rows = []
    with (raw / "pilot-dyadic.jsonl").open() as trace, ctx.workprec(160):
        evaluate = ball_reference(pendulum(-1e-5))
        for line in trace:
            row = json.loads(line)
            time = Fraction(row["n"], 10)
            if time > 10:
                break
            values = [float(Fraction(int(row[key][0])) * Fraction(2)**row[key][1]) for key in ("q", "v")]
            rows.append({"time": float(time), "discrete": values,
                         "analytic": [float(ball.mid()) for ball in evaluate(rational(time))]})
    write_json(data / "pilot-window.json", rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data", type=Path, default=HERE / "results")
    parser.add_argument("--out", type=Path, default=HERE / "figures")
    parser.add_argument("--from-run", type=Path, help="refresh compact plot data from the recorded experiment")
    args = parser.parse_args()
    if args.from_run is not None:
        refresh_data(args.from_run, args.data)
    args.out.mkdir(parents=True, exist_ok=True)
    pilot_plot(args.data, args.out)
    summary_plot(args.data, args.out)


if __name__ == "__main__":
    main()
