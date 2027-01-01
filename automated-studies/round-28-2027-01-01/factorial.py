import csv, math, statistics as st
from pathlib import Path
D=Path(__file__).resolve().parent
def read(n):return list(csv.DictReader((D/n).open()))
def write(n,rs):
 with (D/n).open('w') as f:
  w=csv.DictWriter(f,fieldnames=list(rs[0]));w.writeheader();w.writerows(rs)
r=read('fresh-counters.csv')
q={(x['id'],x['app'],int(x['runtime_seed'])):x for x in r}
def ipc(p,a,s):
 x=q[p,a,s];return int(x['instructions'])/int(x['cycles'])
cases=sorted({(a,s) for (_,a,s) in q})
fac=[]
for scope in ['all']+sorted({a for a,s in cases}):
 ss=[(a,s) for a,s in cases if (scope=='all' or a==scope) and all((p,a,s) in q for p in ['native','no_life','no_queue','neither'])]
 if not ss:continue
 def logratio(p,b):
  return st.mean(math.log(ipc(p,a,s)/ipc(b,a,s)) for a,s in ss)
 L=logratio('native','no_life');L0=logratio('no_queue','neither')
 W=logratio('native','no_queue');W0=logratio('no_life','neither')
 I=L-L0
 fac.append(dict(scope=scope,n=len(ss),life_with_queue_pct=100*math.expm1(L),life_without_queue_pct=100*math.expm1(L0),queue_with_life_pct=100*math.expm1(W),queue_without_life_pct=100*math.expm1(W0),multiplicative_interaction_pct=100*math.expm1(I)))
write('factorial.csv',fac)
sels=read('selected.csv'); d={(x['arm'],int(x['runtime_seed'])):x['id'] for x in sels}; z=[]
for a,s in cases:
 for arm in sorted({k[0] for k in d}):
  p=d[arm,s];b=d['Performance-only',s]
  if (p,a,s) in q and (b,a,s) in q:
   z.append(dict(arm=arm,app=a,seed=s,selected=p,performance_only=b,ipc_ratio=ipc(p,a,s)/ipc(b,a,s)))
write('paired-search.csv',z)
