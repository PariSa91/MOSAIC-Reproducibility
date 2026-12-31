"""Report paired total/demand LLC hit rates from native ROI counters."""
import csv
from pathlib import Path

D=Path(__file__).resolve().parent
def file_rows(name):
    with (D/f"{name}.csv").open() as file:
        return list(csv.DictReader(file))
def rates(row):
    total=int(row["total_access"])
    demand=int(row["load_access"])+int(row["rfo_access"])
    return (100*int(row["total_hit"])/total if total else None,
            100*(int(row["load_hit"])+int(row["rfo_hit"]))/demand if demand else None)
out=[]
for stage in ("training","fresh"):
    records=file_rows(f"{stage}-counters")
    keyed={(r["id"],r["app"],r["runtime_seed"]):r for r in records}
    for entry in records:
        baseline=keyed.get(("LRU",entry["app"],entry["runtime_seed"]))
        current=rates(entry)
        reference=rates(baseline) if baseline else (None,None)
        delta=[a-b if a is not None and b is not None else None for a,b in zip(current,reference)]
        out.append(dict(cohort=stage,policy=entry["id"],workload=entry["app"],seed=entry["runtime_seed"],
                        total_hit_pct=current[0],demand_hit_pct=current[1],
                        total_hit_delta_pp=delta[0],demand_hit_delta_pp=delta[1]))
with (D/"hit-rates.csv").open("w") as file:
    writer=csv.DictWriter(file,fieldnames=out[0])
    writer.writeheader()
    writer.writerows(out)
