# Execute from replacement-r04 to use exact archived training evaluator.
from pathlib import Path
import sys,os,csv,json,random,math,hashlib
D=Path(__file__).resolve().parent
os.chdir(D.parent/'replacement-r04');sys.path.insert(0,os.getcwd())
import search04 as S
from screen03 import describe,screen
def fd(x,y):
 return 1-sum(len(a&b)/math.sqrt(len(a)*len(b)) for a,b in zip(describe(x),describe(y)))/6
def kd(x,y):return sum(a!=b for a,b in zip(x,y))/8
def write(path,rows):
 with (D/path).open('w') as f:
  for row in rows:f.write(json.dumps(row)+'\n')
rows=[]
# Independent parent selection and exact same mutation masks for two donor strategies.
# Each chain's saved MOSAIC prefixes form matched candidate sets: steps 8..24 inclusive,
# fixed top-performing anchor and seven next best nominees.
for seed in S.seeds:
 h=[json.loads(l) for l in Path(f'search/{seed}-MOSAIC.jsonl').read_text().splitlines()]
 for i in range(8,25):
  ranked=sorted(h[:i],key=lambda v:(-v['fitness'],v['step']))[:8]
  a=ranked[0]['policy']; donors=[r['policy'] for r in ranked[1:]]
  for method,dist in [('Raw configuration distance',kd),('Mechanism distance',fd)]:
   b=max(donors,key=lambda d:dist(a,d))
   # Fixed recombination of feedback implementation, key and recency separately.
   for index,mask in enumerate(((3,4,5,7),(2,3,4,5,7),(0,1,3,4,5,7),(0,2,3,6,7))):
    ch=''.join(b[k] if k in mask else a[k] for k in range(8))
    row=dict(seed=seed,step=i,method=method,parent=a,donor=b,child=ch,mask=mask,parent_fitness=ranked[0]['fitness'],donor_configuration_dist=kd(a,b),donor_mechanism_dist=fd(a,b))
    if ch not in S.features:row['status']='illegal'
    else:
     ev=S.evaluate(ch); row.update(status='complete',fitness=ev['fitness'],hits=ev['hits'],activity=ev['activity'],overlap=screen(ch)[2],changed_from_parent=fd(ch,a),changed_from_donor=fd(ch,b),novel_category=sum(len(c-(p|q)) for c,p,q in zip(describe(ch),describe(a),describe(b))))
    rows.append(row)
write('cross-records.jsonl',rows)
print('cross',len(rows),flush=True)
# Each saved menu is rescored WITHOUT changing history, evaluate highest score subject to
# fixed feedback configuration budgets; matching menu, no sequential causal claim.
budgets={'unconstrained':(32,4),'moderate':(16,3),'strict':(4,1),'disabled':(0,0)}
rows=[]
for seed in S.seeds:
 h=[json.loads(l) for l in Path(f'search/{seed}-MOSAIC.jsonl').read_text().splitlines()]
 for v in h[1:]:
  for mode,(depth,n) in budgets.items():
   el=[]
   for k,p in enumerate(v['options']):
    N=(0,1,3,4)[int(p[3])];H=(1,4,16,32)[int(p[4])] if N else 0
    if N<=n and H<=depth:el.append((k,p))
   row=dict(seed=seed,step=v['step'],condition=mode,depth_cap=depth,rep_cap=n,eligible=len(el),total=len(v['options']))
   if not el:row['status']='no_eligible_candidate'
   else:
    k,p=max(el,key=lambda t:v['scores'][t[0]][-1]);ev=S.evaluate(p);a=ev['activity']
    row.update(status='complete',policy=p,fitness=ev['fitness'],hits=ev['hits'],activity=a,scans=sum(z[10] for z in a),writes=sum(z[11] for z in a),victim_choices=sum(z[0] for z in a))
   rows.append(row)
write('budget-records.jsonl',rows)
print('budget',len(rows),flush=True)
