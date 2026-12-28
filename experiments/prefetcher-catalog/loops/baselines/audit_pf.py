"""Offline integrity check, no model or harness calls. Run from pf/."""
from pathlib import Path
from collections import Counter
import json,csv,hashlib,re
import ctl_pf as b
def get(p):return json.loads(p.read_text())
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
for record in Path("KIT_SHA256.txt").read_text().splitlines():
    h,n=record.split()
    assert sha(Path(n))==h
assert sha(Path("base/ctl_pf.py"))=="b76271dc449550f884643c27429bb86684f5fd7229c22e6c4480ab49dc889be1"
assert sha(Path("base/loop_pf.js"))=="046ccaacfa6fd0f806151bffbb85d159db03c07470455ba13863bde3bccd7d6c"
rows=[]
for m in ("topk","replay","got"):
    for r in range(3):
        d=Path(f"runs/{m}_r{r}")
        state=get(d/"state.json")
        log=[json.loads(line) for line in (d/"log.jsonl").read_text().splitlines()]
        assert state["it"]==len(log)==25 and state["pend"] is None
        archive=[]
        branch=0
        for i,x in enumerate(log):
            assert (i,m,r)==(x["it"],x["method"],x["rep"])
            assert x["tries"] in range(5)
            ranked=sorted(archive,key=lambda o:-o["gain"])
            if m=="topk":
                parents=ranked[:2][::-1];kind="topk" if parents else "start"
            elif m=="replay":
                parents=ranked[:5];kind="replay" if parents else "start"
            elif not i%4 or not archive:
                branch=i;parents=ranked[:1];kind="explore"
            else:
                parents=([a for a in ranked if a["it"]>=branch] or ranked)[:1];kind="exploit"
            assert x["parents"]==[a["it"] for a in parents] and x["kind"]==kind
            for j in range(x["tries"]+1):
                f=d/f"gen{i}_{j}.json"
                ans=get(f); q=get(Path(str(f)+".request.json"))
                assert q["max_tokens"]==32768
                assert q["text"].startswith(b.CONTRACT)
                if j:
                    assert "FIX COMPILATION ONLY" in q["text"]
                    assert Path(str(src)+".diagnostic.txt").exists()
                else:
                    assert b.exemplar() in q["text"] and b.GOAL in q["text"]
                    assert all(b.scores(a) in q["text"] and a["code"] in q["text"] for a in parents)
                src=d/"code"/f"{i:03d}_{j}.cc"
                code=re.sub("^"+chr(96)*3+r"\w*\n|\n"+chr(96)*3+r"\s*$","",ans["code"].strip())
                assert code==src.read_bytes().decode()
            assert str(src)==x["src"] and sha(src)[:12]==x["sha"]
            assert ans["name"]==x["name"] and ans["description"]==x["desc"]
            if x["metrics"] is not None:
                assert x["compiled"] and not x["error"] and len(x["metrics"]["ph"])==4
                archive.append(dict(it=i,name=x["name"],desc=x["desc"],code=code,**x["metrics"]))
            else:assert x["error"]
        assert archive==state["archive"]
        calls=sum(x["tries"]+1 for x in log)
        assert calls==len(list(d.glob("code/*.cc")))==len(list(d.glob("gen*.request.json")))
        best=max(archive,key=lambda a:a["gain"],default={})
        rows.append(dict(method=m,rep=r,proposals=len(log),compiled=sum(x["compiled"] for x in log),
                         scored=len(archive),inert=sum(x["inert"] for x in archive),repairs=calls-len(log),
                         best_it=best.get("it"),best_gain=best.get("gain"),best_name=best.get("name")))
with open("base/summary.csv","w") as f:
    w=csv.DictWriter(f,fieldnames=rows[0].keys());w.writeheader();w.writerows(rows)
print(Path("base/summary.csv").read_text())
