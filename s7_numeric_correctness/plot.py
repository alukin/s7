#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Render the six research figures from saved raw rows and result summaries."""
import argparse
import math
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.colors import ListedColormap
import numpy as np

from controls import model_from, samples
from models import pendulum
from reference import empirical_reference, scored_grid
from run import read


STYLE={
    "euler":("#d55e00","--","Euler"),
    "cromer":("#cc79a7","-.", "Euler–Cromer"),
    "trap":("#0072b2",":", "Trapezoid"),
    "gauss":("#009e73","-", "Gauss"),
    "rk4":("#7b5a00","--","RK4 scalar"),
    "exact":("#171d23","-", "Analytic"),
}
plt.rcParams.update({"font.size":10, "axes.spines.top":False, "axes.spines.right":False,
                     "axes.grid":True,"grid.alpha":.23,"legend.frameon":False,
                     "svg.fonttype":"none","svg.hashsalt":"s7-nonlinear-comparison","figure.facecolor":"white","axes.titleweight":"bold"})


def line(ax, x, y, method, label=None):
    color, style, text = STYLE[method]
    ax.plot(x,y,style,color=color,label=label or text,linewidth=1.5)


def save(fig, path):
    fig.savefig(path.with_suffix(".svg"), bbox_inches="tight",metadata={"Date":None})
    fig.savefig(path.with_suffix(".png"), dpi=230, bbox_inches="tight")
    plt.close(fig)


def legend(ax, columns=2):
    ax.legend(ncol=columns,loc="best",fontsize=9)


def load(root,row):
    trace=samples(root/row["raw"])
    t=np.arange(len(trace))/row["rate"]
    return t,trace,scored_grid(model_from(row["model"]),row["rate"],len(trace))


def pendulum_portrait(out):
    fig,axes=plt.subplots(1,2,figsize=(10,3.5),layout="constrained")
    for ax, shift,title in zip(axes,(-1e-5,1e-5),("Below the separatrix","Above the separatrix")):
        t=np.linspace(4,11,3500)
        q,v=empirical_reference(pendulum(shift),t).T
        line(ax,q,v,"exact")
        ax.axvline(np.pi,color="#6f7479",lw=1,ls="--")
        ax.axhline(0,color="#6f7479",lw=1,ls="--")
        for n in (600,1300,2300,2950):
            j=n+100
            ax.annotate("",xy=(q[j],v[j]),xytext=(q[n],v[n]),
                        arrowprops={"arrowstyle":"-|>","color":"#0072b2","lw":1.2})
        ax.set(title=title,xlabel="Unwrapped angle q (rad)",ylabel="Velocity v (rad/time)",
               xlim=(3.06,3.225),ylim=(-.075,.075))
    fig.suptitle("Analytic pendulum trajectories near the saddle")
    save(fig,out/"01-pendulum-portrait")


def pendulum_time(root, rows, out):
    fig,axes=plt.subplots(2,1,figsize=(9.5,6.1),sharex=True,layout="constrained")
    selections=(("trap","direct"),("cromer","direct"),("gauss","lift"))
    for method,rep in selections:
        row=rows[f"pendulum--1e-05-{rep}-{method}-20hz"]
        t,z,ref=load(root,row)
        line(axes[0],t,z[:,0],method)
        line(axes[1],t,np.maximum(abs(z[:,0]-ref[:,0]),1e-16),method)
        if method=="trap":
            crossings=np.flatnonzero(z[:,0]>np.pi)
            if len(crossings):
                axes[0].axvline(t[crossings[0]],color=STYLE[method][0],alpha=.7)
                axes[0].annotate("First sampled false crossing",xy=(t[crossings[0]],np.pi),
                                 xytext=(19,14),arrowprops={"arrowstyle":"->"},fontsize=9)
    line(axes[0],t,ref[:,0],"exact")
    reversal=np.flatnonzero(ref[:,1]<0)[0]
    axes[0].axvline(t[reversal],color="#333333",ls=":",alpha=.7)
    axes[0].set(ylabel="q (rad)",title="Below the separatrix at 20 Hz",xlim=(0,100))
    axes[1].set(xlabel="Physical reference time",ylabel="Absolute angle error (rad)",yscale="log")
    legend(axes[0],columns=4)
    save(fig,out/"02-pendulum-angle")


