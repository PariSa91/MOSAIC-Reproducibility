"""Additional 2x2 control using the archived first Archive arm as one corner."""
import random,ctypes as C,os,time,json,itertools
from functools import lru_cache
from multiprocessing import Pool
from search import (D,TRACE,SEEDS,ANCHORS,POOL,N,SOURCE,scaled,dist,digest,save,path,
                    norm,desc,edit,cross,root,features,metadata)
EXTRA=["Split","Archive+lease","Split+lease"]
DELAY=[0,4,6,8,10,12,14]
def base(p):return p.partition('_')[0]
def lease(p):return int(p.partition('_')[2] or '0')
def attach(p,t):
    if p:return p+(f"_{t:02d}" if t else "")
def extended(p):
    b=base(p);t=lease(p)
    return features(b)|({f'delay{t}',f'base{b[0]}-delay{t}'} if t else set())
bits={}
@lru_cache(None)
def mask(p):
    return sum(1 << bits.setdefault(f,len(bits)) for f in sorted(extended(p)))
def ranks(v):
    return [(sum(q<x for q in v)+.5*(sum(q==x for q in v)-1))/(len(v)-1)for x in v]
def measure(x,p):
    by=(C.c_int*4)()
    hits=x.replay(p.encode(),by)
    assert hits==sum(by[:2])
    return dict(policy=p,description=desc(base(p))+" lease "+str(lease(p)),hits=sum(by),demand_hits=hits,hits_by_type=list(by))
def getlib():
    x=C.CDLL(str(D/'private/lease_train.so'))
    x.replay.argtypes=[C.c_char_p,C.POINTER(C.c_int)]
    assert x.load_stream(os.fsencode(TRACE))==33662
    return x
def propose(arm,seed,h,seen,stall):
    if not h:return SOURCE,dict(event="initial")
    split=arm.startswith("Split"); use_lease=arm.endswith("+lease")
    r=random.Random(seed*1_000_000+len(h)+1)
    ranked=sorted(range(len(h)),key=lambda k:-h[k]["hits"])
    leader=h[ranked[0]]["policy"]
    event="edit";mate=None
    if stall>=5 and len(h)>1:
        event="cross";options=[h[k]["policy"] for k in ranked[1:8]]
        mate=max(options,key=lambda p:dist(mask(leader),mask(p))) if split else r.choice(options)
    choices=[]
    for _ in range(400):
        if event=="cross":
            q=cross(base(leader),base(mate),r)
            if use_lease:
                t=r.choice(DELAY) if r.randrange(4)==0 else r.choice([lease(leader),lease(mate)])
                q=attach(q,t)
        elif use_lease and r.randrange(4)==0:
            q=attach(base(leader),r.choice([d for d in DELAY if d!=lease(leader)]))
        else:
            q=edit(base(leader),r)
            if use_lease:q=attach(q,r.choice(DELAY) if r.randrange(4)==0 else lease(leader))
        if q and q not in seen and q not in choices:choices.append(q)
        if len(choices)==(12 if event=="cross" else POOL):break
    count=len(choices)
    while len(choices)<POOL:
        p=root(r)
        if use_lease:p=attach(p,r.choice(DELAY))
        if p not in seen and p not in choices:choices.append(p)
    prior=[mask(m["policy"]) for m in h];anchors=[mask(a) for a in ANCHORS]
    pred=[];demand=[];wb=[];nov=[]
    for p in choices:
        a=mask(p)
        dif=[dist(a,b) for b in prior]
        short=sorted(range(len(h)),key=dif.__getitem__)[:5]
        weights=[1.0/(.05+dif[j])**2 for j in short]
        pred.append(sum(w*h[j]["hits"] for j,w in zip(short,weights))/sum(weights))
        demand.append(sum(w*h[j]["demand_hits"] for j,w in zip(short,weights))/sum(weights))
        wb.append(sum(w*h[j]["hits_by_type"][3] for j,w in zip(short,weights))/sum(weights))
        nov.append(min(min(dif),min(dist(a,b) for b in anchors)))
    if split:
        coeff=.45 if event=="cross" else .08
        score=[.60*t+.15*d+.25*w+coeff*n for t,d,w,n in zip(ranks([a+b for a,b in zip(demand,wb)]),ranks(demand),ranks(wb),scaled(nov))]
    else:
        coeff=0.0;score=scaled(pred)
    idx=max(range(POOL),key=score.__getitem__)
    return choices[idx],dict(event=event,parent=leader,mate=mate,parent_pool_count=count,pool=choices,
        predicted_hits=pred,predicted_demand=demand,predicted_writebacks=wb,novelty=nov,coefficient=coeff,index=idx)
def run(job):
    arm,seed=job;x=getlib()
    h=[];seen=set();stall=0;best=-1
    with path(arm,seed).open("x") as f:
        for step in range(1,N+1):
            p,c=propose(arm,seed,h,seen,stall)
            assert p not in seen and base(p)==norm(base(p)) and lease(p) in DELAY
            m=measure(x,p)
            if m["hits"]>best:best=m["hits"];best_step=step;best_p=p;stall=0
            else:stall=0 if c["event"]=="cross" else stall+1
            m.update(arm=arm,seed=seed,step=step,best_hits=best,best_policy=best_p,best_step=best_step,stall=stall,
                     anchor_distance=min(dist(mask(p),mask(q)) for q in ANCHORS),**c)
            f.write(save(m)+"\n")
            h.append(m);seen.add(p)
    print(arm,seed,h[0]["hits"],best,best_p,best_step,h[best_step-1]["demand_hits"],flush=True)
if __name__=="__main__":
    meta=metadata()
    assert meta==json.loads((D/"config.json").read_text())
    meta.update(arms=EXTRA,lease_values=DELAY,extension_sha256=digest(D/"extension.py"),extension_protocol_sha256=digest(D/"followup.md"),lease_sha256=digest(D/"lease.cc"))
    (D/"extension_config.json").write_text(json.dumps(meta,indent=2)+"\n")
    with Pool(3) as pool:
        pool.map(run,[(a,s) for s in SEEDS for a in EXTRA],chunksize=1)
