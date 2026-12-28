from run import *
import math
import pandas as pd,numpy as np
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
plt.rcParams.update({'font.family':'DejaVu Serif','font.size':10,'axes.spines.top':False,'axes.spines.right':False,'pdf.fonttype':42})
def geo(v):
 v=np.asarray(v,float);v=v[np.isfinite(v)]
 return 100*np.expm1(np.log(v).mean()) if len(v) and np.all(v>0) else np.nan
def main():
 audit=[];parity=[]
 for stage in ['training','test']:
  plan=json.loads((D/(stage+'-job-plan.json')).read_text())
  rec=[json.loads(l) for l in (D/(stage+'-jobs.jsonl')).read_text().splitlines()]
  assert len(rec)==len(plan)
  look={(a['window'],a['id'],a['app'],a['runtime_seed']):a for a in rec};assert len(look)==len(plan)
  for j in plan:
   a=look[tuple(j)]; row=dict(zip(['window','id','app','runtime_seed'],j)); row['status']=a['status']
   if a['status']=='complete':
    q=parse(j);assert q and q['log_sha256']==a['sha256'] and q['instructions']==a['roi_count']
    assert sha(sources[j[0]][j[2]])==a['trace_sha256'] and sha(Path(a['cmd'][0]))==a['exe_sha256']
    if 'POLICY_LIB' in a['env']:assert sha(Path(a['env']['POLICY_LIB']))==a['policy_sha256']
    row['log_sha256']=a['sha256']
    if q.get('counter_lifeMode'):
     c=lambda k:q['counter_'+k]
     assert c('lifeIntervals')==c('lifePredict')==c('commits')
     assert 16*c('lifeSampled')==c('lifeObservations')==sum(c(f'lifeAge{i}') for i in range(4))
     assert c('lifePositives')==sum(c(f'lifePositiveAge{i}') for i in range(4))
     assert 0<=c('lifePositives')<=c('lifeObservations') and c('lifeNonneutral')<=c('lifePredict') and c('lifeUpdates')<=c('lifeObservations')
     assert c('lifeSampled')<=c('lifeIntervals')
   audit.append(row)
 pd.DataFrame(audit).to_csv(D/'verified-jobs.csv',index=False)
 t=pd.read_csv(D/'training-counters.csv');a=pd.read_csv(D/'test-counters.csv')
 for (w,app,seed),g in pd.concat([t,a]).groupby(['window','app','runtime_seed']):
  z=g.set_index('id')
  if not {'LRU','00000010_u00'}<=set(z.index):continue
  cols=['instructions','cycles','total_hit','total_access','load_hit','load_access','rfo_hit','rfo_access','writeback_hit','writeback_access']
  ok=all(z.loc['LRU',c]==z.loc['00000010_u00',c] for c in cols)
  parity.append(dict(window=w,app=app,seed=seed,parity=ok))
 pd.DataFrame(parity).to_csv(D/'parity.csv',index=False);assert all(x['parity'] for x in parity)
 n=pd.read_csv(D/'selected.csv');pr=pd.read_csv(D/'proposals.csv');refs2=a[a.id.isin(refs)].pivot(index=['window','app','runtime_seed'],columns='id',values='ipc')
 rr=[]
 fields=['ipc','instructions','cycles','total_access','total_hit','load_access','load_hit','rfo_access','rfo_hit','writeback_access','writeback_hit','dram_write','wq_full','dbus_congested','counter_lifeSampled','counter_lifeObservations','counter_lifePositives','counter_lifeNonneutral','counter_lifePredict','counter_committedDirty']
 for _,z in n.iterrows():
  for w in ['fresh','development']:
   for app in sources[w]:
    r=dict(window=w,app=app,seed=z.seed,runtime_seed=z.runtime_seed,arm=z.arm,id=z.id)
    x=a[(a.window==w)&(a.app==app)&(a.runtime_seed==z.runtime_seed)&(a.id==z.id)]
    r.update({k:np.nan for k in fields+['total_hr','demand_hr']+['ratio_'+p for p in refs]})
    if len(x)==1:
     x=x.iloc[0];r.update({k:x.get(k,np.nan) for k in fields})
     r['total_hr']=100*x.total_hit/x.total_access if x.total_access else np.nan
     d=x.load_access+x.rfo_access;r['demand_hr']=100*(x.load_hit+x.rfo_hit)/d if d else np.nan
     for p in refs:
      key=(w,app,z.runtime_seed)
      v=refs2.loc[key].get(p,np.nan) if key in refs2.index else np.nan;r['ratio_'+p]=x.ipc/v
    rr.append(r)
 x=pd.DataFrame(rr);arms=['MOSAIC','Control','Nearest','Random','Off','Signature','Age','Joint','Ungated','MatchedLRU']
 for arm in arms:
  y=x[x.arm==arm].set_index(['window','app','seed']).ipc
  x['ratio_'+arm]=[r.ipc/y.get((r.window,r.app,r.seed),np.nan) for _,r in x.iterrows()]
 x.to_csv(D/'paired.csv',index=False)
 ratios=['ratio_'+p for p in refs+arms]
 def group(keys,name):
  out=[]
  for vals,g in x.groupby(keys):
   out.append(dict(zip(keys,vals),expected=len(g),complete=int(g.ipc.notna().sum()),**{c:geo(g[c]) for c in ratios},**{c+'_n':int(g[c].notna().sum()) for c in ratios},mean_ipc=g.ipc.mean(),total_hr=g.total_hr.mean(),demand_hr=g.demand_hr.mean(),dram_writes=g.dram_write.mean(),wq_full=g.wq_full.mean()))
  df=pd.DataFrame(out);df.to_csv(D/(name+'.csv'),index=False);return df
 summary=group(['window','arm'],'geomean');apps=group(['window','app','arm'],'by-workload');group(['window','seed','arm'],'by-seed')
 colors={'MOSAIC':'#203b56','Control':'#8b2828','Nearest':'#565656','Random':'#8b795d'}
 fig,ax=plt.subplots(3,1,figsize=(8,7),sharex=True,layout='constrained')
 for a1,(seed,g) in zip(ax,pr.groupby('seed')):
  for arm,z in g.groupby('arm'):
   a1.plot(z.step,z.cosine.where(z.score.notna()),marker='o',ms=3,lw=.9,c=colors[arm],label=arm)
  a1.axhline(.55,color='.6',ls=':');a1.axhline(.78,color='.6',ls='--');a1.set_ylim(0,1);a1.set_ylabel(f'{seed}\nMechanism cosine')
 ax[0].legend(ncol=4,frameon=False);ax[-1].set_xlabel('Proposal iteration (0 = common start)');fig.savefig(D/'trajectories.pdf');fig.savefig(D/'trajectories.png',dpi=180);plt.close(fig)
 fig,ax=plt.subplots(1,2,figsize=(10,5.5),layout='constrained')
 for a1,w in zip(ax,['fresh','development']):
  z=summary[summary.window==w].set_index('arm').ratio_LRU.copy()
  if w in refs2.index.get_level_values(0):
   b=refs2.loc[w];z=pd.concat([z,pd.Series({k:geo(b[k]/b.LRU) for k in refs})])
  z=z.reindex(arms+refs);a1.barh(z.index,z,color=['#203b56']+['#999999']*(len(arms)-1)+['#565656']*len(refs));a1.invert_yaxis();a1.axvline(0,c='black',lw=.6);a1.set_title(w);a1.set_xlabel('Geomean IPC vs LRU (%)')
 fig.savefig(D/'ipc.pdf');fig.savefig(D/'ipc.png',dpi=180);plt.close(fig)
 fig,ax=plt.subplots(1,2,figsize=(10,4),layout='constrained')
 for a1,w in zip(ax,['fresh','development']):
  z=apps[(apps.window==w)&apps.arm.isin(['MOSAIC','Control','Off','Signature','Age','Joint'])]
  z.pivot(index='app',columns='arm',values='ratio_LRU').plot.bar(ax=a1,rot=25,width=.85,color=['#777777','#922f2f','#c0c0c0','#203b56','#555555','#aaaaaa']);a1.axhline(0,c='black',lw=.5);a1.set_title(w);a1.set_ylabel('IPC vs LRU (%)');a1.legend(frameon=False,fontsize=7)
 fig.savefig(D/'per-workload.pdf');fig.savefig(D/'per-workload.png',dpi=180);plt.close(fig)
 print(pd.DataFrame(audit).status.value_counts());print('LRU parity',len(parity))
 print(summary[['window','arm','complete','ratio_LRU','ratio_shippp','ratio_hawkeye','ratio_R8','ratio_Control','ratio_Off']].to_string(index=False))
 print(pr[pr.step>0].groupby('arm').cosine.agg(['mean',lambda c:(c<.55).sum(),lambda c:(c>=.78).sum()]))
if __name__=='__main__':main()
