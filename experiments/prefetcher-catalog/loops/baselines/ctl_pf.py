"""L1D prefetcher port of ctl_multi.py: topk, replay and got only."""
import sys, os, json, re, fcntl, time, hashlib, contextlib
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
os.chdir(ROOT)
sys.path.insert(0,str(ROOT))
import pfeval as pf
from pfeval import CONTRACT, exemplar, GOAL, START
ITERS, RMAX = 25, 4
assert Path(pf.STREAM).resolve()==(ROOT/"streams/450.soplex-247B.pfs").resolve()
assert (pf.WARM,pf.MEAS,pf.NPH)==(2000000,6000000,4)
TRAIN=dict(stream=Path(pf.STREAM).name,warm=pf.WARM,meas=pf.MEAS)
def reference():
    R=pf.refs()
    assert R["window"]==TRAIN
    return pf.derive(R["ip_stride"],R)

@contextlib.contextmanager
def slot(n=2):
    fs = [open(f"/tmp/simslot{i}", "w") for i in range(n)]
    while True:
        for f in fs:
            try:
                fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
                try: yield
                finally: fcntl.flock(f, fcntl.LOCK_UN)
                return
            except BlockingIOError: pass
        time.sleep(0.3)


def scores(a):
    return f"IPC gain over IP-stride {a['gain']:+.2f}% | coverage {a['cov']:.1f}% | accuracy {a['acc']:.1f}%"

class Chain:
    def __init__(s,m,rep,root="runs"):
        assert m in ("topk","replay","got") and int(rep) in range(3)
        s.m,s.rep,s.dir=m,int(rep),f"{root}/{m}_r{rep}"
        os.makedirs(s.dir+"/code",exist_ok=True)
        s.p=s.dir+"/state.json"
        s.s=json.load(open(s.p)) if os.path.exists(s.p) else dict(it=0,archive=[],pend=None,branch=0,train=TRAIN)
        assert s.s["train"]==TRAIN
    def save(s):
        t=s.p+".tmp"; json.dump(s.s,open(t,"w")); os.replace(t,s.p)
    def top(s,k): return sorted(s.s["archive"],key=lambda a:-a["gain"])[:k]

def show(a, tag):
    return (f"{tag}: {a['name']} | {scores(a)}\nDescription: {a['desc']}\n```cpp\n{a['code']}\n```")


def propose(c):
    s=c.s
    if s["it"]>=ITERS: return dict(action="done")
    if not s["pend"]:
        body,kind,parents=choose(c)
        text="\n\n".join([CONTRACT,exemplar(),GOAL+"\nREFERENCE IP-stride: "+scores(reference()),body])
        s["pend"]=dict(kind=kind,parents=parents,tries=0,text=text)
        c.save()
    z=s["pend"]
    return dict(action="repair" if z["tries"] else "generate",it=s["it"],kind=z["kind"],text=z["text"],tries=z["tries"])

def choose(c):
    s=c.s; m=c.m
    if m == "replay":
        ps = c.top(5)
        body = START if not ps else ("The best evaluated prefetchers so far, highest IPC gain over IP-stride first:\n\n" +
            "\n\n".join(show(a, f"Prefetcher {i+1}") for i, a in enumerate(ps)) + "\n\nWrite an improved prefetcher with higher IPC gain over IP-stride.")
        kind = "replay" if ps else "start"; parents = [a["it"] for a in ps]
    elif m == "topk":
        ps = c.top(2)[::-1]
        body = START if not ps else ("\n\n".join(show(a, f"prefetcher_v{i}") for i, a in enumerate(ps)) +
            f"\n\nWrite prefetcher_v{len(ps)}, an improved version of the prefetchers above.")
        kind = "topk" if ps else "start"; parents = [a["it"] for a in ps]
    elif m == "got":   # one exploration node, then three exploitation children of that branch
        k = s["it"] % 4
        if k == 0 or not s["archive"]:
            bs = c.top(1)
            body = (START if not bs else show(bs[0], "Best prefetcher so far") +
                    "\n\nEXPLORE: propose a new line of thought, a different approach from this prefetcher, that could beat it.")
            kind = "explore"; s["branch"] = s["it"]; parents = [a["it"] for a in bs]
        else:
            br = [a for a in s["archive"] if a["it"] >= s["branch"]] or c.top(1)
            a = max(br, key=lambda a: a["gain"])
            body = show(a, "Current node") + "\n\nEXPLOIT: refine this node into a prefetcher with higher IPC gain over IP-stride."
            kind = "exploit"; parents = [a["it"]]

    return body,kind,parents

def submit(c,f):
    s=c.s; o=json.load(open(f)); pend=s["pend"]
    code = re.sub(r"^```\w*\n|\n```\s*$", "", o["code"].strip()); it = s["it"]
    src = f"{c.dir}/code/{it:03d}_{pend['tries']}.cc"; open(src, "w").write(code)

    with slot(2): met,err=pf.score(src)
    ok=not err.startswith("compile: ")
    if not ok:
        Path(src+".diagnostic.txt").write_text(err)
        if pend["tries"] < RMAX:
            pend["tries"]+=1
            pend["text"]=CONTRACT+"\n\nThe following code failed to compile. FIX COMPILATION ONLY. Do not redesign. Do not rename.\n\nCODE\n```cpp\n"+code+"\n```\n\nCOMPILER DIAGNOSTIC\n"+err[len("compile: "):]
            c.save()
            return propose(c)
    rec=dict(it=it,method=c.m,rep=c.rep,kind=pend["kind"],parents=pend["parents"],tries=pend["tries"],
             compiled=ok,name=o["name"],desc=o["description"],sha=hashlib.sha256(code.encode()).hexdigest()[:12],
             src=src,metrics=met,error=err or None)
    if met:
        s["archive"].append(dict(it=it,name=o["name"],desc=o["description"],code=code,**met))
    s["it"]+=1;s["pend"]=None;c.save()
    with open(c.dir+"/log.jsonl","a") as log:log.write(json.dumps(rec)+"\n")
    return dict(action="next",it=it,reward=met["gain"] if met else None,kind=rec["kind"])

def dry():
    import tempfile
    with tempfile.TemporaryDirectory(dir="base") as tmp:
        for m,n in zip(("topk","replay","got"),("none","ip_stride","next_line")):
            c=Chain(m,0,tmp)
            q=propose(c); assert START in q["text"]
            f=Path(c.dir)/"ref.json"
            f.write_text(json.dumps(dict(name=n,description=n,code=Path("refs/"+n+".cc").read_text())))
            result=submit(c,f)
            rec=json.loads(Path(c.dir+"/log.jsonl").read_text())
            R=pf.refs()
            assert rec["metrics"]==pf.derive(R[n],R)
            assert scores(rec["metrics"]) in propose(c)["text"]
            print(json.dumps(rec))
if __name__=="__main__":
    if sys.argv[1]=="dry":dry()
    else:
        c=Chain(sys.argv[2],sys.argv[3])
        print(json.dumps({"propose":propose,"submit":submit}[sys.argv[1]](c,*sys.argv[4:])))
