"""Confirm that added counters did not change the measured policy."""
from collections import defaultdict
from pathlib import Path
import csv

D=Path(__file__).resolve().parent

def read(file):
    with file.open() as stream:
        return list(csv.DictReader(stream))
def key(row):
    return tuple(row[name] for name in ("id","app","runtime_seed"))
parent={key(row):row for row in read(D.parent/"fresh-counters.csv")}
keys=("instructions","cycles","total_access","total_hit","load_hit","rfo_hit",
      "writeback_hit","counter_raceOffers","counter_raceChanges","counter_raceProbes","counter_raceOpened",
      "counter_raceSkipped","counter_raceVictim","counter_raceRetained","counter_raceCensor","counter_raceExpire",
      "counter_raceWrites","counter_raceLive")
summary=defaultdict(lambda:dict(runs=0,censored=0,overwrite=0,reinsert=0,both=0,writeback=0,
                                eligible=0,opened=0,labels=0))
rows=read(D/"censoring-counters.csv")
for row in rows:
    prev=parent[key(row)]
    assert all(row[k]==prev[k] for k in keys),key(row)
    stats=summary[row["id"],row["app"]]
    stats["runs"]+=1
    for dst,src in {"censored":"Censor","overwrite":"CensorOverwrite","reinsert":"CensorReinsert",
                    "both":"CensorBoth","writeback":"CensorWB","eligible":"Offers","opened":"Opened"}.items():
        stats[dst]+=int(row["counter_race"+src])
    stats["labels"]+=int(row["counter_raceVictim"])+int(row["counter_raceRetained"])
for row in summary.values():
    assert row["censored"]==row["overwrite"]+row["reinsert"]-row["both"]
with (D/"summary.csv").open("w") as stream:
    writer=csv.DictWriter(stream,fieldnames=["policy","workload",*next(iter(summary.values()))])
    writer.writeheader()
    for (policy,workload),values in sorted(summary.items()):
        writer.writerow(dict(policy=policy,workload=workload,**values))
print(f"Verified all {len(rows)} instrumented runs against original ROI and event counters.")
