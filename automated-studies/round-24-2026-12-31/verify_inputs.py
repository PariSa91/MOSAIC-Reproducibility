import csv,json
from run import D,R,old,prev23,sources,sha
for r in csv.DictReader((D/"previous-workloads.csv").open()):
    if r["cohort"]=="training":assert sha(old/r["archive_path"])==r["sha256"],r["workload"]
prior={r["name"]:r for r in json.loads((prev23/"acquisition.json").read_text())}
for r in json.loads((D/"acquisition.json").read_text()):
    if r["status"]!="verified":continue
    for stage,w in r["windows"].items():
        assert sha(sources[stage][r["name"]])==w["sha256"]
    assert r["windows"]["screen"]["stop_record"]<=r["windows"]["fresh"]["start_record"]
    if r["name"] in prior and prior[r["name"]]["status"]=="verified":
        assert prior[r["name"]]["source_sha256"]==r["source_sha256"]
        assert prior[r["name"]]["windows"]["fresh"]["stop_record"]<=r["windows"]["screen"]["start_record"]
assert sha(prev23/"bin/full.so")==next(t.split()[0] for t in (prev23/"freeze.sha256").read_text().splitlines() if t.endswith("round23/bin/full.so"))
e={}
for line in (prev23/"training-jobs.jsonl").read_text().splitlines():
    r=json.loads(line)
    if r["status"]=="complete":e[r["cmd"][0].split("/")[-1]]=r["exe_sha256"]
for exe in ("sim512","LRU","shippp","hawkeye"):
    assert sha(R/"round06/repair-bin"/exe)==e[exe]
print("Verified Round 23 controls and disjoint trace windows against their manifests.")
