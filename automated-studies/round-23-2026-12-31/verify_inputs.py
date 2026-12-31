import csv,json
from run import D,R,old,prev21,prev22,sources,sha
for r in csv.DictReader((D/"previous-workloads.csv").open()):
    if r["cohort"]=="training":
        assert sha(old/r["archive_path"])==r["sha256"],r["workload"]
prior={r["name"]:r for r in json.loads((prev22/"acquisition.json").read_text())}
for r in json.loads((D/"acquisition.json").read_text()):
    if r["status"]!="verified":continue
    original=(prev22/"inputs" if r["retrieval"]=="verified-copy" else D/"inputs")/r["source"]["key"]
    if original.exists():
        assert sha(original)==r["source_sha256"]
    for stage,w in r["windows"].items():
        assert sha(sources[stage][r["name"]])==w["sha256"]
    assert r["windows"]["screen"]["stop_record"]<=r["windows"]["fresh"]["start_record"]
    if r["name"] in prior and prior[r["name"]]["status"]=="verified":
        old_input=prior[r["name"]]
        assert old_input["source_sha256"]==r["source_sha256"]
        assert old_input["windows"]["fresh"]["stop_record"]<=r["windows"]["screen"]["start_record"]
for directory in (prev21,prev22):
    q=next(t.split()[0] for t in (directory/"freeze.sha256").read_text().splitlines() if t.split()[1].endswith("/bin/full.so"))
    assert sha(directory/"bin/full.so")==q,directory.name
expected={}
for line in (prev21/"training-jobs.jsonl").read_text().splitlines():
    r=json.loads(line)
    if r["status"]=="complete":expected[r["cmd"][0].split("/")[-1]]=r["exe_sha256"]
for executable in ("sim512","LRU","shippp","hawkeye"):
    assert sha(R/"round06/repair-bin"/executable)==expected[executable]
print("Verified inherited executables and libraries, training identities and disjoint evaluation windows.")
