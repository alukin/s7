# SPDX-License-Identifier: GPL-3.0-or-later
"""Draw the matched-rate and measured work–precision comparisons."""

import argparse
from fractions import Fraction
import json
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D

HERE = Path(__file__).resolve().parent
BLUE, RED, GREEN, ORANGE, PURPLE = "#0072b2", "#b8473c", "#008566", "#bc6900", "#775b9c"
STYLE = {
    "s7-gauss": ("S7 Gauss", BLUE, "o", "-"),
    "s7-gauss-lifted": ("S7 Gauss · lifted", BLUE, "o", "-"),
    "native-gauss": ("Native Gauss", GREEN, "s", "--"),
    "native-gauss-lifted": ("Native Gauss · lifted", GREEN, "s", "--"),
    "native-rk4": ("Native RK4", RED, "^", "-"),
    "native-rk4-lifted": ("Native RK4 · lifted", RED, "^", "-"),
    "native-rk4-direct": ("Native RK4 · direct", PURPLE, "D", "--"),
    "s7-trap": ("S7 trapezoid", ORANGE, "v", ":"),
    "s7-trap-direct": ("S7 trapezoid · direct", ORANGE, "v", ":"),
}
TITLES = {
    "duffing-A1": "Duffing · amplitude 1",
    "duffing-A4": "Duffing · amplitude 4",
    "stuart-a2-r0.125": "Stuart–Landau · a = 2, r₀ = 0.125",
    "stuart-a8-r2": "Stuart–Landau · a = 8, r₀ = 2",
    "pendulum-below": "Pendulum · below the separatrix",
    "pendulum-above": "Pendulum · above the separatrix",
}
FIELDS = {
    "duffing": ("amplitude_normalized_position", "phase_rad"),
    "stuart": ("radius", "phase_rad"),
    "pendulum": ("angle_rad",),
}
plt.rcParams.update({"axes.grid": True, "grid.alpha": .22, "legend.frameon": False,
                     "svg.hashsalt": "s7-rk4-comparison", "svg.fonttype": "none"})


def data(path):
    return json.loads(path.read_text())


def error(row):
    measurement = row["measurement"]
    family = row["case"].split("-")[0]
    return max(float(Fraction(measurement[field]["interval"][1])) for field in FIELDS[family])


def figure(rows, costs, out, timed):
    fig, axes = plt.subplots(3, 2, figsize=(11, 9.7), layout="constrained")
    title = "Accuracy at equal step rates" if not timed else "Certified error and measured stepping time"
    fig.suptitle(title, fontweight="bold", fontsize=15)
    for ax, (case, name) in zip(axes.flat, TITLES.items(), strict=True):
        methods = dict.fromkeys(row["label"] for row in rows if row["case"] == case and row["label"] in STYLE)
        found_wrong = False
        for label in methods:
            caption, color, marker, linestyle = STYLE[label]
            subset = [row for row in rows if row["case"] == case and row["label"] == label]
            x, y, wrong_x, wrong_y = [], [], [], []
            for row in subset:
                entry = costs.get((row["case"], row["rate"], row["label"]))
                if not row["measurement"] or (timed and entry is None):
                    continue
                horizontal = entry["median_ns"]/1e6 if timed else row["rate"]
                if "wrong_regime" in row["classification"].values():
                    wrong_x.append(horizontal)
                    wrong_y.append(error(row))
                    x.append(horizontal)
                    y.append(float("nan"))
                    continue
                if row["measurement"]["observable_issues"]:
                    continue
                x.append(horizontal)
                y.append(error(row))
            ax.loglog(x, y, color=color, marker=marker, linestyle=linestyle,
                      markersize=4.3, linewidth=1.35, label=caption)
            if wrong_x:
                found_wrong = True
                ax.loglog(wrong_x, wrong_y, color=color, marker="x", linestyle="none", markersize=5)
        handles, labels = ax.get_legend_handles_labels()
        if found_wrong:
            handles.append(Line2D([], [], color="#47535e", marker="x", linestyle="none"))
            labels.append("Wrong sampled regime")
        if case.startswith("pendulum"):
            ax.legend(handles, labels, fontsize=7.4, ncol=2, loc="upper center", bbox_to_anchor=(.5, -.23))
        else:
            ax.legend(handles, labels, fontsize=7.4, ncol=2)
        ax.set_title(name, fontsize=11, fontweight="bold")
        ax.set_xlabel("Stepping time (ms)" if timed else "Integration rate (Hz)")
        ax.set_ylabel("Maximum angle error (rad)" if case.startswith("pendulum") else "Larger of the two scored errors")
        if not timed:
            rates = sorted({row["rate"] for row in rows})
            ax.set_xticks(rates, labels=[str(rate) for rate in rates])
            ax.tick_params(axis="x", which="minor", labelbottom=False)
    filename = "work-precision" if timed else "equal-step"
    fig.savefig(out/f"{filename}.png", dpi=215)
    fig.savefig(out/f"{filename}.svg", metadata={"Date": None})
    plt.close(fig)


