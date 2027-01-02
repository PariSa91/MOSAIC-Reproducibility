import csv,math,statistics as st
from pathlib import Path
D=Path(__file__).resolve().parent
def read(n):return list(csv.DictReader((D/n).open()))
def write(n,rs):
 with (D/n).open('w') as f:
  w=csv.DictWriter(f,fieldnames=list(rs[0]));w.writeheader();w.writerows(rs)
r=read('fresh-counters.csv');q={(x['id'],x['app'],int(x['runtime_seed'])):x for x in r}
def ipc(p,a,s):
 x=q[p,a,s];return int(x['instructions'])/int(x['cycles'])
cases=sorted({(a,s) for (_,a,s) in q})
sels=read('selected.csv');d={(x['arm'],int(x['runtime_seed'])):x['id'] for x in sels}
z=[]
for a,s in cases:
 for arm in sorted({k[0] for k in d}):
  p=d[arm,s];b=d['Performance-only',s]
  if (p,a,s) in q and (b,a,s) in q:
   z.append(dict(arm=arm,app=a,seed=s,selected=p,performance_only=b,ipc_ratio=ipc(p,a,s)/ipc(b,a,s)))
write('paired-search.csv',z)
# Distinct new phase and repeat diagnostics reported separately.
agg=[]
for sname,ss in [('reused',[(a,s) for a,s in cases if a not in ('facesim30','components_shortcut')]),('new_phase',[(a,s) for a,s in cases if a in ('facesim30','components_shortcut')])]:
 for p in sorted({k[0] for k in q}):
  rr=[(a,s) for a,s in ss if (p,a,s) in q and ('LRU',a,s) in q]
  if not rr:continue
  o=dict(scope=sname,id=p,n=len(rr))
  for b in ('LRU','shippp','hawkeye','R29','R29best','native','fixed24','fixed6','fixed0'):
   vv=[ipc(p,a,s)/ipc(b,a,s) for a,s in rr if (b,a,s) in q]
   o['ipc_pct_vs_'+b]=100*math.expm1(st.mean(map(math.log,vv))) if vv else None
  agg.append(o)
write('partition-aggregate.csv',agg)
