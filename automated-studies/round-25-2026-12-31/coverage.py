"""Show how often the native head-load signal reaches the active learner."""
import csv
from pathlib import Path
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

D = Path(__file__).resolve().parent
with (D/"ablation.csv").open() as f:
    rows={(r["policy"],r["workload"]):r for r in csv.DictReader(f) if r["cohort"]=="fresh"}
workloads=sorted({work for _,work in rows})
fig, axes=plt.subplots(1,2,figsize=(8.1,3.0),layout="constrained")
for i,workload in enumerate(workloads):
    native=rows["native",workload]
    axes[0].bar(i,100*int(native["headFills"])/int(native["demandFills"]),color="#747474")
width=.25
for j,policy in enumerate(("runnerblock","runnerhead","coldhead")):
    values=[int(rows[policy,app]["headLabels"]) for app in workloads]
    bars=axes[1].bar([i+(j-1)*width for i in range(len(workloads))],values,width,
                    color=["#828282","#33526a","#b5b5b5"][j],label=policy)
    axes[1].bar_label(bars,fontsize=8)
for ax in axes:
    ax.set_xticks(range(len(workloads)),workloads)
    ax.set_axisbelow(True)
    ax.grid(axis="y",alpha=.18)
axes[0].set_ylabel("Demand fills associated with a head load (%)")
axes[0].set_ylim(0,100)
axes[1].set_ylabel("Timed labels with nonzero head cycles")
axes[1].legend(frameon=False,fontsize=8)
axes[1].set_ylim(0,max(1,1.28*max(int(r["headLabels"]) for r in rows.values())))
fig.savefig(D/"feedback-coverage.svg")