def regime_cost(rows, timings, out):
    fig,axes=plt.subplots(1,2,figsize=(11.2,4.2),layout="constrained")
    ax=axes[0]
    rates=(5,10,20,40,80,160)
    methods=(("euler","direct"),("cromer","direct"),("trap","direct"),
             ("gauss","direct"),("trap","lift"),("gauss","lift"))
    grid=[]
    for method,rep in methods:
        values=[]
        for rate in rates:
            row=rows[f"pendulum--1e-05-{rep}-{method}-{rate}hz"]
            if row["status"]!="complete":
                values.append(2 if row["status"]=="step_failed" else 3)
            else:
                values.append(int(row["metrics"]["crossings_positive"]!=0))
        grid.append(values)
    palette=ListedColormap(["#d6eee7","#f4ba99","#f5de91","#e4e9ee"])
    ax.imshow(grid,vmin=-.5,vmax=3.5,cmap=palette,aspect="auto")
    labels=["No crossing","False","Failed","Rejected"]
    for i,j in np.ndindex(np.shape(grid)):
        ax.text(j,i,labels[grid[i][j]],ha="center",va="center",fontsize=7.2)
    ax.set(xticks=range(6),xticklabels=rates,yticks=range(6),
           yticklabels=[STYLE[m][2]+(" (lift)" if rep=="lift" else "") for m,rep in methods],
           xlabel="Step rate (Hz)",title="Below the separatrix")
    ax.grid(False)
    ax=axes[1]
    for method in ("trap","gauss"):
        pairs=[]
        for timing in timings:
            if f"pendulum--1e-05-lift-{method}-" in timing["id"]:
                row=rows[timing["id"]]
                pairs.append((timing["intervals"]["s7_step"]["median_ns"]/1e6,row["metrics"]["max_abs"][0],row["rate"]))
        if pairs:
            pairs.sort()
            xy=np.array(pairs)
            line(ax,xy[:,0],xy[:,1],method)
            for x,y,rate in pairs:
                ax.annotate(f"{rate} Hz",(x,y),xytext=(4,3),textcoords="offset points",fontsize=8)
    ax.axhline(.1,color="#555555",ls="--",lw=1,label="0.1 rad target")
    ax.set(title="Cost of the lifted representation",xlabel="Median S7 stepping time (ms)",
           ylabel="Maximum sampled q error (rad)",xscale="log",yscale="log")
    legend(ax)
    save(fig,out/"03-pendulum-regime-cost")


def invariants(root, rows, out):
    fig,axes=plt.subplots(2,2,figsize=(10,6),sharex=True,layout="constrained")
    vertical=[("Physical energy error","|ΔE(q, v)|"),("Lifted energy error","|ΔE(c, v)|"),
              ("Unit-circle defect","|s²+c²−1|"),("Lift consistency","||(s,c)−(sin q,cos q)||₂")]
    for method in ("trap","gauss"):
        row=rows[f"pendulum--1e-05-lift-{method}-20hz"]
        t,z,_=load(root,row)
        q,v,s,c=z.T
        e=v*v/2+1-np.cos(q)
        lift=v*v/2+1-c
        curves=(abs(e-e[0]),abs(lift-lift[0]),abs(s*s+c*c-1),np.hypot(s-np.sin(q),c-np.cos(q)))
        for ax,curve,(title,label) in zip(axes.flat,curves,vertical):
            line(ax,t,np.maximum(curve,1e-16),method)
            ax.set(title=title,ylabel=label,yscale="log")
    for ax in axes[1]:
        ax.set_xlabel("Physical reference time")
    legend(axes[0,0])
    fig.suptitle("Two invariants and the represented physical trajectory · 20 Hz")
    save(fig,out/"04-pendulum-invariants")


