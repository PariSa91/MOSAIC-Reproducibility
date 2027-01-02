"""Reveal training outcomes only after acquisition in the frozen catalogue."""
import csv
import hashlib
import itertools
import json
import math
import random
from statistics import mean

import numpy as np
from run import D, catalog, sources, spec

REFERENCE={
    "DRAM-aware replacement": {"dirty-cost","clean-victim","write-queue","row-buffer","recency-frequency"},
    "ARC": {"ghost", "ghost-return", "recency-frequency", "target-size"},
    "LeCaR": {"ghost", "ghost-return", "replacement-credit", "recency-frequency", "signed-update"},
    "SHiP": {"signature", "resident-hit", "saturating-counter", "insertion"},
    "Hawkeye": {"signature", "offline-opt-label", "sampled-set", "insertion"},
}

def attrs(candidate):
    mode,margin,horizon,slots,challenger,follow,pool,wb,life,passive=spec[candidate]
    kind="native" if mode==0 else "runner" if challenger==1 else "cold"
    m={0:"none",2:"probe",7:"block",11:"head"}[mode]
    return (kind,m,slots,horizon,margin,follow,pool,wb,life,passive)

def distance(a,b):
    za,zb=attrs(a),attrs(b)
    return sum(x!=y for x,y in zip(za,zb))/len(za)

def mechanism(candidate):
    kind,mode,slots,horizon,margin,follow,pool,wb,life,passive=attrs(candidate)
    strict=False
    tags={"signature","resident-hit","saturating-counter","replacement-credit"}
    if life: tags|={"lifetime","resident-interval"}
    if wb: tags|={"write-queue","dirty-cost","clean-victim"}
    if wb in (2,4): tags|={"demand-hit-bit"}
    if wb in (3,4): tags|={"per-set-stream-balance","contextual-threshold"}
    if wb in (5,6,7): tags|={"fixed-threshold"}
    if wb in (8,9): tags|={"fill-normalized","per-set-stream-balance","contextual-threshold","saturating-counter"}
    if wb==9: tags|={"asymmetric-fill-weight"}
    if wb==10: tags|={"fill-normalized","epoch-ratio","contextual-threshold"}
    if wb>=12: tags|={"ghost","ghost-return","clean-sacrifice","bounded-horizon","passive-observation"}
    if wb in (13,14,16,18,19,20): tags|={"contextual-threshold","signed-update"}
    if wb>=15: tags|={"longer-horizon"}
    if wb in (16,18,19,20): tags|={"censored-abstention","return-only"}
    if wb in (19,20): tags|={"early-return","credit-decay"}
    if wb==14: tags|={"asymmetric-loss"}
    if passive: tags|={"passive-observation","no-forced-probe"}
    if kind!="native":
        tags|={"ghost","ghost-return","recency","margin","reinsertion-survival","post-reinsertion-demand"}
    if mode in ("context","block","cost","service","isolated","head","stricthead"):
        tags|={"retained-first","victim-first","dirty-pair","pressure-context"}
    if mode in ("context","regret","block","cost","service","isolated","head","stricthead"):
        tags|={"signed-update","expert-disagreement"}
    if kind in ("runner","cold","wide"):
        tags|={"within-policy-score"}
    if mode in ("block","cost","service","isolated","head","stricthead"):
        tags|={"blockwise-evidence","delayed-action"}
    if mode=="cost":
        tags|={"demand-miss-weight"}
    if mode in ("service","isolated"):
        tags|={"llc-residence-time","overlap-aware" if mode=="isolated" else "service-weight"}
    if mode in ("head","stricthead"):
        tags|={"rob-head","merged-load-membership","retirement-coincidence"}
    if slots==2:tags|={"disjoint-outstanding-pairs","overlap-filter"}
    if horizon==64:tags|={"longer-horizon"}
    if follow:tags|={"residence-independent-order","retained-displacement"}
    if follow>=2:tags|={"stale-label-learning"}
    if follow==3:tags|={"stale-label-discount"}
    if pool:tags|={"context-shrinkage","signed-confidence"}
    if strict:
        tags|={"single-remaining-memory-operand"}
    if kind=="cold":
        tags|={"demand-hit-bit"}
    return max((len(tags&ref)/math.sqrt(len(tags)*len(ref)),name) for name,ref in REFERENCE.items())

