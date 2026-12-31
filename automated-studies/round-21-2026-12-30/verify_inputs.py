import csv,json
from run import D,old,prev,prev20,sources,sha
for row in csv.DictReader((D/"previous-workloads.csv").open()):
    if row["cohort"]=="training":
        assert sha(old/row["archive_path"])==row["sha256"],row["workload"]
l=json.loads((D/"acquisition.json").read_text())
for r in l:
    w=r["name"]
    if w in sources["fresh"]:
        assert r["status"]=="verified" and sha(sources["fresh"][w])==r["slice_sha256"]
        assert r["start_record"] in (48000000,125000000)
prior20={r["name"]:r for r in json.loads((prev20/"acquisition.json").read_text())}
for r in l:
    if r["name"] in ("cf","fluidanimate") and r["status"]=="verified":
        old_record=prior20[r["name"]]
        assert r["source_sha256"]==old_record["source_sha256"]
        assert r["start_record"]>=old_record["stop_record"]
        assert r["raw_sha256"]!=old_record["raw_sha256"]
for root,manifest in ((prev20,"freeze.sha256"),(prev,"freeze-base.sha256")):
    hashes={t.split()[1].removeprefix(root.name+"/"):t.split()[0] for t in (root/manifest).read_text().splitlines()}
    assert sha(root/"bin/full.so")==hashes["bin/full.so"],root.name
print("Verified native policy libraries, all development traces and reserved input slices.")
