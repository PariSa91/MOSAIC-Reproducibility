from pathlib import Path
import pandas as pd,numpy as np,math,json,hashlib,csv
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
D=Path(__file__).resolve().parent
arms=['MOSAIC','Performance','NoCross','Recent4','Soft025','Soft100','Replay']
apps=['lbm','mcf','milc']; pa=apps+['zeusmp','namd']
def gm(xs):return math.exp(sum(math.log(x) for x in xs)/len(xs))
def load(kind):
 f=D/(kind+'-records.jsonl');p=json.loads((D/(kind+'-jobs.json')).read_text())
 a=[json.loads(l) for l in f.read_text().splitlines()]
 assert len(a)==len(p) and all(r['status']=='complete' for r in a),(kind,len(a),len(p))
 assert len({(r['id'],r['app']) for r in a})==len(a)
 for r in a:
  log=D/'logs'/kind/(r['id']+'_'+r['app']+'.log')
  assert hashlib.sha256(log.read_bytes()).hexdigest()==r['log_sha256']
  assert abs(r['instructions']/r['cycles']-r['ipc'])<1e-12
 return pd.DataFrame(a)
rep=load('replacement');train=load('prefetch-train');pf=load('prefetch-eval')
pd.concat([rep,train,pf],ignore_index=True).to_csv(D/'all-counters.csv',index=False)
sel=pd.read_csv(D/'selected.csv');prop=pd.read_csv(D/'proposals.csv');assert len(sel)==21 and len(prop)==525
rep=rep.set_index(['id','app']);train=train.set_index(['id','app']);pf=pf.set_index(['id','app'])
rows=[];per=[]
for r in sel.itertuples():
 for a in apps:
  q=rep.loc[r.id,a];l=rep.loc['LRU',a]
  per.append(dict(arm=r.arm,seed=r.seed,id=r.id,app=a,ipc=q.ipc,LRU=q.ipc/l.ipc,shippp=q.ipc/rep.loc['shippp',a].ipc,hawkeye=q.ipc/rep.loc['hawkeye',a].ipc,hit_pp=100*(q.LLC_total_hr-l.LLC_total_hr),demand_pp=100*(q.LLC_demand_hr-l.LLC_demand_hr)))
per=pd.DataFrame(per);per.to_csv(D/'replacement-paired.csv',index=False)
for arm in arms:
 l=per[per.arm==arm];p=prop[(prop.arm==arm)&(prop.step>0)]
 rows.append(dict(arm=arm,n=len(l),fitness=sel[sel.arm==arm].fitness.mean(),overlap=p.similarity_extended.mean(),**{k:100*(gm(l[k])-1) for k in ['LRU','shippp','hawkeye']},**{a:100*(gm(l[l.app==a].LRU)-1) for a in apps},hit_pp=l.hit_pp.mean(),demand_pp=l.demand_pp.mean()))
for arm in ['shippp','hawkeye']:
 vals=[rep.loc[arm,a].ipc/rep.loc['LRU',a].ipc for a in apps]
 rows.append(dict(arm=arm,n=3,LRU=100*(gm(vals)-1),**{a:100*(v-1) for a,v in zip(apps,vals)}))
r=pd.DataFrame(rows);r.to_csv(D/'replacement-summary.csv',index=False)
pfs=[]
for p in ['NoPrefetch','NextLine',json.load(open(D/'prefetch-nomination.json'))['selected']]:
 vals=[pf.loc[p,a].ipc/pf.loc['NoPrefetch',a].ipc for a in pa]
 pfs.append(dict(policy=p,geomean=100*(gm(vals)-1),**{a:100*(v-1) for a,v in zip(pa,vals)}))
pfs=pd.DataFrame(pfs);pfs.to_csv(D/'prefetch-summary.csv',index=False)
ts=[]
for p in train.index.get_level_values(0).unique():
 vals=[train.loc[p,a].ipc/train.loc['NoPrefetch',a].ipc for a in ['omnetpp','soplex']]
 ts.append(dict(policy=p,omnetpp=100*(vals[0]-1),soplex=100*(vals[1]-1),geomean=100*(gm(vals)-1)))
pd.DataFrame(ts).to_csv(D/'prefetch-training-summary.csv',index=False)
prop['best']=prop.groupby(['arm','seed']).fitness.cummax()
curves=prop.groupby(['arm','step']).agg(best=('best','mean'),overlap=('similarity_extended','mean')).reset_index()
curves.to_csv(D/'trajectories.csv',index=False)
plt.rcParams.update({'font.size':9,'pdf.fonttype':42})
fig,ax=plt.subplots(1,2,figsize=(8,3),layout='constrained')
for arm in arms:
 z=curves[curves.arm==arm];ax[0].plot(z.step,z.best,label=arm,lw=1.3);ax[1].plot(z.step,z.overlap,label=arm,lw=1.3)
ax[0].set(xlabel='Proposal',ylabel='Best observed replay fitness');ax[1].set(xlabel='Proposal',ylabel='Mechanism cosine to nearest reference')
ax[0].legend(fontsize=6,ncol=2);ax[1].grid(alpha=.2);ax[0].grid(alpha=.2);fig.savefig(D/'replacement-trajectories.pdf')
fig,ax=plt.subplots(figsize=(6,3.2),layout='constrained')
x=np.arange(5); z=pfs.set_index('policy')
ax.bar(x-.18,z.loc['NextLine',pa],.36,label='Next-line');ax.bar(x+.18,z.iloc[-1][pa],.36,label='Selected PC stride')
ax.set_xticks(x,pa);ax.set_ylabel('IPC change vs. no prefetch (%)');ax.legend();ax.grid(axis='y',alpha=.2);fig.savefig(D/'prefetch-transfer.pdf')
print(r.round(4).to_string(index=False));print(pfs.round(4).to_string(index=False))