def high_rate_figure(rows, out):
    fig, axes = plt.subplots(1, 2, figsize=(11, 4.3), layout="constrained")
    fig.suptitle("Harmonic oscillator · error versus integration rate", fontsize=15, fontweight="bold")
    styles = [
        ("s7-gauss", "S7 Gauss · production", BLUE, "o", "-"),
        ("s7-gauss-tight", "S7 Gauss · tighter tolerance", GREEN, "s", "--"),
        ("native-rk4", "Native RK4", RED, "^", "-"),
    ]
    for ax, field in zip(axes, ("physical_error", "implementation_error"), strict=True):
        for method, caption, color, marker, linestyle in styles:
            subset = [row for row in rows if method in row[field]]
            ax.loglog([row["rate_hz"] for row in subset],
                      [float(Fraction(row[field][method]["interval"][1])) for row in subset],
                      color=color, marker=marker, linestyle=linestyle, linewidth=1.4,
                      markersize=3.5, label=caption)
    for method, caption, color in (("gauss", "Exact-arithmetic Gauss", BLUE),
                                    ("rk4", "Exact-arithmetic RK4", RED)):
        axes[0].loglog([row["rate_hz"] for row in rows],
                       [float(Fraction(row["exact_discrete_error"][method]["interval"][1])) for row in rows],
                       color=color, linewidth=1.3, linestyle=":", label=caption)
    for ax in axes:
        ax.set_xlabel("Integration rate (Hz)")
        ax.tick_params(axis="x", labelsize=8)
        ticks = [8, 32, 128, 512, 2048, 8192, 65536]
        ax.set_xticks(ticks, labels=[f"{value:,}" for value in ticks])
        ax.tick_params(axis="x", which="minor", labelbottom=False)
    axes[0].set(title="Error against the analytic solution", ylabel="Maximum Euclidean state error")
    axes[1].set(title="F64 versus the same method in exact arithmetic", ylabel="Maximum Euclidean state difference")
    axes[0].legend(fontsize=7.5, loc="lower left")
    axes[1].legend(fontsize=7.5, loc="upper right")
    fig.savefig(out/"high-rate.png", dpi=215)
    fig.savefig(out/"high-rate.svg", metadata={"Date": None})
    plt.close(fig)


def width_figure(rows, out):
    fig, axes = plt.subplots(1, 2, figsize=(10.8, 4.25), layout="constrained")
    fig.suptitle("Harmonic oscillator · F64 and F128 with the same recurrences",
                 fontsize=14, fontweight="bold")
    for ax, field in zip(axes, ("physical_error", "implementation_error"), strict=True):
        for method, name, color in (("gauss", "Gauss", BLUE), ("rk4", "RK4", RED)):
            for fmt, marker, linestyle in (("F64", "o", "-"), ("F128", "s", "--")):
                key = f"native-{method}-{fmt}"
                ax.loglog([row["rate_hz"] for row in rows],
                          [float(Fraction(row[field][key]["interval"][1])) for row in rows],
                          color=color, linestyle=linestyle, marker=marker, markersize=3.6,
                          linewidth=1.4, label=f"{name} · {fmt}")
        ax.set_xlabel("Integration rate (Hz)")
        ticks = [512, 2048, 8192, 32768, 262144]
        ax.set_xticks(ticks, labels=[f"{rate:,}" for rate in ticks])
        ax.tick_params(axis="x", labelsize=8, which="major")
        ax.tick_params(axis="x", which="minor", labelbottom=False)
        ax.legend(loc="best", fontsize=8, ncol=2)
    axes[0].set(title="Error against the analytic solution", ylabel="Maximum Euclidean state error")
    axes[1].set(title="Difference from the exact-arithmetic update", ylabel="Maximum Euclidean state difference")
    fig.savefig(out/"arithmetic-width.png", dpi=215)
    fig.savefig(out/"arithmetic-width.svg", metadata={"Date": None})
    plt.close(fig)


