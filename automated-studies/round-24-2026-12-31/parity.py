import csv
from run import D
with (D/"parity-counters.csv").open() as f:
    rows={(r["id"],r["app"]):r for r in csv.DictReader(f)}
assert len(rows)==8,len(rows)
keys=("instructions","cycles","total_access","total_hit","total_miss","load_access","load_hit","load_miss",
      "rfo_hit","writeback_hit","dram_read","dram_write")
for work in ("mcf","canneal"):
    for old,new in (("LRU","timedLRU"),("old23","R23")):
        a,b=rows[old,work],rows[new,work]
        assert all(a[k]==b[k] for k in keys),(work,old,new,[(k,a[k],b[k]) for k in keys if a[k]!=b[k]])
        print(work,old,new,"exact",a["instructions"],a["cycles"])
    q=rows["R23",work]
    svc,iso,n=(int(q["counter_"+k]) for k in ("serviceCycles","isolatedCycles","demandFills"))
    assert 0<=iso<=svc and n>0
    print(work,"measured service/isolated cycles",svc,iso,"demand fills",n)
