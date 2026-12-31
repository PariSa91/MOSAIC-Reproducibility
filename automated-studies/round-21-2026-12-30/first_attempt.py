"""Catalog the interrupted attempt without treating partial output as results."""
import csv, hashlib, json, re, sys
from pathlib import Path
source=Path(sys.argv[1])
D=Path(__file__).resolve().parent
planned=json.loads((source/"training-job-plan.json").read_text())
ledger={}
corrupt=0
for line in (source/"training-jobs.jsonl").read_text(errors="replace").splitlines():
    try:
        row=json.loads(line)
        ledger[row["id"],row["app"],row["runtime_seed"]]=row
    except (ValueError, KeyError):
        corrupt+=1
out=[]
for cohort,policy,workload,seed in planned:
    row=ledger.get((policy,workload,seed),{})
    prefix=source/"logs"/cohort/f"{policy}_{workload}_{seed}"
    files=[prefix.with_suffix(x) for x in (".log",".pending",".failed")]
    log=next((x for x in files if x.is_file()),None)
    checksum=hashlib.sha256(log.read_bytes()).hexdigest() if log else ""
    verified=bool(log and row.get("status")=="complete" and row.get("sha256")==checksum)
    occ=(re.search(r"cumulative IPC:\s*[\d.]+ instructions:\s*(\d+) cycles:\s*(\d+)",
          log.read_text(errors="replace").split("Region of Interest Statistics",1)[-1]) if verified else None)
    out.append(dict(policy=policy,workload=workload,seed=seed,record=row.get("status","absent"),
                    file_state=log.suffix[1:] if log else "",bytes=log.stat().st_size if log else 0,
                    sha256=checksum,instructions=occ[1] if occ else "",cycles=occ[2] if occ else "",
                    verified=bool(occ)))
with (D/"initial-attempt.csv").open("w") as f:
    wr=csv.DictWriter(f,fieldnames=out[0]);wr.writeheader();wr.writerows(out)
(D/"initial-attempt.log").write_text(f"{len(planned)} planned, {sum(e['verified'] for e in out)} "
                     f"hash-verified complete outputs, {corrupt} corrupt ledger rows.\n")
