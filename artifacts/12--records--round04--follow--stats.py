import sys
from pathlib import Path
sys.path.insert(0,str(Path.cwd()))
import analysis as m
import pandas as pd,numpy as np
import os
sel=pd.read_csv('selected.csv');sel=sel[sel.arm.isin(['MOSAIC','Control'])]
main=pd.read_csv('counters.csv'); m.old=m.old.iloc[:0];m.D=m.D/'follow'
os.chdir('follow')
import inspect
exec(inspect.getsource(m.measure).split(' d=df.set_index')[0],m.__dict__)
m.measure()
f=pd.read_csv('counters.csv');assert len(f)==40
assert all('fallback' in x.read_text() for x in Path('logs').glob('*/*.log'))
g=f.merge(sel,on='id')
base=main.set_index(['window','app','id']);out=[]
for r in g.itertuples():
 a=base.loc[r.window,r.app,r.id];ctrl=g[(g.seed==r.seed)&(g.arm=='Control')&(g.app==r.app)].iloc[0]
 out.append(dict(window=r.window,arm=r.arm,seed=r.seed,id=r.id,app=r.app,ipc=r.ipc,vs_parent=r.ipc/a.ipc,vs_modified_control=r.ipc/ctrl.ipc,**{'vs_'+p:r.ipc/base.loc[r.window,r.app,p].ipc for p in m.refs},wb_hits=r.LLC_WRITEBACK_hits,old_wb_hits=a.LLC_WRITEBACK_hits,total_pp=r.total-a.total,demand_pp=r.demand-a.demand,fallback=r.fallback,choices=r.choices))
z=pd.DataFrame(out);z.to_csv('ratios.csv',index=False)
for key,name in [(['window','arm'],'summary'),(['window','arm','app'],'by-workload'),(['window','arm','seed'],'by-seed')]:
 b=z.groupby(key);t=b[['total_pp','demand_pp']].mean()
 for k in ['choices','fallback']:t[k]=b[k].sum()
 for k in z.columns:
  if k.startswith('vs_'):t[k]=b[k].agg(lambda a:100*np.expm1(np.log(a).mean()))
 t.to_csv(name+'.csv')
 print(t.round(4).to_string())
