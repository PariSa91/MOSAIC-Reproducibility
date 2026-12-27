import sys,json,glob,re,os,statistics as st
sys.path.insert(0,'held'); from load import *
cfg=sys.argv[1]
T={}
for f in (HELDFILES if NS else [f'{cfg}_base',f'{cfg}_base_g',f'v3_{cfg}',f'v4_{cfg}']): T.update(table(f'held/{f}_*.jsonl.gz'))
d=json.load(open(f'out2/fig_{cfg}{SUF}.json'))
f3=lambda v:', '.join('%+.1f'%x for x in v)
print(f'### Selected policy per chain ({cfg})\n')
print('| Method | Panel overlap (all proposals) | Training gain, 3 chains | Mean | Held-out mean, 3 chains | Mean | Worst held-out workload, 3 chains | Mean | Held-out demand hit rate, mean |')
print('|---|---|---|---|---|---|---|---|---|')
for k,v in d.items():
    c=v['chains']
    print('| %s | %.2f ± %.2f (n=%d) | %s | %+.1f | %s | %+.1f | %s | %+.1f | %+.1f |'%(k,*v['overlap'],f3([x[2] for x in c]),v['train'],f3([x[3] for x in c]),v['held_mean'],f3([x[4] for x in c]),v['held_worst'],st.mean(x[5] for x in c)))
# ablations: MOSAIC without guard, baselines with guard
rows=[]
for m,lab in [('v4_h','MOSAIC hybrid, guard removed'),('v3_n3','MOSAIC, guard removed')]:
    L=[]
    for r in '678':
        p=f'runs/{m}_r{r}_{cfg}/selected.json'
        if os.path.exists(p):
            s=json.load(open(p))['src']
            if s in T and all(w in T[s] for w in HELD): L.append([T[s][w][0]-LRU[w][0] for w in HELD])
    if L: rows.append((lab,L))
sel=json.load(open(f'runs/selected_{cfg}_base.json'))
for m,lab in [('got','GoT + guard'),('replay','AlphaEvolve-style + guard'),('topk','FunSearch-style + guard')]:
    L=[]
    for r in '678':
        s=sel[f'runs/{m}_r{r}_{cfg}']; b=os.path.basename(s)[:-3]
        g=f'runs/guarded_{cfg}_base/code/{m}_r{r}_{cfg}__{b}_g.cc'
        if g in T and all(w in T[g] for w in HELD): L.append([T[g][w][0]-LRU[w][0] for w in HELD])
        else: print('MISSING',g, file=sys.stderr)
    if L: rows.append((lab,L))
print(f'\n### Guard ablation, same selected policies ({cfg})\n')
print('| Variant | Held-out mean, 3 chains | Worst held-out workload, 3 chains |\n|---|---|---|')
for lab,L in rows: print('| %s | %s | %s |'%(lab,f3([st.mean(g) for g in L]),f3([min(g) for g in L])))
if not os.path.exists(f'out2/allprop_{cfg}{SUF}.json'): sys.exit()
a=json.load(open(f'out2/allprop_{cfg}{SUF}.json'))
N={'got':'GoT','replay':'AlphaEvolve-style','topk':'FunSearch-style','v3_n3 guarded':'MOSAIC','v3_n3 raw':'MOSAIC, guard removed','v4_h guarded':'MOSAIC hybrid','v4_h raw':'MOSAIC hybrid, guard removed'}
print(f'\n### All proposals with complete held-out data ({cfg})\n')
print('| Method | Proposals | Lose more than 5 points on some held-out workload | Median worst-workload gain | Median held-out mean | Median held-out demand gain |\n|---|---|---|---|---|---|')
for k in ['v4_h guarded','v3_n3 guarded','v4_h raw','v3_n3 raw','got','replay','topk']:
    if k in a: x=a[k]; print('| %s | %d | %.0f%% | %+.1f | %+.1f | %+.1f |'%(N[k],x['n'],100*x['lose5'],x['medworst'],x['medmean'],x['meddemand']))
