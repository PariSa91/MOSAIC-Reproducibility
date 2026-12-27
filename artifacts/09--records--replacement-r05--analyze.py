from pathlib import Path
import json,math,pandas as pd,numpy as np
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
D=Path(__file__).resolve().parent
arms=['MOSAIC','Performance','NoCross','Recent4','Soft025','Soft100','Replay']
names=['MOSAIC','Performance only','No crossover','Recent four','Softmax 0.025','Softmax 0.10','Replay']
apps=['omnetpp','soplex','bzip2','gobmk','hmmer','lbm','mcf','milc','namd','zeusmp']
def gm(s):return np.exp(np.log(s).mean())
df=pd.read_csv(D/'replacement-counters.csv')
assert df.status.eq('complete').all()
p=df.set_index(['id','app']);noms=pd.read_csv(D/'frozen-nominations.csv')
rows=[]
for r in noms.itertuples():
 for a in apps:
  x=p.loc[r.id,a];l=p.loc['LRU',a]
  rows.append(dict(arm=r.arm,seed=r.seed,id=r.id,app=a,IPC=x.ipc,ratio=x.ipc/l.ipc,shippp=x.ipc/p.loc['shippp',a].ipc,hawkeye=x.ipc/p.loc['hawkeye',a].ipc,total_hr=x.LLC_total_hr,demand_hr=x.LLC_demand_hr,total_delta=100*(x.LLC_total_hr-l.LLC_total_hr),demand_delta=100*(x.LLC_demand_hr-l.LLC_demand_hr),scans=x.policy_scans,writes=x.policy_writes,choices=x.policy_choices,bytes=x.policy_bytes))
d=pd.DataFrame(rows);d.to_csv(D/'paired.csv',index=False)
s=d.groupby('arm').agg(n=('ratio','size'),ipc_gain=('ratio',lambda z:100*(gm(z)-1)),shippp_gain=('shippp',lambda z:100*(gm(z)-1)),hawkeye_gain=('hawkeye',lambda z:100*(gm(z)-1)),total_pp=('total_delta','mean'),demand_pp=('demand_delta','mean'),total_hr=('total_hr','mean'),demand_hr=('demand_hr','mean'),scans=('scans','sum'),choices=('choices','sum'),writes=('writes','sum'),bytes=('bytes','max')).reindex(arms)
s['scans_per_choice']=s.scans/s.choices;s['writes_per_choice']=s.writes/s.choices
s.to_csv(D/'summary.csv');print(s.round(3).to_string())
folds=[['bzip2','mcf','zeusmp'],['gobmk','lbm','milc'],['hmmer','namd','soplex']]
fr=[]
for i,test in enumerate(folds):
 train=[a for a in apps if a not in test]
 for arm in arms:
  a=d[d.arm==arm]; scores=a[a.app.isin(train)].groupby('seed').ratio.apply(gm).sort_index();seed=scores.idxmax()
  b=a[a.seed==seed];tr=100*(gm(b[b.app.isin(train)].ratio)-1);te=100*(gm(b[b.app.isin(test)].ratio)-1)
  fr.append(dict(fold=i+1,arm=arm,seed=int(seed),id=b.id.iloc[0],train=';'.join(train),test=';'.join(test),train_ipc_gain=tr,held_ipc_gain=te,gap=te-tr))
f=pd.DataFrame(fr);f.to_csv(D/'folds.csv',index=False);print(f.groupby('arm')[['train_ipc_gain','held_ipc_gain','gap']].mean().round(3).to_string())
c=pd.read_json(D/'cross-records.jsonl',lines=True);v=c[c.status=='complete'].copy()
v['fitness_gain_to_parent']=v.fitness-v.parent_fitness
c.groupby(['method','status']).size().to_csv(D/'cross-counts.csv')
cmean=v.groupby('method')[['fitness','fitness_gain_to_parent','donor_mechanism_dist','changed_from_parent','changed_from_donor','novel_category','overlap']].mean()
cmean.to_csv(D/'cross-summary.csv');print(cmean.round(3).to_string())
b=pd.read_json(D/'budget-records.jsonl',lines=True);u=b[b.status=='complete'];u.groupby('condition')[['fitness','scans','writes','victim_choices']].mean().to_csv(D/'budget-summary.csv')
# paired analysis on common menus, not selected survivors
wide=u.pivot(index=['seed','step'],columns='condition',values=['fitness','scans','writes'])
pairs=[]
for cond in ['moderate','strict','disabled']:
 z=wide.loc[:,pd.IndexSlice[:,[cond,'unconstrained']]].dropna()
 for metric in ['fitness','scans','writes']:
  pairs.append(dict(condition=cond,n=len(z),metric=metric,cap_mean=z[metric][cond].mean(),unconstrained=z[metric]['unconstrained'].mean(),delta=(z[metric][cond]-z[metric]['unconstrained']).mean()))
