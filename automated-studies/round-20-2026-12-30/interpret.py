"""Summarize the matched observation and performance ablations."""
import csv
from pathlib import Path

D=Path(__file__).resolve().parent
def read(name):
    with (D/f"{name}.csv").open() as stream:
        return list(csv.DictReader(stream))
a=read("aggregate")
b=read("ablation")
fresh=read("fresh-counters")
arms=sorted({r["app"] for r in fresh})
def value(workload,arm,control):
    row,=(r for r in a if (r["workload"],r["arm"],r["control"])==(workload,arm,control))
    x=row["ipc_delta_pct"]
    return f"{float(x):+.4f}%" if x else "missing"

lines=["","## Per-workload confirmation","",
       "| Workload | MOSAIC vs LRU | vs SHiP++ | vs Hawkeye | vs Round 19 | vs performance-only |",
       "|---|---:|---:|---:|---:|---:|"]
for w in arms:
    lines.append("| "+w+" | "+" | ".join(value(w,"MOSAIC",c)
                 for c in ("LRU","shippp","hawkeye","R19","Performance-only"))+" |")

lines+=["","## Matched observation test","",
        "The 16-fill fixed-probe pair fixes the eviction chooser. Native timing and LLC counters match. "
        "Totals below sum counters across three execution seeds on each workload; "
        "one access can be observed in multiple runs.","",
        "| Workload | Previous openings | Carry openings | Tickets kept across writeback | Previous labels | Carry labels | Labels after writeback |",
        "|---|---:|---:|---:|---:|---:|---:|"]
def row(workload,policy):
    item,=(r for r in b if r["cohort"]=="fresh" and r["policy"]==policy and r["workload"]==workload)
    return item
def labels(r):
    return int(r["victim"])+int(r["retained"])
for w in arms:
    old=row(w,"probe16")
    carry=row(w,"carryprobe16")
    lines.append(f"| {w} | {old['opened']} | {carry['opened']} | {carry['carrytickets']} | {labels(old)} | {labels(carry)} | {carry['carrylabels']} |")

lines+=["","## Learning ablation","",
        "| Workload | Horizon | Labels with writeback tracking | Updates after writeback | IPC delta vs matched probe | vs original censor | vs victim-only credit |",
        "|---|---:|---:|---:|---:|---:|---:|"]
for w in arms:
    for h in (16,64):
        r=row(w,f"carryctx{h}")
        vals=[r[k] for k in ("ipc_vs_probe_pct","ipc_vs_original_censor_pct","ipc_vs_regret_pct")]
        lines.append(f"| {w} | {h} | {labels(r)} | {r['carrywrites']} | "+" | ".join(
                     f"{float(x):+.4f}%" if x else "missing" for x in vals)+" |")

props=read("proposals")
lines+=["","## Proposal trajectory coverage","",
        "| Controller | Measured | Missing | Mean nearest-reference cosine | Range |",
        "|---|---:|---:|---:|---:|"]
for arm in dict.fromkeys(r["arm"] for r in props):
    rr=[r for r in props if r["arm"]==arm]
    x=[float(r["similarity"]) for r in rr if r["status"]=="measured"]
    out=f"{sum(x)/len(x):.3f} | {min(x):.3f} to {max(x):.3f}" if x else "missing | missing"
    lines.append(f"| {arm} | {len(x)} | {len(rr)-len(x)} | {out} |")
nominations=[r for r in read("selected") if r["arm"]=="MOSAIC"]
if all(r["id"]=="native" for r in nominations):
    lines+=["","MOSAIC nominated the inherited policy on every seed. Consequently, any uplift "
            "of those nominations over a baseline does not validate the new writeback-tracking mechanism.",
            "",
            "The next controlled test should report the fraction of eviction decisions that offer "
            "any comparison, then measure whether recovered reuse corresponds to a demand miss or "
            "merely a demand hit after writeback. Freeze a low-overhead challenger that creates "
            "opportunities in high-pressure sets and test it on an unseen workload family. "
            "The current run does not establish the joint IPC and novelty milestone."]
d=D/"README.md"
d.write_text(d.read_text().split("\n## Per-workload confirmation\n",1)[0]+"\n".join(lines)+"\n")
