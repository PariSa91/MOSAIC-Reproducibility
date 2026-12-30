"""Append measured interpretation, including null results and failure modes."""
import csv
from pathlib import Path
from statistics import geometric_mean
D=Path(__file__).resolve().parent

def read(path):
    with path.open() as stream:
        return list(csv.DictReader(stream))

def field(records,workload,arm,control):
    row,=(r for r in records if (r["workload"],r["arm"],r["control"])==(workload,arm,control))
    return row["ipc_delta_pct"]

data=read(D/"aggregate.csv")
status=read(D/"ablation.csv")
main=read(D/"fresh-counters.csv")
diagnostic=read(D/"diagnostic"/"summary.csv")
all_notes=["","## Interpretation","",
           "| Workload | MOSAIC vs LRU | vs Round 18 | vs performance-only |",
           "|---|---:|---:|---:|"]
for w in dict.fromkeys(r["app"] for r in main):
    vals=[field(data,w,"MOSAIC",control) for control in ("LRU","R18","Performance-only")]
    all_notes.append(f"| {w} | "+" | ".join("missing" if not x else f"{float(x):+.4f}%" for x in vals)+" |")
all_notes+=["","The following ablation sums each run's counters. Multiple seeds and configurations "
            "can observe the same underlying cache accesses.","",
            "| Cohort | Paired update cases | Labels | Updates |",
            "|---|---:|---:|---:|"]
for stage in ("training","fresh"):
    rows=[r for r in status if r["cohort"]==stage and r["policy"].startswith(("pooled","context"))]
    all_notes.append(f"| {stage} | {sum(int(r['matched']) for r in rows)} | "
                     f"{sum(int(r['victim'])+int(r['retained']) for r in rows)} | "
                     f"{sum(int(r['writes']) for r in rows)} |")
all_notes+=["","The post-selection diagnostic checked whether ticket censoring came from a writeback "
            "reinserting the evicted line or a fill overwriting the retained line. Cases can satisfy both.",
            "",
            "| Workload | Arm | Matched seeds | Opens | Labels | Censors | Writeback reinsertion among censors |",
            "|---|---|---:|---:|---:|---:|---:|"]
for row in diagnostic:
    n=int(row["censored"])
    percent=f"{int(row['writeback'])/n:.1%}" if n else "n/a"
    all_notes.append(f"| {row['workload']} | {row['policy']} | {row['runs']} | {row['opened']} | "
                     f"{row['labels']} | {n} | {percent} |")
all_notes+=["","The search did not select the supplied two-sided mechanism. Its activation under "
            "development does not establish transfer. A next test can keep observing demand reuse "
            "after nondemand reinsertion, with identity safeguards and a storage-matched control. "
            "Use held-out workload families with adequate counter-observable demand reuse and reserve "
            "their outcomes for confirmation. The provisional joint novelty and IPC milestone remains unmet."]
proposals=read(D/"proposals.csv")
all_notes+=["","## Proposal trajectory coverage","",
           "| Controller | Measured proposals | Missing | Mean cosine | Range |",
           "|---|---:|---:|---:|---:|"]
for arm in dict.fromkeys(r["arm"] for r in proposals):
    records=[r for r in proposals if r["arm"]==arm]
    values=[float(r["similarity"]) for r in records if r["status"]=="measured"]
    all_notes.append(f"| {arm} | {len(values)} | {len(records)-len(values)} | "
                     f"{sum(values)/len(values):.3f} | {min(values):.3f} to {max(values):.3f} |")
p=D/"README.md"
p.write_text(p.read_text().split("\n## Interpretation\n",1)[0]+"\n".join(all_notes)+"\n")