def run():
    cases={(a,sd) for a in sources['training'] for sd in (300011,300012)}
    rows=list(csv.DictReader((D/'training-counters.csv').open()))
    ipc={(r['id'],r['app'],int(r['runtime_seed'])):int(r['instructions'])/int(r['cycles']) for r in rows}
    measured={}
    for p in catalog:
        vals=[ipc[p,*case]/ipc['LRU',*case] for case in sorted(cases)
              if (p,*case) in ipc and ('LRU',*case) in ipc]
        measured[p]=.5*mean(vals)+.5*min(vals) if len(vals)==len(cases) else None

    keys=[sorted({attrs(p)[i] for p in catalog}) for i in range(len(attrs(catalog[0])))]
    vec={}
    for name in catalog:
        f=attrs(name)
        features=[float(k==v) for k,opts in zip(f,keys) for v in opts]
        vec[name]=np.array(features+[a*b for a,b in itertools.combinations(features,2)])
    records=[]; nominations=[]; menus=[]
    for seed in (3001,3002,3003):
        rng=random.Random(seed)
        orders=[rng.sample(catalog,len(catalog)) for _ in range(7)]
        for arm in ('MOSAIC','Performance-only','Nearest','Uniform'):
            history=['native']
            for step in range(8):
                pred=gap=None
                if step:
                    menu=[p for p in orders[step-1] if p not in history][:4]
                    observed=[p for p in history if measured[p] is not None]
                    if observed:
                        X=np.stack([vec[p] for p in observed])
                        Y=np.array([measured[p] for p in observed]); mu=float(Y.mean())
                        coef=X.T@np.linalg.solve(X@X.T+np.eye(len(X)),Y-mu)
                        if arm=='Nearest':
                            estimates=[float(np.average(Y,weights=[1/(.05+distance(c,p))**2 for p in observed])) for c in menu]
                        else:
                            estimates=[float(mu+vec[c]@coef) for c in menu]
                    else:
                        estimates=[1.0]*len(menu)
                    dist=[min(distance(c,p) for p in history) for c in menu]
                    which=0 if arm=='Uniform' else int(np.argmax(np.array(estimates)+float(arm=='MOSAIC')*.10*np.array(dist)))
                    candidate=menu[which]; pred=estimates[which]; gap=dist[which]
                    menus.append(dict(seed=seed,arm=arm,step=step,menu=menu,predictions=estimates,distances=dist,chosen=candidate))
                    history.append(candidate)
                else:
                    candidate=history[0]
                sim, prior=mechanism(candidate)
                records.append(dict(seed=seed,arm=arm,step=step,id=candidate,score=measured[candidate],
                                    predicted=pred,distance=gap,similarity=sim,nearest=prior,
                                    status='measured' if measured[candidate] is not None else 'missing'))
            possible=[p for p in history if measured[p] is not None]
            winner=max(possible,key=measured.get) if possible else None
            nominations.append(dict(seed=seed, runtime_seed=300021+seed-3001, arm=arm, id=winner,
                                    score=measured.get(winner)))
    for name,data in [('proposals',records),('selected',nominations)]:
        with (D/(name+'.csv')).open('w') as f:
            writer=csv.DictWriter(f,fieldnames=data[0]);writer.writeheader();writer.writerows(data)
    (D/'menus.json').write_text(json.dumps(menus,indent=2)+'\n')
    (D/'mechanism-bank.json').write_text(json.dumps({k:sorted(v) for k,v in REFERENCE.items()},indent=2)+'\n')

if __name__=='__main__':
    run()
