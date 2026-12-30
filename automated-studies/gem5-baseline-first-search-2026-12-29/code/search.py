#!/usr/bin/env python3
"""Reveal only selected real gem5 evaluations to each matched search controller."""
import csv
import json
import math
import random
from pathlib import Path
from statistics import geometric_mean, mean

HERE = Path(__file__).resolve().parents[1]
DESIGNS = json.loads((HERE/'src/candidates.json').read_text())
KNOWN = json.loads((HERE/'src/designs.json').read_text())
BASE = 'known-frozen'
ARMS = ('random', 'performance-only', 'got-style', 'alphaevolve-style', 'funsearch-style',
        'mosaic-v0-analogue', 'mosaic-v1-novelty', 'mosaic-v1-archive', 'mosaic-v1-split',
        'mosaic-v2-review-rule', 'mosaic-v3-guard', 'mosaic-v4-hybrid',
        'mosaic-v5-opponent-analogue', 'mosaic-v6-guarded-opponent-analogue')
SEEDS = (192901, 192902, 192903)
WORK = ('dispatch','graph','pages','stream')
BUDGET = 6


def load(batch):
    return [json.loads(f.read_text()) for f in sorted((HERE/'runs'/batch).glob('*/*/result.json'))]


def vector(name):
    return tuple(DESIGNS[name]['extension']) if name in DESIGNS else (0, 0, 0, 0, False, False)


def distance(a,b):
    return sum(x != y for x,y in zip(vector(a),vector(b))) / 6


def mechanism_distance(a,b):
    x,y = vector(a),vector(b)
    return sum(x[i] != y[i] for i in (0,4,5))/3


def metrics(row, reference):
    k=(row['workload'],row['seed'])
    b=reference[k]
    if row['program_sha256']!=b['program_sha256'] or row['gem5_sha256']!=b['gem5_sha256']:
        raise ValueError(f'Binary mismatch for {k}')
    if row['instructions']!=b['instructions'] or row['checksum']!=b['checksum']:
        raise ValueError(f'Guest outcome mismatch for {k}')
    return [row['ipc']/b['ipc'],row['dram_read_bursts'],b['dram_read_bursts'],
            row['cache']['l2']['demand']['misses'],b['cache']['l2']['demand']['misses'],
            (row['cache']['llc']['demand'] or {}).get('hit_rate'),(b['cache']['llc']['demand'] or {}).get('hit_rate')]


def aggregate(rows, reference):
    by = {}
    for row in rows:
        by.setdefault(row['design'], []).append(row)
    result = {}
    for name, observed in by.items():
        comparable = [x for x in observed if x['status']=='complete' and (x['workload'],x['seed']) in reference]
        if len(comparable)!=len(reference):
            result[name]={'eligible':False,'complete':len(comparable)}
            continue
        parts=[metrics(x,reference) for x in comparable]
        ipc=(geometric_mean(v[0] for v in parts)-1)*100
        reads=(sum(v[1] for v in parts)/sum(v[2] for v in parts)-1)*100
        miss=(sum(v[3] for v in parts)/sum(v[4] for v in parts)-1)*100
        llc=[v[5]-v[6] for v in parts if v[5] is not None and v[6] is not None]
        result[name]={'ipc_pct':ipc,'read_pct':reads,'worst_pct':min(100*(v[0]-1) for v in parts),
                      'l2_demand_miss_pct':miss,'llc_demand_delta_pp':100*mean(llc) if llc else None,'llc_demand_pairs':len(llc),
                      'per_workload_pct': {f"{x['workload']}-{x['seed']}":(v[0]-1)*100 for x,v in zip(comparable,parts)},
                      'complete':len(comparable),'eligible':reads<=10.0}
    return result


def score(v):
    return v.get('ipc_pct',-100.0) if v.get('eligible') else -100.0


