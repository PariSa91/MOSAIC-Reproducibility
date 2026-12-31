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
       "| Workload | MOSAIC vs LRU | vs SHiP++ | vs Hawkeye | vs Round 23 | vs performance-only |",
       "|---|---:|---:|---:|---:|---:|"]
for w in panel:
    lines.append("| "+w+" | "+" | ".join(ipc(w,"MOSAIC",c) for c in
                 ("LRU","shippp","hawkeye","R23","Performance-only"))+" |")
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
lines+=["","## Service-time and overlap ablation","",
        "| Workload | Learner | Timed feedback labels | Service cycles in labels | Isolated cycles in labels | Permissions | IPC vs equal block | vs fixed probe |",
        "|---|---|---:|---:|---:|---:|---:|---:|"]
for cohort in ("training","fresh"):
    for r in b:
        if r["cohort"]!=cohort or not r["policy"].endswith(("block","cost","service","isolated")):
            continue
        deltas=[r[k] for k in ("ipc_vs_equal_pct","ipc_vs_probe_pct")]
        lines.append(f"| {r['workload']} ({cohort}) | {r['policy']} | {r['timedlabels']} | "
                     f"{r['timedservice']} | {r['timedisolated']} | {r['blockpermitted']} | "+
                     " | ".join(f"{float(x):+.4f}%" if x else "missing" for x in deltas)+" |")
lines+=["","## Native timing for the unchanged Round 23 comparator","",
        "| Workload | LLC demand fills | Mean allocation-to-fill cycles | Mean isolated cycles | Fraction of fills with overlap |",
        "|---|---:|---:|---:|---:|"]
native=read("fresh-counters")
for w in panel:
    rr=[r for r in native if r["id"]=="R23" and r["app"]==w]
    n,svc,iso,overlap=[sum(int(r["counter_"+key]) for r in rr)
                        for key in ("demandFills","serviceCycles","isolatedCycles","overlapFills")]
    if n:
        lines.append(f"| {w} | {n} | {svc/n:.2f} | {iso/n:.2f} | {overlap/n:.2%} |")
    else:
        lines.append(f"| {w} | 0 | unavailable | unavailable | unavailable |")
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
lines+=["","The service and isolation signals are measured at the LLC. Their relative weights "
        "are supplied along with the inherited candidates. A policy influenced by these weights "
        "must improve against the matched equal-weight and fixed-probe arms before an IPC gain "
        "can be attributed to the mechanism. Next measure how much of the outstanding time "
        "coincides with retirement blocking, and isolate that feedback on an additional workload family."]
p=D/"README.md"
p.write_text(p.read_text().split("\n## Per-workload confirmation\n",1)[0]+"\n".join(lines)+"\n")
