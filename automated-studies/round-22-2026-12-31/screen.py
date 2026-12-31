"""Classify monitoring opportunity without inspecting IPC for selection."""
import csv
import re
from run import D,path,sha
src=D/"screen-counters.csv"
with src.open() as stream:
    rows=list(csv.DictReader(stream))
out=[]
for r in rows:
    job=("screen",r["id"],r["app"],int(r["runtime_seed"]))
    native=path(job)
    assert sha(native)==r["log_sha256"]
    warm=int(re.search(r"Warmup complete CPU 0 instructions:\s*(\d+)",native.read_text())[1])
    total=warm+int(r["instructions"])
    checks=int(r["counter_raceChooserChecks"])
    labels=int(r["counter_raceVictim"])+int(r["counter_raceRetained"])
    scale=1e6/total
    out.append(dict(workload=r["app"],seed=r["runtime_seed"],counter_instructions=total,
                    full_checks=checks,labels=labels,checks_per_million=checks*scale,
                    labels_per_million=labels*scale,active=checks*scale>=1000 and labels*scale>=12))
assert out
with (D/"screening.csv").open("w") as stream:
    writer=csv.DictWriter(stream,fieldnames=list(out[0]))
    writer.writeheader()
    writer.writerows(out)
print(out)
