import csv
import json
import lzma
import hashlib
from pathlib import Path
from run import D, R, old, prev24, sources, sha

def read(path):
    with path.open() as stream:
        return list(csv.DictReader(stream))

def inputs():
    prior={r["name"]:r for r in json.loads((prev24/"acquisition.json").read_text())}
    manifest={r["workload"]:r for r in read(D/"previous-workloads.csv") if r["cohort"]=="training"}
    for name, path in sources["training"].items():
        assert sha(path)==manifest[name]["sha256"]
    refs={}
    for line in (prev24/"training-jobs.jsonl").read_text().splitlines():
        r=json.loads(line)
        if r["status"]=="complete":
            refs[Path(r["cmd"][0]).name]=r["exe_sha256"]
    for p in ("LRU","shippp","hawkeye"):
        assert sha(R/"round06/repair-bin"/p)==refs[p]
    assert sha(prev24/"bin/full.so")==next(t.split()[0] for t in (prev24/"freeze.sha256").read_text().splitlines() if t.endswith("round24/bin/full.so"))
    for r in json.loads((D/"acquisition.json").read_text()):
        if r["status"]!="verified":
            continue
        w=r["windows"]["fresh"]
        path=sources["fresh"][r["name"]]
        assert sha(path)==w["sha256"]
        with lzma.open(path) as stream:
            assert hashlib.file_digest(stream,"sha256").hexdigest()==w["raw_sha256"]
            assert stream.tell()==(w["stop_record"]-w["start_record"])*w["record_bytes"]
        if r["name"] in prior:
            assert prior[r["name"]]["source_sha256"]==r["source_sha256"]
            assert prior[r["name"]]["windows"]["fresh"]["stop_record"]<=w["start_record"]
    assert len(sources["fresh"])>=2
    print("Verified training, fixed reference binaries, Round 24 policy, and confirmation windows.")

def parity():
    rows={(r["id"],r["app"]):r for r in read(D/"parity-counters.csv")}
    assert len(rows)==8
    keys=("instructions","cycles","total_access","total_hit","total_miss","load_hit",
          "rfo_hit","writeback_hit","dram_read","dram_write")
    for app in ("mcf","canneal"):
        for a,b in (("old24LRU","timedLRU"),("old24","native")):
            assert all(rows[a,app][k]==rows[b,app][k] for k in keys),(app,a,b)
            print(app,a,b,"exact IPC and LLC/DRAM parity",rows[b,app]["instructions"],rows[b,app]["cycles"])
        old,new=rows["old24",app],rows["native",app]
        for k in ("demandFills","serviceCycles","isolatedCycles","overlapFills"):
            assert old[f"counter_{k}"]==new[f"counter_{k}"]
        head=int(new["counter_headFills"])
        assert 0<head<=int(new["counter_demandFills"])
        assert int(new["counter_headFillOnly"])<=int(new["counter_headFillCycles"])<=int(new["counter_serviceCycles"])
        print(app,"head-associated demand fills",head)
if __name__=="__main__":
    import sys
    {"parity":parity,"inputs":inputs}[sys.argv[1]]()