def loss_figure(rows, floors, out):
    fig, (left, right) = plt.subplots(1, 2, figsize=(11.8, 4.4), layout="constrained")
    fig.suptitle("Gauss stage acceptance explains the matched-rate accuracy reversals",
                 fontsize=14, fontweight="bold")
    variants = (
        ("production", "Production · 10⁻¹³", RED, "o"),
        ("tolerance-1e-14", "10⁻¹⁴", ORANGE, "v"),
        ("tolerance-1e-15", "10⁻¹⁵", BLUE, "s"),
        ("near-floor", "10⁻¹⁶", GREEN, "^"),
        ("discrete_control", "Independent F128 Gauss", PURPLE, "D"),
    )
    for i, (label, caption, color, marker) in enumerate(variants):
        ratios = []
        for row in rows:
            source = row[label] if label == "discrete_control" else row["variants"][label]
            rk4 = next(m for name, m in row["rk4"].items() if not name.endswith("-direct"))
            ratios.append(error({"case": row["case"], "measurement": source["measurement"]}) /
                          error({"case": row["case"], "measurement": rk4}))
        left.semilogx(ratios, [n+(i-2)*.12 for n in range(len(rows))], linestyle="none",
                     color=color, marker=marker, markersize=5, label=caption)
    left.axvline(1, color="#71808d", linestyle=":")
    labels = [f"{row['case'].replace('duffing-A1', 'Duffing A = 1').replace('pendulum-', 'Pendulum ')}"
              f" · {row['rate_hz']} Hz" for row in rows]
    left.set_yticks(range(len(rows)), labels=labels)
    left.set_ylim(len(rows)-.5, -.5)
    left.set(title="Change only the stage tolerance", xlabel="Gauss error / same-equation RK4 error")
    left.legend(fontsize=7.5, loc="upper left", ncol=2, bbox_to_anchor=(0,-.19))

    ticks = [1, 2, 4, 8, 16]
    right.axvspan(.88, 2.25, color=RED, alpha=.10, label="Large-state regression fails")
    right.axhline(1, color="#71808d", linestyle=":")
    for row, color, marker in zip(floors, (BLUE, GREEN), ("o", "^"), strict=True):
        direct = error({"case": row["case"], "measurement": row["direct_rk4"]})
        values = [error({"case": row["case"], "measurement": row["runs"][f"floor-{tick}"]["measurement"]})/direct
                  if row["runs"][f"floor-{tick}"]["status"] == "complete" else float("nan") for tick in ticks]
        right.loglog(ticks, values, color=color, marker=marker, label=row["case"].replace("pendulum-", "Pendulum "))
    right.set(title="Change only the rounding allowance at 640 Hz",
              xlabel="Multiplier of machine epsilon", ylabel="Lifted Gauss error / direct RK4 error")
    right.set_xticks(ticks, labels=[str(tick) for tick in ticks])
    right.tick_params(axis="x", which="minor", labelbottom=False)
    right.legend(fontsize=8, loc="lower right")
    fig.savefig(out/"gauss-loss-investigation.png", dpi=215)
    fig.savefig(out/"gauss-loss-investigation.svg", metadata={"Date": None})
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data", type=Path, default=HERE/"results")
    parser.add_argument("--out", type=Path, default=HERE/"figures")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    rows = data(args.data/"accuracy.json")
    costs = {(row["case"], row["rate"], row["label"]): row["stepping_time"]
             for row in data(args.data/"timing.json")}
    figure(rows, costs, args.out, False)
    figure(rows, costs, args.out, True)
    high_rate = args.data/"high-rate.json"
    if high_rate.is_file():
        high_rate_figure(data(high_rate)["rows"], args.out)
    width = args.data/"width.json"
    if width.is_file():
        width_figure(data(width)["rows"], args.out)
    losses, floors = args.data/"losses.json", args.data/"floor-sweep.json"
    if losses.is_file() and floors.is_file():
        loss_figure(data(losses)["rows"], data(floors)["rows"], args.out)


if __name__ == "__main__":
    main()