def stuart(root, rows, out):
    fig,axes=plt.subplots(2,2,figsize=(10,6),layout="constrained")
    for method in ("euler","gauss"):
        row=rows[f"stuart-a2-r0.125-direct-{method}-160hz"]
        t,z,ref=load(root,row)
        short=t<=8
        line(axes[0,0],z[short,0],z[short,1],method)
        rad=np.linalg.norm(z,axis=1)
        line(axes[0,1],t[short],rad[short],method)
        phase=np.unwrap(np.arctan2(z[:,1],z[:,0]))
        line(axes[1,0],t,phase-2*np.pi*t,method)
        energy=rad*rad/2
        net=2*rad**2-2*rad**4
        balance=np.r_[0.,np.cumsum((net[1:]+net[:-1])/(2*row["rate"]))]
        line(axes[1,1],t,(energy-energy[0])-balance,method)
    line(axes[0,0],ref[short,0],ref[short,1],"exact")
    line(axes[0,1],t[short],np.linalg.norm(ref,axis=1)[short],"exact")
    axes[0,0].set(title="Phase plane",xlabel="x",ylabel="y",aspect="equal")
    axes[0,1].set(title="Radial relaxation",xlabel="Time",ylabel="Radius")
    axes[1,0].set(title="Accumulated phase error",xlabel="Time",ylabel="Signed error (rad)")
    axes[1,1].set(title="Energy balance defect",xlabel="Time",ylabel="ΔE − (input − loss)")
    legend(axes[0,1],columns=3)
    fig.suptitle("Stuart–Landau oscillator · a=b=2 · 160 Hz")
    save(fig,out/"05-stuart-landau")


def duffing_logistic(rows, out):
    fig,axes=plt.subplots(1,2,figsize=(11,4),layout="constrained")
    ax=axes[0]
    for method in ("euler","cromer","trap","gauss"):
        points=[]
        for row in rows.values():
            if row["id"].startswith(f"duffing-A1-direct-{method}-") and row["status"]=="complete":
                m=row["metrics"]
                if "max_crossing_drift" in m:
                    points.append((max(map(abs,m["signed_energy_error"])),m["max_crossing_drift"],row["rate"]))
        if points:
            points.sort()
            x,y,_=np.array(points).T
            line(ax,x,y,method)
    ax.set(xscale="log",yscale="log",xlabel="Maximum sampled |ΔE|",
           ylabel="Maximum paired crossing drift (time)",title="Duffing oscillator · A=1")
    legend(ax)
    ax=axes[1]
    rates=(2,4,8,16,32,64,128)
    growth=(1,4,16)
    grid=[]
    for r in growth:
        values=[]
        for rate in rates:
            row=rows[f"logistic-r{r}-x0.125-direct-euler-{rate}hz"]
            if row["status"]!="complete":
                values.append(2)
            else:
                values.append(int(row["metrics"]["first_outside_envelope"] is not None or
                                  row["metrics"]["first_wrong_direction"] is not None))
        grid.append(values)
    ax.imshow(grid,vmin=-.5,vmax=2.5,cmap=ListedColormap(["#d6eee7","#f4ba99","#f5de91"]),aspect="auto")
    for i,j in np.ndindex(np.shape(grid)):
        ax.text(j,i,f"{growth[i]/rates[j]:g}",ha="center",va="center",fontsize=9)
    ax.set(xticks=range(len(rates)),xticklabels=rates,yticks=range(len(growth)),yticklabels=growth,
           xlabel="Step rate (Hz)",ylabel="Growth rate r",title="Logistic Euler · cells show rh")
    ax.grid(False)
    from matplotlib.patches import Patch
    ax.legend(handles=[Patch(color=c,label=label) for c,label in
                       zip(("#d6eee7","#f4ba99","#f5de91"),("Monotone","Outside envelope / reversed","Failed"))],
              loc="lower center",bbox_to_anchor=(.5,-.32),ncol=2,fontsize=8)
    save(fig,out/"06-duffing-logistic")


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results",type=Path, required=True)
    parser.add_argument("--out",type=Path,required=True)
    args=parser.parse_args()
    args.out.mkdir(parents=True,exist_ok=True)
    rows={row["id"]:row for row in read(args.results/"sweep-summary.json")}
    timings=read(args.results/"timing.json")
    pendulum_portrait(args.out)
    pendulum_time(args.results,rows,args.out)
    regime_cost(rows,timings,args.out)
    invariants(args.results,rows,args.out)
    stuart(args.results,rows,args.out)
    duffing_logistic(rows,args.out)


if __name__=="__main__":
    main()
