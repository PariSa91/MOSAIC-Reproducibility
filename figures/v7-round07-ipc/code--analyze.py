from run import *
import numpy as np,pandas as pd,matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D
def gm(x):
 a=np.array(x,dtype=float)
 return np.exp(np.log(a).mean()) if len(a) and np.all(np.isfinite(a)) and np.all(a>0) else np.nan
def reparse(stage):
 jobs=json.load(open(D/(stage+'-job-plan.json')))
 rows=[]
 for j in jobs:
  a=parse(j);log=D/'logs'/j[0]/f'{j[1]}_{j[2]}.log'
  if a is None:continue
  for line in log.read_text().splitlines():
   prefix=line.partition(' ')[0]
   if prefix in ('Round05','Round06','Round07','Gate'):
    for k,v in re.findall(r'(\w+)=(-?\d+)',line):a[f'{prefix}_{k}']=int(v)
  rows.append(a)
 d=pd.DataFrame(rows);d.to_csv(D/(stage+'-all-counters.csv'),index=False)
 return d
def main():
 t=reparse('training');d=reparse('test')
 if (D/'confirmation-job-plan.json').exists():
  groups['CPU17']=(['xalancbmk_s','cam4_s','mcf_s'],D/'fresh17',200000,2200000)
  d=pd.concat([d,reparse('confirmation')],ignore_index=True)
 panels=[x for x in ['W2_dev','Athena_dev','NewLater','NewCanneal','CPU17'] if x in groups]
 parity=[]
 metrics=['instructions','cycles','total_access','total_hit','total_miss','load_access','load_hit','load_miss','writeback_access','writeback_hit','writeback_miss','rfo_access','rfo_hit','rfo_miss','dram_read','dram_write','wq_full','dbus_congested']
 for stage,f in [('train',t),('test',d)]:
  for (w,app),k in f.groupby(['window','app']):
   k=k.set_index('id')
   for l,r in [('LRU','00000010_0000'),('R6clean','11021123_2000'),('R6stream','11021123_1000'),('R5winner','11021123_1000')]:
    miss=[i for i in [l,r] if i not in k.index]
    diff=[m for m in metrics if not miss and k.loc[l,m]!=k.loc[r,m]]
    parity.append(dict(stage=stage,window=w,app=app,a=l,b=r,status='missing' if miss else 'match' if not diff else 'DIFF',differences=';'.join(diff)))
 pd.DataFrame(parity).to_csv(D/'parity.csv',index=False)
 selected=pd.read_csv(D/'selected.csv');mainarms=['MOSAIC','Control','Nearest','Random']
 # Match each named policy by same suite/workload and seed. Preserve distinct physical runs.
 rows=[]
 for w,apps in [(w,groups[w][0]) for w in panels]:
  z=d[d.window==w].set_index(['id','app'])
  for seed in [8021,8022,8023]:
   ids={r.arm:r.id for r in selected.itertuples() if r.seed==seed}|{p:p for p in refs};ids['R6winner']='R6stream' if seed==8022 else 'R6clean'
   for arm,p in ids.items():
    for a in apps:
     def get(i,k):
      return z.loc[(i,a),k] if (i,a) in z.index and k in z.columns else np.nan
     ipc=get(p,'ipc')
     x=dict(window=w,app=a,seed=seed,arm=arm,id=p,ipc=ipc,missing=not np.isfinite(ipc))
     for ref in ['LRU','shippp','hawkeye','Control','Nearest','Random','R5winner','R6winner','NoGate','CleanFirst','StreamGate','NoAdaptive','MatchedLRU','ShortTwin']:
      ipcbase=get(ids[ref],'ipc');x['ratio_'+ref]=ipc/ipcbase if np.isfinite(ipcbase) else np.nan
     for key in ('dram_read','dram_write','wq_full','dbus_congested','Round06_probes','Round06_commits','Round06_committedDirty','Round06_offers','Round06_accept','Round06_regretUpdates','Round07_ticketOpened','Round07_ticketExpired','Round07_ticketRetainedEvicted','Round07_ticketReinserted','Round07_ticketOverflow','Round07_ticketSkipped','Round07_ticketLive','Round06_pressureSum','Round06_q0','Round06_q1','Round06_q2','Round06_q3'): x[key]=get(p,key)
     for kind in ['total','load','rfo','writeback','demand']:
      hit=get(p,kind+'_hit') if kind!='demand' else get(p,'load_hit')+get(p,'rfo_hit')
      access=get(p,kind+'_access') if kind!='demand' else get(p,'load_access')+get(p,'rfo_access')
      baseh=get('LRU',kind+'_hit') if kind!='demand' else get('LRU','load_hit')+get('LRU','rfo_hit')
      basea=get('LRU',kind+'_access') if kind!='demand' else get('LRU','load_access')+get('LRU','rfo_access')
      x[kind+'_hr']=hit/access if access>0 else np.nan
      x[kind+'_delta_pp']=100*(hit/access-baseh/basea) if access>0 and basea>0 else np.nan
     rows.append(x)
 paired=pd.DataFrame(rows);paired.to_csv(D/'paired.csv',index=False)
 refs2=[c for c in paired if c.startswith('ratio_')]
 def agg(keys):
  out=[]
  for vals,g in paired.groupby(keys):
   if not isinstance(vals,tuple):vals=(vals,)
   r=dict(zip(keys,vals));r['n_expected']=len(g);r['n_complete']=g.ipc.notna().sum()
   for c in refs2:
    r[c+'_n']=g[c].notna().sum();r[c+'_pct']=100*(gm(g[c].dropna())-1)
   for c in [x for x in g if x.endswith('_delta_pp')]:r[c]=g[c].mean()
   out.append(r)
  return pd.DataFrame(out)
 summary=agg(['window','arm']);summary.to_csv(D/'summary.csv',index=False)
 agg(['window','arm','seed']).to_csv(D/'by-seed.csv',index=False);agg(['window','arm','app']).to_csv(D/'by-workload.csv',index=False)
 # Fixed diagnostic: independent of nominated policies.
 diag=[]
 pairs=[('3100','5100','newest_fixed_vs_short'),('4100','6100','best_fixed_vs_short'),('7100','8100','probation_fixed_vs_short'),('5100','5111','newest_short_vs_8_sampled'),('5111','5121','newest_8_vs_32_sampled'),('6100','6121','best_short_vs_32_sampled'),('8100','8111','probation_short_vs_8_sampled'),('8111','8121','probation_8_vs_32_sampled'),('8121','8120','probation_sampled_vs_all_32'),('3100','7100','fixed_newest_vs_probation'),('5121','8121','delayed_newest_vs_probation'),('4100','6121','best_fixed_vs_32_sampled')]
 for (w,a),g in pd.concat([t,d]).groupby(['window','app']):
  z=g.set_index('id')
  for parent in parents:
   for r1,r2,label in pairs:
    x,y=parent+'_'+r1,parent+'_'+r2
    if x not in z.index or y not in z.index:diag.append(dict(window=w,app=a,parent=parent,a=x,b=y,label=label,status='missing'));continue
    xx,yy=z.loc[x],z.loc[y]
    rec=dict(window=w,app=a,parent=parent,a=x,b=y,label=label,status='complete',ratio=yy.ipc/xx.ipc,ipc_a=xx.ipc,ipc_b=yy.ipc,write_a=xx.dram_write,write_b=yy.dram_write)
    for k in ['Round06_regretUpdates','Round06_accept','Round06_offers','Round07_ticketOpened','Round07_ticketSkipped','Round07_ticketOverflow','Round07_ticketExpired','Round07_ticketRetainedEvicted','Round07_ticketReinserted','Round07_ticketGeneration','Round07_ticketLive','Round07_ticketScans']:
     for su,obj in [('a',xx),('b',yy)]:rec[k+'_'+su]=obj.get(k,np.nan)
    diag.append(rec)
 dg=pd.DataFrame(diag);dg.to_csv(D/'diagnostic.csv',index=False)
 dd=[]
 for (w,p,label),g in dg.groupby(['window','parent','label']):
  row=dict(window=w,parent=p,label=label,n=g.ratio.count(),gain_pct=100*(gm(g.ratio.dropna())-1),wins=(g.ratio>1).sum(),losses=(g.ratio<1).sum(),ties=(g.ratio==1).sum())
  for k in [x for x in g if x.startswith(('Round06_','Round07_'))]:row[k]=g[k].sum(min_count=1)
  dd.append(row)
 pd.DataFrame(dd).to_csv(D/'diagnostic-summary.csv',index=False)
 account=[]
 for r in pd.concat([t,d]).to_dict('records'):
  if not np.isfinite(r.get('Round07_ticketOpened',np.nan)):continue
  total=sum(r[k] for k in ['Round07_ticketExpired','Round07_ticketRetainedEvicted','Round07_ticketReinserted','Round07_ticketGeneration','Round07_ticketLive','Round06_regretUpdates'])
  expected=r['Round07_ticketOpened'];elig=r['Round06_offers']
  offer_check=(r['Round07_ticketOpened']+r['Round07_ticketSkipped']+r['Round07_ticketOverflow'])==elig if int(r['id'].split('_')[1][0]) in (5,6,8) else True
  account.append(dict(window=r['window'],app=r['app'],id=r['id'],opened=expected,accounted=total,valid=expected==total,offer_check=offer_check))
 pd.DataFrame(account).to_csv(D/'ticket-accounting.csv',index=False)
 # Everything, including negative differences and overlap.
 prop=pd.read_csv(D/'proposals.csv')
 plotcolors={'MOSAIC':'#194d79','Control':'#aa3e3e','Nearest':'#3a7645','Random':'#8266a3'}
 fig,axes=plt.subplots(3,2,figsize=(10,10),sharex=True,sharey='col')
 for i,seed in enumerate(sorted(prop.seed.unique())):
  for arm in mainarms:
   x=prop[(prop.seed==seed)&(prop.arm==arm)].sort_values('step')
   axes[i,0].plot(x.step,x.cosine.where(x.score.notna()),marker='o',ms=3,lw=1,color=plotcolors[arm],label=arm)
   axes[i,0].scatter(x.loc[x.score.isna(),'step'],x.loc[x.score.isna(),'cosine'],marker='x',color=plotcolors[arm],s=12)
   axes[i,1].plot(x.step,(x.score-1)*100,marker='o',ms=3,lw=1,color=plotcolors[arm],label=arm)
  axes[i,0].set_ylabel(f'Seed {seed}\nMax reference cosine')
  axes[i,0].axhspan(0.30,.55,color='#edf5ec');axes[i,0].axhspan(.78,1,color='#fae9e7');axes[i,0].set_ylim(.3,1.01)
  axes[i,1].set_ylabel('Training objective\n(% above LRU)')
  for ax in axes[i]:ax.grid(alpha=.18);ax.set_xticks(range(0,21,4))
 axes[0,0].set_title('Mechanism-feature cosine (not source cosine)');axes[0,1].set_title('Measured full-simulator reward')
 axes[2,0].set_xlabel('Proposal step');axes[2,1].set_xlabel('Proposal step')
 axes[0,0].legend(ncol=2,fontsize=8,loc='lower right');fig.tight_layout();fig.savefig(D/'trajectories.png',dpi=170);fig.savefig(D/'trajectories.pdf');plt.close(fig)
 diffs=[]
 for seed in sorted(prop.seed.unique()):
  p=prop[prop.seed==seed].pivot(index='step',columns='arm',values=['cosine','score'])
  for c in ['Control','Nearest','Random']:
   for k in ['cosine','score']:
    diff=p[k]['MOSAIC']-p[k][c]
    diffs.append(dict(seed=seed,metric=k,comparison=c,lower=(diff<-1e-12).sum(),equal=(diff.abs()<=1e-12).sum(),higher=(diff>1e-12).sum(),missing=diff.isna().sum()))
 pd.DataFrame(diffs).to_csv(D/'trajectory-paired.csv',index=False)
 fig,axes=plt.subplots((len(panels)+1)//2,2,figsize=(11,4*((len(panels)+1)//2)),sharey=False);axes=axes.ravel()
 for ax in axes[len(panels):]:ax.set_visible(False)
 labels=['MOSAIC','Control','Nearest','Random','R5winner','R6winner','shippp','hawkeye','MatchedLRU']
 for ax,w in zip(axes,panels):
  s=summary[(summary.window==w)].set_index('arm')
  vals=[s.loc[x,'ratio_LRU_pct'] for x in labels]
  ax.barh(range(len(labels)),vals,color=[plotcolors.get(x,'#8b9298') for x in labels]);ax.set_yticks(range(len(labels)),labels=labels);ax.invert_yaxis();ax.axvline(0,c='k',lw=.7);ax.set_title(w);ax.set_xlabel('Geometric mean IPC uplift vs LRU (%)');ax.grid(axis='x',alpha=.2)
 fig.tight_layout();fig.savefig(D/'ipc.png',dpi=170);fig.savefig(D/'ipc.pdf');plt.close(fig)
 # Per-workload observed performance (no missing bars fabricated).
 wtab=pd.read_csv(D/'by-workload.csv');fig,axs=plt.subplots(len(panels),1,figsize=(11,2.8*len(panels)))
 for ax,w in zip(axs,panels):
  k=wtab[wtab.window==w].pivot(index='app',columns='arm',values='ratio_LRU_pct');k=k.reindex(columns=['MOSAIC','Control','R5winner','R6winner','shippp','hawkeye','MatchedLRU'])
  k.plot.bar(ax=ax,width=.8,color=['#194d79','#aa3e3e','#8b9298','#b79151','#4e8b64','#ab80c5']);ax.axhline(0,c='k',lw=.7);ax.set_ylabel('IPC uplift (%)');ax.set_title(w);ax.set_xlabel('');ax.tick_params(axis='x',rotation=0);ax.legend(fontsize=7,ncol=3)
 fig.tight_layout();fig.savefig(D/'per-workload.png',dpi=170);fig.savefig(D/'per-workload.pdf');plt.close(fig)
 print('PARITY',pd.DataFrame(parity).status.value_counts().to_dict());print('TRAJECTORIES',prop.groupby('arm').agg(n=('step','size'),mean=('cosine','mean'),min=('cosine','min'),max=('cosine','max'),valid=('score','count')).to_string())
 print(summary[summary.arm.isin(labels)][['window','arm','n_expected','n_complete']+[x+'_pct' for x in ['ratio_LRU','ratio_shippp','ratio_hawkeye','ratio_Control','ratio_R5winner','ratio_R6winner','ratio_MatchedLRU']]].to_string(index=False))
 print('DIAGNOSTIC',pd.DataFrame(dd)[['window','parent','label','n','gain_pct','wins','losses','ties','Round06_regretUpdates_a','Round06_regretUpdates_b','Round07_ticketOpened_b','Round07_ticketOverflow_b']].to_string(index=False));print('TICKET ACCOUNTING',pd.DataFrame(account)[['valid','offer_check']].all().to_dict())
if __name__=='__main__':main()
