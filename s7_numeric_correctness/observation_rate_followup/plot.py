# SPDX-License-Identifier: GPL-3.0-or-later
"""Plot the effect of observing the same trajectory on a sparser grid."""

import argparse
from fractions import Fraction
import json
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

HERE = Path(__file__).resolve().parent
BLUE, ORANGE, GREEN, GREY = "#0072b2", "#c65200", "#008566", "#67778a"
plt.rcParams.update({"font.size": 10, "axes.grid": True, "grid.alpha": .22,
                     "legend.frameon": False, "svg.fonttype": "none",
                     "svg.hashsalt": "s7-observation-rate"})


def upper(metric):
    return float(Fraction(metric["interval"][1]))


def point_series(rows, evaluate):
    return [r["rate_hz"] for r in rows], [evaluate(r["measurement"]) for r in rows]


def plot(data, out):
    traces = {(row["case"], row["integration_rate_hz"]): row["observations"]
              for row in data["oscillators"]}
    fig, axes = plt.subplots(2, 2, figsize=(10.3, 7.1), layout="constrained")
    fig.suptitle("Observation rate changes the measured error", fontsize=15, fontweight="bold")

    ax = axes[0, 0]
    rows = traces["duffing-A0.25", 640]
    for name, caption, color, linestyle in (
        ("phase_rad", "Reconstructed phase", BLUE, "-"),
        ("analytic_crossing_interpolation_rad", "Reconstruction on exact samples", ORANGE, "--"),
        ("amplitude_normalized_position", "Sampled position / amplitude", GREEN, ":"),
    ):
        ax.loglog(*point_series(rows, lambda m: upper(m[name])), color=color, linestyle=linestyle,
                  marker="o", markersize=3, label=caption)
    ax.set(title="Duffing · amplitude 0.25", ylabel="Maximum error (rad or normalized position)")
    ax.legend(loc="lower left", fontsize=8)

    ax = axes[0, 1]
    rows = traces["stuart-a8-r2", 640]
    rates = [row["rate_hz"] for row in rows]
    offsets = [row["measurement"]["radius_offset_extremes"] for row in rows]
    ax.fill_between(rates, [float(Fraction(x["min_lower"])) for x in offsets],
                    [float(Fraction(x["max_upper"])) for x in offsets],
                    color=BLUE, alpha=.15, label="Range across sample offsets")
    ax.loglog(*point_series(rows, lambda m: upper(m["windows"]["overall"]["radius"])),
              color=BLUE, marker="o", markersize=4, label="Samples aligned at t = 0")
    ax.axhline(1e-9, color=GREY, linestyle=":", label="10⁻⁹ example target")
    ax.set(title="Stuart–Landau · radius", ylabel="Maximum radius error")
    ax.legend(loc="lower right", fontsize=8)

    ax = axes[1, 0]
    ax.loglog(*point_series(rows, lambda m: upper(m["principal_only_phase_rad"])),
              color=ORANGE, marker="s", markersize=4, label="Phase from retained samples alone")
    ax.loglog(*point_series(rows, lambda m: upper(m["windows"]["overall"]["dense_unwrapped_phase_rad"])),
              color=BLUE, linestyle="--", marker="o", markersize=4, label="Dense phase, same sample times")
    ax.set(title="Stuart–Landau · phase", ylabel="Maximum phase error (rad)")
    ax.legend(loc="upper right", fontsize=8)

    ax = axes[1, 1]
    pilot = data["pendulum"]["observations"]
    rates = [r["rate_hz"] for r in pilot]
    detection = [float(Fraction(r["first_detected_time"])) for r in pilot]
    ax.axhline(min(detection), color=GREY, linestyle=":", label="First detection at the 10 Hz integration rate")
    ax.semilogx(rates, detection, color=GREEN, marker="o", linewidth=1.6,
                label="First detection in the retained samples")
    ax.set(title="Pendulum · first false rotation", ylabel="First detection (model time)",
           ylim=(4.5, 5.15))
    ax.legend(loc="upper right", fontsize=8)

    for ax in axes.flat:
        ticks = (1, 2, 5, 10) if ax is axes[1, 1] else (1, 2, 5, 10, 20, 40, 80, 160, 320, 640)
        ax.set_xticks(ticks, labels=[str(tick) for tick in ticks])
        ax.tick_params(axis="x", labelsize=8)
        ax.set_xlabel("Observation rate (Hz)")
    out.mkdir(parents=True, exist_ok=True)
    fig.savefig(out/"observation-effects.png", dpi=220)
    fig.savefig(out/"observation-effects.svg", metadata={"Date": None})
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data", type=Path, default=HERE/"results.json")
    parser.add_argument("--out", type=Path, default=HERE/"figures")
    args = parser.parse_args()
    plot(json.loads(args.data.read_text()), args.out)


if __name__ == "__main__":
    main()