def proposal(arm, untested, history, observations, rng):
    if arm=='random' or len(history)<3:
        return rng.choice(untested), [], 'common seeded exploration'
    best=sorted(history,key=lambda p:(-score(observations[p]),history.index(p)))[:4]
    nonbase=[p for p in best if p!=BASE] or best
    def estimate(candidate,key='ipc_pct'):
        near=sorted(history,key=lambda x:distance(candidate,x))[:3]
        weight=[1/(.14+distance(candidate,x)) for x in near]
        return sum(w*observations[x].get(key,-10) for w,x in zip(weight,near))/sum(weight)
    def novelty(c):
        return min(mechanism_distance(c,x) for x in history)
    def pick(key):
        order=list(untested)
        rng.shuffle(order)
        return max(order,key=key)
    if arm=='performance-only' or arm=='mosaic-v1-archive':
        return pick(lambda c:estimate(c)),best[:2],'nearest measured IPC archive'
    if arm=='alphaevolve-style':
        parent=max(rng.sample(history,min(3,len(history))),key=lambda x:score(observations[x]))
        return pick(lambda c:-distance(c,parent)),[parent],'performance tournament and shared mutation grammar'
    if arm=='funsearch-style':
        parent=rng.choice(nonbase[:3])
        return pick(lambda c:-distance(c,parent)),[parent],'top-k archive parent and local mutation'
    if arm in ('got-style','mosaic-v4-hybrid'):
        p,q=rng.sample(nonbase,2) if len(nonbase)>1 else (nonbase[0],BASE)
        def merge(c):
            f,pv,qv=vector(c),vector(p),vector(q)
            edits=sum(z!=a and z!=b for z,a,b in zip(f,pv,qv))
            return -edits+.25*estimate(c)+(.20*novelty(c) if arm!='got-style' else 0)
        return pick(merge),[p,q],'two-parent graph aggregation and shared mutation grammar'
    if arm=='mosaic-v0-analogue':
        return pick(lambda c:estimate(c)+.15*min(distance(c,x) for x in history)),best[:2],'compact history with diversity-aware retrieval'
    if arm=='mosaic-v1-novelty':
        return pick(lambda c:estimate(c)+.30*novelty(c)),best[:2],'rank unseen executable mechanism traits'
    if arm=='mosaic-v1-split':
        return pick(lambda c:estimate(c)-.08*estimate(c,'l2_demand_miss_pct')-.025*estimate(c,'read_pct')+.22*novelty(c)),best[:2],'separate demand-miss and read-traffic evidence'
    if arm=='mosaic-v2-review-rule':
        proposal_set=[c for c in untested if estimate(c)>=max(estimate(u) for u in untested)-.25]
        candidate=max(proposal_set,key=lambda c:(novelty(c),estimate(c)))
        return candidate,best[:2],'performance screen followed by fixed mechanism novelty rule'
    if arm=='mosaic-v3-guard':
        return pick(lambda c:.6*estimate(c)+.4*estimate(c,'worst_pct')+.15*novelty(c)),best[:2],'guard the worst development workload'
    p=nonbase[0]
    q=nonbase[-1]
    def opponent(c):
        local=.3*(distance(c,q)-distance(c,p))
        guard=.4*estimate(c,'worst_pct') if arm=='mosaic-v6-guarded-opponent-analogue' else 0
        return estimate(c)+local+guard+.18*novelty(c)
    return pick(opponent),[p,q],'contrast measured opponents, with worst-workload guard in V6 analogue'


def emit(path, rows):
    with path.open('w',newline='') as f:
        w=csv.DictWriter(f,fieldnames=list(rows[0]))
        w.writeheader();w.writerows(rows)


def main():
    all_rows=load('development')
    reference={(r['workload'],r['seed']):r for r in all_rows if r['design']==BASE and r['status']=='complete'}
    if set(k[0] for k in reference)!=set(WORK) or len(all_rows)!=len(WORK)*(len(KNOWN)+len(DESIGNS)):
        raise ValueError('Development is incomplete; record failed simulator attempts as rows')
    archive=aggregate(all_rows,reference)
    original={k for k in DESIGNS if k.startswith('paired-')}
    if not original<=archive.keys():
        raise ValueError('Missing measured candidate rows')
    selections=[]; events=[]
    for seed in SEEDS:
        for arm in ARMS:
            rng=random.Random(seed)
            history=[BASE]; observations={BASE:archive[BASE]}
            for step in range(1,BUDGET+1):
                untested=sorted(original-set(history))
                selected, parents, reason=proposal(arm,untested,history,observations,rng)
                history.append(selected); observations[selected]=archive[selected]
                result=observations[selected]
                events.append({'arm':arm,'search_seed':seed,'step':step,'policy':selected,'parents':' '.join(parents),
                               'reason':reason,'observed_ipc_pct':result.get('ipc_pct',''),
                               'observed_reads_pct':result.get('read_pct',''),'eligible':result['eligible'],
                               'traits':' '.join(map(str,vector(selected)))})
            chosen=max(history,key=lambda p:(score(observations[p]),-history.index(p)))
            selections.append({'arm':arm,'search_seed':seed,'attempts':BUDGET,'nominee':chosen,
                               'development_ipc_pct':observations[chosen].get('ipc_pct','')})
    fixed=max(('fixed-near-first','fixed-near-farthest','queue-only'),key=lambda x:score(archive[x]))
    strongest=max(KNOWN,key=lambda x:score(archive[x]))
    choices=sorted(set(x['nominee'] for x in selections)|set(KNOWN)|{fixed,'pass-all'})
    for design in ('fixed-near-first','fixed-near-farthest','queue-only'):
        choices.append(design)
    choices=sorted(set(choices))
    out=HERE/'results';out.mkdir(exist_ok=True)
    emit(out/'search-events.csv',events);emit(out/'search-nominations.csv',selections)
    (out/'development-metrics.json').write_text(json.dumps(archive,indent=2)+'\n')
    (out/'frozen-transfer.json').write_text(json.dumps({'strongest_known_on_development':strongest,
        'best_fixed_substitution_on_development':fixed,'nominated_designs':choices,'heldout_seeds':[131,167]},indent=2)+'\n')
    print(f'{len(selections)} independently scored search histories, {len(events)} equal-budget proposals')
    print('Frozen transfer list:', ', '.join(choices))


if __name__=='__main__':
    main()
