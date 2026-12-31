import csv,json
from run import D,R,parent,old,prev20,prev21,sources,sha
for r in csv.DictReader((D/"previous-workloads.csv").open()):
    if r["cohort"]=="training":
        assert sha(old/r["archive_path"])==r["sha256"],r["workload"]
for r in json.loads((D/"acquisition.json").read_text()):
    if r["status"]!="verified":continue
    assert sha(D/"inputs"/r["source"]["key"])==r["source_sha256"]
    for stage,w in r["windows"].items():
        assert sha(sources[stage][r["name"]])==w["sha256"]
    assert r["windows"]["screen"]["stop_record"]<=r["windows"]["fresh"]["start_record"]
for directory in (prev20,prev21):
    r=next(t.split() for t in (directory/"freeze.sha256").read_text().splitlines() if t.split()[1].endswith("/bin/full.so"))
    assert sha(directory/"bin/full.so")==r[0],directory.name
expected={}
for line in (prev21/"training-jobs.jsonl").read_text().splitlines():
    r=json.loads(line)
    if r["status"]=="complete":
        expected[r["cmd"][0].split("/")[-1]]=r["exe_sha256"]
for executable in ("sim512","LRU","shippp","hawkeye"):
    assert sha(R/"round06/repair-bin"/executable)==expected[executable]
print("Verified restored baseline executables and libraries, training traces and disjoint screen/holdout slices.")