pd.DataFrame(pairs).to_csv(D/'budget-paired.csv',index=False);print(pd.DataFrame(pairs).round(3).to_string(index=False))
pf=pd.read_csv(D/'prefetch-counters.csv');assert pf.status.eq('complete').all();pf=pf.pivot(index='app',columns='id',values='ipc');gain=100*(pf.div(pf.NoPrefetch,axis=0)-1);gain.to_csv(D/'prefetch-gains.csv'); print('Prefetch',100*(pf.div(pf.NoPrefetch,axis=0).apply(gm)-1))
plt.rcParams.update({'font.size':8,'pdf.fonttype':42,'axes.spines.top':False,'axes.spines.right':False})
fig,ax=plt.subplots(2,1,figsize=(8.2,5.7),layout='constrained')
x=np.arange(len(apps))
for arm,name in zip(arms,names):
 q=d[d.arm==arm].groupby('app').ratio.apply(gm).reindex(apps);ax[0].plot(x,100*(q-1),marker='o',ms=3,lw=1.1,label=name)
 q=d[d.arm==arm].groupby('app').total_delta.mean().reindex(apps);ax[1].plot(x,q,marker='o',ms=3,lw=1.1,label=name)
for r,metric in [(ax[0],'IPC change vs. LRU (%)'),(ax[1],'Total LLC hit-rate change (pp)')]:
 for base,style in [('shippp','--'),('hawkeye',':')]:
  y=[100*(p.loc[base,a].ipc/p.loc['LRU',a].ipc-1) if r is ax[0] else 100*(p.loc[base,a].LLC_total_hr-p.loc['LRU',a].LLC_total_hr) for a in apps]
  r.plot(x,y,color='black',ls=style,label=base)
 r.axhline(0,color='gray',lw=.5);r.set(ylabel=metric,xticks=x,xticklabels=apps);r.grid(axis='y',alpha=.18)
ax[0].legend(ncol=4,fontsize=6,loc='best');fig.savefig(D/'ten-workloads.pdf')
fig,ax=plt.subplots(figsize=(7,3.5),layout='constrained')
for i,arm in enumerate(arms):
 z=f[f.arm==arm];a=z.train_ipc_gain.mean();b=z.held_ipc_gain.mean();ax.plot([a,b],[i,i],color='gray');ax.scatter(a,i,color='#284a63',marker='o');ax.scatter(b,i,facecolor='white',edgecolor='#284a63');ax.scatter(z.held_ipc_gain,[i]*len(z),marker='|',c='#284a63',s=60)
ax.set(yticks=range(len(arms)),yticklabels=names,xlabel='Geometric-mean IPC gain over LRU (%)');ax.invert_yaxis();ax.axvline(0,color='gray',lw=.5);ax.grid(axis='x',alpha=.2);fig.savefig(D/'folds.pdf')
fig,ax=plt.subplots(1,2,figsize=(7.2,3),layout='constrained')
methods=['Raw configuration distance','Mechanism distance']
for i,m in enumerate(methods):
 a=v[v.method==m];ax[0].boxplot(a.fitness_gain_to_parent,positions=[i],widths=.5,showfliers=True);ax[1].boxplot(a.changed_from_parent,positions=[i],widths=.5,showfliers=True)
for r,y in [(ax[0],'Child minus parent replay fitness'),(ax[1],'Mechanism distance to parent')]:r.set(xticks=[0,1],xticklabels=['Configuration','Mechanism'],ylabel=y);r.grid(axis='y',alpha=.18)
fig.savefig(D/'crossover.pdf')
fig,ax=plt.subplots(1,2,figsize=(7.2,3),layout='constrained')
bp=pd.DataFrame(pairs)
for i,cond in enumerate(['moderate','strict','disabled']):
 for k,r in [('scans',ax[0]),('fitness',ax[1])]:
  z=bp[(bp.condition==cond)&(bp.metric==k)].iloc[0];r.bar(i-.18,z.unconstrained,.36,color='#a3a3a3',label='Unconstrained' if i==0 else None);r.bar(i+.18,z.cap_mean,.36,color='#284a63',label='Capped' if i==0 else None)
for r,y in [(ax[0],'Mean active-ticket scans'),(ax[1],'Mean replay fitness')]:r.set(xticks=range(3),xticklabels=['Moderate','Strict','Disabled'],ylabel=y);r.grid(axis='y',alpha=.18);r.legend(fontsize=7)
fig.savefig(D/'cost-constraints.pdf')
fig,ax=plt.subplots(figsize=(7.2,3.1),layout='constrained')
x=np.arange(len(apps));a=gain.reindex(apps);ax.bar(x-.18,a.NextLine,.36,label='Next-line',color='#a3a3a3');ax.bar(x+.18,a.d4c1,.36,label='Selected stride',color='#284a63');ax.set(xticks=x,xticklabels=apps,ylabel='IPC gain over no prefetch (%)');ax.legend(fontsize=7);ax.grid(axis='y',alpha=.2);fig.savefig(D/'prefetch.pdf')
