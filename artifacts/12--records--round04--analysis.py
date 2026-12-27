import pandas as pd,numpy as np,sys,json,re,hashlib
from simulate04 import *
sys.path.insert(0,str(K/'expansion/references'))
import verify
verify.windows.update(W2=(200000,2200000),Athena=(100000,1100000))
# Derive a parser for these traces, omitting the old assumption that only namd has zero replacements.
import inspect
src=inspect.getsource(verify.parse).replace("assert (replacements==0)==(work=='namd')","assert replacements>=0")
exec(src,verify.__dict__)
for a in groups['Athena']:verify.manifest['traces'][a]={'trace':next((D/'extra/traces').glob('*'+a+'*.xz')).name}
old=pd.read_csv('../round03/counters.csv').set_index(['window','id','app'])
def measure():
 data=[];bad=[]
 jobs={(j['window'],j['id'],j['app']):j for j in map(json.loads,open('jobs.jsonl'))}
 for w,p,a in json.load(open('job-plan.json')):
  try:
   job=jobs[w,p,a];f=D/'logs'/w/f'{p}_{a}.log'
   assert job['status']=='complete' and sha(f)==job['sha256']
   raw,ctl=verify.parse(w,a,p if p in refs else 'LRU',f)
   if p not in refs:
    probes,replacements=map(int,re.search(r'Pilot full-set victim calls .*?: (\d+), valid-line replacements: (\d+)',f.read_text()).groups())
    assert probes==replacements
    ctl.update(probes=probes,replacements=replacements)
    if p!='check':
     z={k:int(v) for k,v in re.findall(r'(\w+)=(\d+)',re.search('Round04 choices=.*',f.read_text())[0])}
     assert z['choices']==probes and z['swaps']<=z['tests']<=probes
     assert z['transferAbs']<=24*z['opened']
     assert z['trained']==(z['pairVictim']+z['pairAlt'] if p[-1]=='3' else 0)
     assert z['writes']==(0 if p[0]=='d' else 2*(z['pairVictim']+z['pairAlt']))
     ctl.update(z)
   if w=='W2' and (w,p,a) in old.index:assert all(old.loc[(w,p,a),k]==v for k,v in raw.items())
   data.append(dict(window=w,id=p,app=a,seconds=job['seconds'],digest=sha(f),ipc=raw['instructions']/raw['cycles'],total=100*raw['LLC_TOTAL_hits']/raw['LLC_TOTAL_accesses'],demand=100*(raw['LLC_LOAD_hits']+raw['LLC_RFO_hits'])/(raw['LLC_LOAD_accesses']+raw['LLC_RFO_accesses']),**raw,**ctl))
  except Exception as e:bad.append([w,p,a,repr(e)])
 df=pd.DataFrame(data);df.to_csv('counters.csv',index=False);pd.DataFrame(bad,columns=['window','id','app','error']).to_csv('missing.csv',index=False)
 print(len(data),'verified',len(bad),'missing',bad[:2])
 if bad:return
 d=df.set_index(['window','id','app'])
 for w,apps in groups.items():
  for a in apps:
   for k in raw:assert d.loc[(w,'check',a),k]==d.loc[(w,'LRU',a),k]
 sel=pd.read_csv('selected.csv');rows=[]
 for w,apps in groups.items():
  for seed,g in sel.groupby('seed'):
   ids=dict(zip(g.arm,g.id));ids.update({n:n for n in refs})
   for arm,p in ids.items():
    for a in apps:
     q=d.loc[w,p,a];l=d.loc[w,'LRU',a]
     rows.append(dict(window=w,arm=arm,seed=seed,app=a,id=p,ipc=q.ipc,total=q.total,demand=q.demand,total_pp=q.total-l.total,demand_pp=q.demand-l.demand,**{'vs_'+n:q.ipc/d.loc[(w,j,a),'ipc'] for n,j in ids.items()}))
 x=pd.DataFrame(rows);x.to_csv('ratios.csv',index=False)
 for key,fn in [(['window','arm'],'summary'),(['window','arm','app'],'by-workload'),(['window','arm','seed'],'by-seed')]:
  g=x.groupby(key);t=g[['ipc','total','demand','total_pp','demand_pp']].mean()
  for col in x.columns:
   if col.startswith('vs_'):t[col]=g[col].agg(lambda v:100*np.expm1(np.log(v).mean()))
  t.to_csv(fn+'.csv')
  if fn=='summary':print(t[['vs_LRU','vs_shippp','vs_hawkeye','vs_Control','vs_Round03','vs_NoDuel','vs_DuelOnly']].round(4).to_string())
 z=sel.merge(df,on='id')
 z.groupby(['window','arm'])[['choices','scans','writes','tests','swaps','trained','saturated','pairAlt','pairVictim','pairExpire','pairCensor','seconds']].sum().to_csv('overhead.csv')
if __name__=='__main__':measure()
