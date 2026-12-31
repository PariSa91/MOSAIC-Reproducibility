"""Explain where the challenger loses comparisons and labels."""
import csv
from pathlib import Path
D=Path(__file__).resolve().parent
def read(name):
    with (D/f"{name}.csv").open() as fs:
        return list(csv.DictReader(fs))
a=read("aggregate")
b=read("ablation")
workloads=sorted({r["workload"] for r in b if r["cohort"]=="fresh"})
def row(workload,policy,cohort="fresh"):
    row,=(r for r in b if (r["cohort"],r["workload"],r["policy"])==(cohort,workload,policy))
    return row
def ipc(workload,arm,control):
    r,=(x for x in a if (x["workload"],x["arm"],x["control"])==(workload,arm,control))
    return f'{float(r["ipc_delta_pct"]):+.4f}%' if r["ipc_delta_pct"] else "missing"
lines=["","## Per-workload confirmation","",
       "| Workload | MOSAIC vs LRU | vs SHiP++ | vs Hawkeye | vs Round 20 | vs matched performance-only |",
       "|---|---:|---:|---:|---:|---:|"]
for w in workloads:
    lines.append("| "+w+" | "+" | ".join(ipc(w,"MOSAIC",c) for c in
                 ("LRU","shippp","hawkeye","R20","Performance-only"))+" |")
lines+=["","## Comparison funnel","",
        "In the passive arms the baseline chooser stays fixed. Counts are sums over "
        "three executions per held-out trace window. Each seed observes the same source window.",
        "",
        "| Workload | Challenger arm | Full-set checks | Oldest agrees | Gap rejects | Offers | Opens | Demand labels |",
        "|---|---|---:|---:|---:|---:|---:|---:|"]
for w in workloads:
    for policy in ("oldprobe","runneraudit","coldaudit","runnerprobe","coldprobe","wideprobe"):
        r=row(w,policy)
        labels=int(r["victim"])+int(r["retained"])
        lines.append(f"| {w} | {policy} | "+ " | ".join(r[k] for k in
                     ("chooserchecks","oldagreement","gaprejected","offers","opened"))+f" | {labels} |")
lines+=["","## Learning ablation","",
        "| Workload | Learner | Updates | Changes | IPC vs its probe | IPC vs victim-only |",
        "|---|---|---:|---:|---:|---:|"]
for w in workloads:
    for policy in ("oldcontext","runnercontext","coldcontext","widecontext"):
        r=row(w,policy)
        d=r["ipc_vs_probe_pct"]
        prop="n/a" if policy in ("oldcontext","widecontext") else r["ipc_vs_regret_pct"]
        lines.append(f"| {w} | {policy} | {r['writes']} | {r['changes']} | "+
                     (f"{float(d):+.4f}%" if d else "missing")+" | "+
                     (prop if prop=="n/a" else f"{float(prop):+.4f}%" if prop else "missing")+" |")
props=read("proposals")
lines+=["","## Proposal trajectory coverage","",
        "| Controller | Measured proposals | Missing | Mean nearest-reference cosine | Range |",
        "|---|---:|---:|---:|---:|"]
for arm in dict.fromkeys(r["arm"] for r in props):
    rr=[r for r in props if r["arm"]==arm]
    x=[float(r["similarity"]) for r in rr if r["status"]=="measured"]
    out=f"{sum(x)/len(x):.3f} | {min(x):.3f} to {max(x):.3f}" if x else "missing | missing"
    lines.append(f"| {arm} | {len(x)} | {len(rr)-len(x)} | {out} |")
lines+=["","The source code and the exact parameterization of each candidate are in the "
        "policy source, run manifests and proposal history. The funnel establishes "
        "how often a comparison was made and resolved. Credit updates and fixed-probe "
        "controls separately test whether those observations affected the chooser and IPC."]
lines+=["","For the next experiment, predeclare a cache-activity screen on separate "
        "workload windows. Record full-set replacements per million retired instructions "
        "and early demand reuse before choosing development inputs. Freeze a different "
        "holdout panel and preserve low-activity cases. Distinguish lack of replacement "
        "opportunities from a shortage of labels conditional on opening a ticket."]
d=D/"README.md"
d.write_text(d.read_text().split("\n## Per-workload confirmation\n",1)[0]+"\n".join(lines)+"\n")
