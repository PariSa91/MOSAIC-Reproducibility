"""Controlled mechanism-guided search. The objective comes only from fixed stream replay."""
from pathlib import Path
from functools import lru_cache
from multiprocessing import Pool
import ctypes as C, hashlib, json, os, struct, random, sys, platform, time
from language import ANCHORS, SOURCE, cross, desc, edit, features, norm, root

D = Path(__file__).resolve().parent
SRC = Path(os.getenv("PILOT_WORK", D.parents[1] / "pilot-work")).resolve()
TRACE = SRC / "canonical/private/omnetpp.events"
ARMS = ["Random","Local","Archive","MOSAIC"]
SEEDS = [10427,20549,30661,40787,50891,60937]
N = 275
TYPES = ["load","rfo","prefetch","writeback"]
POOL = 16
def digest(p): return hashlib.sha256(p.read_bytes()).hexdigest()
def path(arm,seed): return D / "runs" / f"{arm}_{seed}.jsonl"
def save(o): return json.dumps(o,separators=(",",":"),allow_nan=False)
def lib():
    x=C.CDLL(str(D/"private/train.so"))
    x.replay.argtypes=[C.c_char_p,C.POINTER(C.c_int)]
    n=x.load_stream(os.fsencode(TRACE))
    assert n==33662 and x.count_demand()==23547,(n,x.count_demand())
    return x
def measure(x,p):
    by=(C.c_int*4)()
    d=x.replay(p.encode(),by)
    assert d==sum(by[:2])
    return dict(policy=p,description=desc(p) if p!="LRU" else "LRU",hits=sum(by),demand_hits=d,hits_by_type=list(by))
def metadata():
    blob=TRACE.read_bytes()
    counts=[0]*4
    for addr,ip,victim,inst,s,w,t,op in struct.iter_unpack("<QQQQIIII",blob):
        if op:
            counts[t]+=1
    assert counts==[21198,2349,0,10115],counts
    x=lib()
    control=measure(x,"LRU")
    assert control["hits_by_type"]==[82,7,0,10088]
    return dict(workload="471.omnetpp-188B",input_sha256=digest(TRACE),simulator_sha256=digest(SRC/"champ/sim512"),
                seeds=SEEDS,arms=ARMS,evaluations=N,types=TYPES,accesses_by_type=counts,accesses=sum(counts),
                demand_accesses=sum(counts[:2]),lru=control,source=SOURCE,anchors=ANCHORS,proposals=POOL,
                python=platform.python_version(),language_sha256=digest(D/"language.py"),engine_sha256=digest(D/"engine.cc"),
                search_sha256=digest(D/"search.py"),protocol_sha256=digest(D/"plan.md"))
# A bitset is an exact representation of the feature set. Only intersections/unions matter.
bits={}
@lru_cache(None)
def mask(p):
    return sum(1 << bits.setdefault(f,len(bits)) for f in sorted(features(p)))
def dist(a,b):
    return 1.0-(a&b).bit_count()/(a|b).bit_count()
def scaled(v):
    lo,hi=min(v),max(v)
    return [(z-lo)/(hi-lo) if hi>lo else 0.0 for z in v]
def propose(arm,seed,history,seen,stall):
    if not history:return SOURCE,dict(event="initial")
    step=len(history)+1
    r=random.Random(seed*1_000_000+step)
    ranked=sorted(range(len(history)),key=lambda k:-history[k]["hits"])
    leader=history[ranked[0]]["policy"]
    event="root" if arm=="Random" else "edit"
    mate=None
    if arm in ("Archive","MOSAIC") and stall>=5 and len(history)>1:
        event="cross"
        choices=[history[k]["policy"] for k in ranked[1:8]]
        mate=r.choice(choices) if arm=="Archive" else max(choices,key=lambda p:dist(mask(leader),mask(p)))
    target=1 if arm in ("Local","Random") else POOL
    choices=[]
    for _ in range(400):
        if event=="cross":p=cross(leader,mate,r)
        elif event=="edit":p=edit(leader,r)
        else:p=root(r)
        if p and p not in seen and p not in choices:choices.append(p)
        if len(choices)==(12 if event=="cross" else target):break
    from_parent=len(choices)
    while len(choices)<target:
        p=root(r)
        if p not in seen and p not in choices:choices.append(p)
    out=dict(event=event,parent=leader if event!="root" else None,mate=mate,
             parent_pool_count=from_parent if event!="root" else 0,pool=choices)
    if target==1:return choices[0],out
    prior=[mask(m["policy"]) for m in history]
    anchors=[mask(a) for a in ANCHORS]
    pred=[];nov=[]
    for p in choices:
        a=mask(p)
        differences=[dist(a,b) for b in prior]
        shortlist=sorted(range(len(history)),key=differences.__getitem__)[:5]
        weights=[1.0/(.05+differences[j])**2 for j in shortlist]
        pred.append(sum(w*history[j]["hits"] for j,w in zip(shortlist,weights))/sum(weights))
        nov.append(min(min(differences),min(dist(a,b) for b in anchors)))
    coeff=0.0 if arm=="Archive" else (1.0 if event=="cross" else .25)
    score=[p+coeff*n for p,n in zip(scaled(pred),scaled(nov))]
    idx=max(range(len(score)),key=score.__getitem__)
    out.update(predicted_hits=pred,novelty=nov,coefficient=coeff,index=idx)
    return choices[idx],out
def run(job):
    start=time.monotonic()
    arm,seed=job
    h=[];seen=set();stall=0;best=-1
    x=lib()
    with path(arm,seed).open("x") as f:
        for step in range(1,N+1):
            p,context=propose(arm,seed,h,seen,stall)
            assert p not in seen and p==norm(p)
            m=measure(x,p)
            if m["hits"]>best: best=m["hits"];best_step=step;best_p=p;stall=0
            else: stall=0 if context["event"]=="cross" else stall+1
            m.update(arm=arm,seed=seed,step=step,best_hits=best,best_policy=best_p,best_step=best_step,stall=stall,
                     anchor_distance=min(dist(mask(p),mask(q)) for q in ANCHORS),**context)
            f.write(save(m)+"\n")
            h.append(m);seen.add(p)
    print(arm,seed,h[0]["hits"],best,best_p,best_step,round(time.monotonic()-start,2),flush=True)
if __name__=="__main__":
    meta=metadata()
    print(meta,flush=True)
    (D/"config.json").write_text(json.dumps(meta,indent=2)+"\n")
    with Pool(3) as pool:
        pool.map(run,[(arm,seed) for seed in SEEDS for arm in reversed(ARMS)],chunksize=1)
