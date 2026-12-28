#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Plot certified angle errors and native times in the tolerance experiment."""

import argparse
from fractions import Fraction
from pathlib import Path
import sys

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
from matplotlib.ticker import FormatStrFormatter, MaxNLocator

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from run import read

COLORS = ("#0072B2", "#D55E00", "#008760")
MARKERS = ("o", "s", "^")
INK = "#182530"
plt.rcParams.update({
    "font.family": "DejaVu Sans", "font.size": 11, "axes.labelcolor": INK,
    "axes.titlecolor": INK, "axes.titleweight": "bold", "text.color": INK,
    "axes.spines.top": False, "axes.spines.right": False,
    "axes.grid": True, "grid.alpha": 0.23, "legend.frameon": False,
    "svg.fonttype": "none", "svg.hashsalt": "s7-gauss-tolerance-followup",
})


def render(data, out, plan):
    accuracy = read(data / "accuracy.json")["rows"]
    timing = read(data / "timing.json")
    results = {(r["delta"], r["rate"], r["variant"]): r for r in accuracy}
    costs = {(r["delta"], r["rate"], r["variant"]): r["stepping_time"] for r in timing}
    variants = plan["variants"]
    names = [r["id"] for r in variants]
    ticks = ["1e−13\nproduction", "1e−14", "1e−15", "1e−16", "1e−16\n1ε floor*"]
    if len(ticks) != len(names):
        raise ValueError("Plot tick labels no longer match the five tolerance configurations")
    fig, ax = plt.subplots(2, 2, figsize=(11.8, 7.7), layout="constrained", sharex="col", sharey="row")
    for i, delta in enumerate(plan["deltas"]):
        err_axis, time_axis = ax[:, i]
        for j, rate in enumerate(plan["rates"]):
            values, medians, minimums, maximums = [], [], [], []
            base_ns = costs[(delta, rate, "production")]["median_ns"]
            for name in names:
                row = results[(delta, rate, name)]
                values.append(float(Fraction(row["analytic_angle_error"]["interval_rad"][1]))
                              if row["status"] == "complete" else float("nan"))
                time = costs.get((delta, rate, name))
                medians.append(time["median_ns"] / base_ns if time else float("nan"))
                minimums.append(time["min_ns"] / base_ns if time else float("nan"))
                maximums.append(time["max_ns"] / base_ns if time else float("nan"))
            color, marker = COLORS[j], MARKERS[j]
            err_axis.plot(range(len(names)), values, color=color, marker=marker, lw=1.7, label=f"{rate} Hz")
            width = np.array([np.array(medians) - minimums, np.array(maximums) - medians])
            time_axis.errorbar(range(len(names)), medians, yerr=width, color=color, marker=marker,
                               capsize=3, lw=1.5, ms=5)
        err_axis.axhline(float(Fraction(plan["angle_accuracy_target_rad"])), color="#8b97a0",
                         linestyle="--", linewidth=1, label="1 µrad target")
        time_axis.axhline(1, color="#8b97a0", linestyle="--", linewidth=1)
        for panel in (err_axis, time_axis):
            panel.axvspan(3.55, 4.45, color="#f0f2f5", zorder=0)
            panel.set_xlim(-.25, 4.38)
        err_axis.set(title="Below the separatrix" if delta < 0 else "Above the separatrix", yscale="log")
        time_axis.set_xticks(range(len(names)), ticks)
        time_axis.yaxis.set_major_locator(MaxNLocator(5))
        time_axis.yaxis.set_major_formatter(FormatStrFormatter("%.2f×"))
        time_axis.set_xlabel("Equal absolute and relative solver tolerances")
    ax[0, 0].set_ylabel("Maximum sampled angle error (rad)")
    ax[1, 0].set_ylabel("Stepping time / production median")
    ax[0, 0].legend(loc="best", ncol=2, fontsize=9.5)
    fig.suptitle("Lifted Gauss–Legendre trades a tighter solve for more stepping work",
                 fontsize=15, fontweight="bold")
    fig.supxlabel("* Diagnostic variant. All other configurations retain the production 16ε rounding term.",
                  fontsize=9.5)
    out.mkdir(parents=True, exist_ok=True)
    for suffix, options in (("png", {"dpi": 215}), ("svg", {"metadata": {"Date": None}})):
        fig.savefig(out / f"tolerance-tradeoff.{suffix}", bbox_inches="tight", **options)
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data", type=Path, default=HERE / "results")
    parser.add_argument("--out", type=Path, default=HERE / "figures")
    parser.add_argument("--plan", type=Path, default=HERE / "plan.json")
    args = parser.parse_args()
    render(args.data, args.out, read(args.plan))


if __name__ == "__main__":
    main()
