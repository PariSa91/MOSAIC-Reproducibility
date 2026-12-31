import csv
import json
from pathlib import Path
D=Path(__file__).resolve().parent
def read(name):
    with (D/f"{name}.csv").open() as fs:
        return list(csv.DictReader(fs))
a=read("aggregate")
b=read("ablation")
panel=sorted({r["workload"] for r in b if r["cohort"]=="fresh"})
def ipc(workload,arm,control):
    r,=(x for x in a if (x["workload"],x["arm"],x["control"])==(workload,arm,control))
    return f'{float(r["ipc_delta_pct"]):+.4f}%' if r["ipc_delta_pct"] else "missing"
lines=["","## Per-workload confirmation","",
       "| Workload | MOSAIC vs LRU | vs SHiP++ | vs Hawkeye | vs Round 21 | vs performance-only |",
       "|---|---:|---:|---:|---:|---:|"]
for w in panel:
    lines.append("| "+w+" | "+" | ".join(ipc(w,"MOSAIC",c) for c in
                 ("LRU","shippp","hawkeye","R21","Performance-only"))+" |")
lines+=["","## Eligibility screen and passive holdout","",
        "The screen uses a passive runner-up observer before any confirmation measurements. "
        "The held-out counts sum three passive executions on the reserved window. This "
        "can count similar events multiple times across seeds.","",
        "| Workload | Screen full checks per million | Screen labels per million | Active | Holdout full checks | Holdout labels |",
        "|---|---:|---:|---|---:|---:|"]
for sr in read("screening"):
    w=sr["workload"]
    audit,=(r for r in b if r["cohort"]=="fresh" and r["workload"]==w and r["policy"]=="runneraudit")
    lines.append(f"| {w} | {float(sr['checks_per_million']):.2f} | {float(sr['labels_per_million']):.2f} | "
                 f"{sr['active']} | {audit['chooserchecks']} | {int(audit['victim'])+int(audit['retained'])} |")
lines+=["","## Demand-miss weighting ablation","",
        "| Workload | Controller | Label updates | Demand misses | Completed blocks | Permissions | IPC vs equal weight | vs fixed probe | vs signed feedback |",
        "|---|---|---:|---:|---:|---:|---:|---:|---:|"]
for cohort in ("training","fresh"):
    for r in b:
        if r["cohort"]!=cohort or not r["policy"].endswith(("block","cost")):
            continue
        deltas=[r[k] for k in ("ipc_vs_equal_pct","ipc_vs_probe_pct","ipc_vs_signed_pct")]
        lines.append(f"| {r['workload']} ({cohort}) | {r['policy']} | {r['blockupdates']} | "
                     f"{r['blockmissupdates']} | {r['blockresolved']} | {r['blockpermitted']} | "+
                     " | ".join(f"{float(x):+.4f}%" if x else "missing" for x in deltas)+" |")
lines+=["","## Proposal trajectory coverage","",
        "| Controller | Measured | Missing | Mean cosine | Range |",
        "|---|---:|---:|---:|---:|"]
props=read("proposals")
for arm in dict.fromkeys(r["arm"] for r in props):
    rows=[r for r in props if r["arm"]==arm]
    matches=[float(r["similarity"]) for r in rows if r["status"]=="measured"]
    lines.append(f"| {arm} | {len(matches)} | {len(rows)-len(matches)} | "
                 f"{sum(matches)/len(matches):.3f} | {min(matches):.3f} to {max(matches):.3f} |")
for entry in json.loads((D/"acquisition.json").read_text()):
    if entry["status"]!="verified":
        lines+=["",f"Missing source input for {entry['name']}. It contributed no screening or IPC data. See the acquisition record."]
lines+=["","The vote weighting is supplied. Attributing a gain to weighting requires an advantage "
        "over its matched equal-weight block and fixed-probe arm. When miss counts and IPC diverge, "
        "next instrument miss service cycles and overlap in a separate cache-active workload family. The data "
        "here support conclusions about these windows and callbacks."]
p=D/"README.md"
p.write_text(p.read_text().split("\n## Per-workload confirmation\n",1)[0]+"\n".join(lines)+"\n")
