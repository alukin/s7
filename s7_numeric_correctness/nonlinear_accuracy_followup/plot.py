#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Render operating ranges and numerical diagnostics from saved results."""

import argparse
from fractions import Fraction
import json
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

HERE = Path(__file__).resolve().parent
BLUE, ORANGE, GREEN, PURPLE, INK = ("#0072B2", "#D55E00", "#008760", "#79548D", "#182530")
STYLES = {
    "production": (BLUE, "o", "Production · 10⁻¹³"),
    "tolerance-1e-14": (ORANGE, "s", "10⁻¹⁴"),
    "tolerance-1e-15": (GREEN, "^", "10⁻¹⁵"),
    "near-floor": (PURPLE, "D", "10⁻¹⁶"),
}
plt.rcParams.update({
    "font.family":"DejaVu Sans", "font.size":10, "axes.labelcolor":INK,
    "axes.titlecolor":INK, "axes.titleweight":"bold", "text.color":INK,
    "axes.spines.top":False, "axes.spines.right":False, "axes.grid":True,
    "grid.alpha":.23, "legend.frameon":False, "svg.fonttype":"none",
    "svg.hashsalt":"s7-nonlinear-accuracy-followup",
})


def read(path):
    return json.loads(path.read_text())


def number(value):
    return float(Fraction(value))


def limit(metric):
    return number(metric["interval"][1])


def label(ident):
    if ident.startswith("duffing-"):
        return f"Duffing · A = {ident.removeprefix('duffing-A')}"
    a,radius=ident.removeprefix("stuart-a").split("-r")
    return f"Stuart–Landau · a = {a}, r₀ = {radius}"


def save(fig, out, name):
    fig.savefig(out/f"{name}.png",bbox_inches="tight",dpi=220)
    fig.savefig(out/f"{name}.svg",bbox_inches="tight",metadata={"Date":None})
    plt.close(fig)


def frontiers(data, out):
    rows=read(data/"selection.json")["rows"]
    cases=list(dict.fromkeys(row["case"] for row in rows))
    fig,axes=plt.subplots(3,3,figsize=(12,9),sharex=True,sharey=True,layout="constrained")
    for ax,ident in zip(axes.flat,cases,strict=True):
        current=[row for row in rows if row["case"]==ident]
        budgets=[float(row["target"]) for row in current]
        for key,color,marker,legend in (("production",BLUE,"o","Production"),
                                        ("tighter",ORANGE,"s","Fastest tighter setting")):
            y=[row[key]["time"]["median_ns"]/1e6 if row[key] else np.nan for row in current]
            ax.loglog(budgets,y,marker=marker,color=color,
                      markerfacecolor=color if key=="production" else "white",
                      ms=5,lw=1.6,label=legend)
        ax.axvline(1e-9,color="#82919e",lw=1,ls=":")
        ax.set(title=label(ident),xlim=(2e-3,0.5e-13))
    for ax in axes[:,0]:
        ax.set_ylabel("Fastest median stepping time (ms)")
    for ax in axes[-1,:]:
        ax.set_xlabel("Common error budget")
    axes[1,0].legend(loc="best",fontsize=8)
    fig.suptitle("Measured cost to meet both accuracy targets · coarse grid",fontsize=15,fontweight="bold")
    save(fig,out,"accuracy-frontiers")


def mechanism(data, out):
    primary=read(data/"accuracy.json")["rows"]
    confirmation=read(data/"confirmation-accuracy.json")["rows"]
    fig,axes=plt.subplots(2,2,figsize=(11,7.4),layout="constrained")
    for name,(color,style,caption) in STYLES.items():
        rows=[r for r in confirmation if r["variant"]==name]
        error=[max(limit(r["measurement"][k]) for k in ("amplitude_normalized_position","phase_rad")) for r in rows]
        axes[0,0].semilogy([r["rate"] for r in rows],error,color=color,marker=style,ms=4,lw=1.4,label=caption)
    axes[0,0].axhline(1e-9,color=INK,lw=1,ls=":",label="10⁻⁹ target")
    decision=read(data/"confirmation-selection.json")["rows"][0]
    for key,color,offset in (("production",BLUE,(-5,26)),("tighter",ORANGE,(-52,-43))):
        run=decision[key]
        angle=max(limit(run["measurement"][field]) for field in ("phase_rad","amplitude_normalized_position"))
        time=run["time"]["median_ns"]/1e6
        axes[0,0].annotate(f'{run["rate"]} Hz · {time:.2f} ms',(run["rate"],angle),
                           xytext=offset,textcoords="offset points",fontsize=8,color=color,
                           arrowprops={"arrowstyle":"-","color":color,"lw":.8})
    axes[0,0].set(title="Duffing · A = 0.25, refined rate grid", xlabel="Step rate (Hz)",
                  ylabel="Larger of the two scored errors")
    axes[0,0].legend(fontsize=8,ncol=2)

    for name in ("production","tolerance-1e-15"):
        color,_,caption=STYLES[name]
        rows=[r for r in primary if r["case"]=="duffing-A4" and r["variant"]==name]
        for field,ls,marker,signal in (("amplitude_normalized_position","-","o","position/A"),
                                       ("phase_rad","--","^","phase")):
            axes[0,1].loglog([r["rate"] for r in rows],[limit(r["measurement"][field]) for r in rows],
                             color=color,marker=marker,ms=4,linestyle=ls,label=f"{caption}, {signal}")
    axes[0,1].set(title="Duffing · A = 4",xlabel="Step rate (Hz)",ylabel="Maximum error (position/A or rad)")
    axes[0,1].legend(fontsize=7.5)

    for i,field in enumerate(("radius","phase_rad")):
        ax=axes[1,i]
        for name in ("production","tolerance-1e-15"):
            color,_,caption=STYLES[name]
            rows=[r for r in primary if r["case"]=="stuart-a8-r2" and r["variant"]==name]
            for window,ls,marker in (("transient","-","o"),("late","--","^")):
                ax.loglog([r["rate"] for r in rows],
                          [limit(r["measurement"]["windows"][window][field]) for r in rows],
                          color=color,marker=marker,ms=4,linestyle=ls,label=f"{caption}, {window}")
        ax.set(title=f"Stuart–Landau · a = 8, r₀ = 2 · {'radius' if i==0 else 'phase'}",
               xlabel="Step rate (Hz)",
               ylabel="Maximum radius error" if i==0 else "Maximum phase error (rad)")
    axes[1,0].legend(fontsize=7.5)
    fig.suptitle("Rate, tolerance and the observable all affect the accuracy limit",fontsize=15,fontweight="bold")
    save(fig,out,"rate-and-error")


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data",type=Path,default=HERE/"results")
    parser.add_argument("--out",type=Path,default=HERE/"figures")
    args=parser.parse_args()
    args.out.mkdir(parents=True,exist_ok=True)
    frontiers(args.data,args.out)
    mechanism(args.data,args.out)


if __name__=="__main__":
    main()
