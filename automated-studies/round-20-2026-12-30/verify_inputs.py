"""Verify the held-out slices, library builds and inherited development inputs."""
import csv
import json
from pathlib import Path
from run import D,old,old18,prev,sources,sha
for row in csv.DictReader((D/"previous-workloads.csv").open()):
    if row["cohort"]=="training":
        assert sha(old/row["archive_path"])==row["sha256"],row["workload"]
phase=json.loads((D/"acquisition.json").read_text())
earlier={r["name"]:r for r in json.loads((prev/"acquisition.json").read_text())}
for r in phase:
    w=r["name"]
    if w in sources["fresh"]:
        assert r["status"]=="verified"
        assert sha(sources["fresh"][w])==r["slice_sha256"]
        if earlier[w]["status"]=="verified":
            assert earlier[w]["stop_record"]<=r["start_record"]
            assert earlier[w]["raw_sha256"]!=r["raw_sha256"]
for root,manifest in ((old18,"build.sha256"),(prev,"freeze-base.sha256")):
    hashes={line.split()[1].removeprefix(root.name+"/"):line.split()[0] for line in (root/manifest).read_text().splitlines()}
    assert sha(root/"bin/full.so")==hashes["bin/full.so"],root
print("Verified both inherited policy libraries, all three development traces and all held-out slices.")
