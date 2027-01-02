import csv, math, json, statistics as st
from pathlib import Path
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
D=Path(__file__).resolve().parent
def read(name):return list(csv.DictReader((D/name).open()))
def write(name,rows):
 if not rows:return
 with (D/name).open('w') as f:
  wr=csv.DictWriter(f,fieldnames=list(dict.fromkeys(k for r in rows for k in r)));wr.writeheader();wr.writerows(rows)
def gmean(v):return math.exp(st.mean(map(math.log,v)))
def hit(r,kind):
 if kind=='total':h,a=int(r['total_hit']),int(r['total_access'])
 else:h=sum(int(r[k+'_hit']) for k in ('load','rfo'));a=sum(int(r[k+'_access']) for k in ('load','rfo'))
 return 100*h/a if a else None
rows=read('fresh-counters.csv');train=read('training-counters.csv');p=read('proposals.csv');sels=read('selected.csv')
rank={}; cases=set((r['app'],int(r['runtime_seed'])) for r in rows); refs=['LRU','shippp','hawkeye','R29','R29best','native']
for r in rows:
 r.update(ipc=float(r['instructions'])/float(r['cycles']),total_rate=hit(r,'total'),demand_rate=hit(r,'demand'))
 rank[(r['id'],r['app'],int(r['runtime_seed']))]=r
allp=list(dict.fromkeys(r['id'] for r in rows))
details=[]; ag=[]
for name in allp:
 for app,seed in sorted(cases):
  k=(name,app,seed)
  if k not in rank:continue
  x=rank[k];d=dict(id=name,app=app,seed=seed,ipc=x['ipc'],instructions=x['instructions'],cycles=x['cycles'],total_hit_rate=x['total_rate'],demand_hit_rate=x['demand_rate'])
  for ref in refs:
   if (ref,app,seed) in rank:
    y=rank[ref,app,seed];d['ipc_vs_'+ref]=x['ipc']/y['ipc'];d['total_pp_vs_'+ref]=x['total_rate']-y['total_rate'];d['demand_pp_vs_'+ref]=x['demand_rate']-y['demand_rate']
  for key in ['raceOffers','raceProbes','raceOpened','raceSkipped','raceVictim','raceRetained','raceCensor','raceExpire','raceLive','raceWrites','raceSecondOpen','raceIdentityReject','raceCapacityReject','blockResolved','blockPermitted','raceChanges','headLabels','headOnlyLabels','activeTicketBytes','raceDisplaced','raceStaleLabels','raceStaleWrites','raceStaleAbstain','racePoolUpdates','racePoolPermit','followStateBytes','committedDirty','priceOffers','priceAccept','pressureLow','pressureMid','pressureHigh','filterSkips','balanceDemand','balanceWrite','streamBalanceBytes','pressureZero','epochComplete','ghostOpened','ghostSkipped','ghostReturn','ghostExpire','ghostLive','ghostUpdates','ghostBytes','epochBytes','earlyReturns','lateReturns','ghostAbstain','ghostDecay']:
   d[key]=int(x['counter_'+{'priceOffers':'offers','priceAccept':'accept'}.get(key,key)]) if x.get('counter_'+{'priceOffers':'offers','priceAccept':'accept'}.get(key,key),'') else None
  details.append(d)
write('per-run-margins.csv',details)
def aggregate(ds,name,scope):
 o=dict(id=name,scope=scope,n=len(ds),geomean_ipc=gmean([x['ipc'] for x in ds]),total_hit_rate=st.mean(x['total_hit_rate'] for x in ds),demand_hit_rate=st.mean(x['demand_hit_rate'] for x in ds))
 for ref in refs:
  v=[x['ipc_vs_'+ref] for x in ds if 'ipc_vs_'+ref in x];o['ipc_pct_vs_'+ref]=100*(gmean(v)-1) if v else None
  for k in ['total','demand']:
   v=[x[k+'_pp_vs_'+ref] for x in ds if k+'_pp_vs_'+ref in x];o[k+'_pp_vs_'+ref]=st.mean(v) if v else None
 for k in ['raceOffers','raceProbes','raceOpened','raceSkipped','raceVictim','raceRetained','raceCensor','raceExpire','raceLive','raceWrites','raceSecondOpen','raceIdentityReject','raceCapacityReject','blockResolved','blockPermitted','raceChanges','headLabels','headOnlyLabels','raceDisplaced','raceStaleLabels','raceStaleWrites','raceStaleAbstain','racePoolUpdates','racePoolPermit','committedDirty','priceOffers','priceAccept','pressureLow','pressureMid','pressureHigh','filterSkips','balanceDemand','balanceWrite','pressureZero','epochComplete','ghostOpened','ghostSkipped','ghostReturn','ghostExpire','ghostLive','ghostUpdates','earlyReturns','lateReturns','ghostAbstain','ghostDecay']:
  v=[x[k] for x in ds if x[k] is not None];o[k]=sum(v) if v else None
 return o
for name in allp:
 ds=[x for x in details if x['id']==name]
 ag.append(aggregate(ds,name,'all'))
 for app in sorted(set(x['app'] for x in ds)):ag.append(aggregate([x for x in ds if x['app']==app],name,app))
write('aggregate.csv',ag)
selected=[]
for s in sels:
 sd=int(s['runtime_seed']);name=s['id'];ds=[x for x in details if x['id']==name and x['seed']==sd]
 if ds:
  v=aggregate(ds,s['arm'],s['seed']);v['nominated']=name;selected.append(v)
write('selected-confirmation.csv',selected)
arms=list(dict.fromkeys(s['arm'] for s in sels))
armagg=[]
for arm in arms:
 ds=[x for s in sels if s['arm']==arm for x in details if x['id']==s['id'] and x['seed']==int(s['runtime_seed'])]
 if ds:armagg.append(aggregate(ds,arm,'all'))
write('arm-aggregate.csv',armagg)
pairs=[('ghost_credit','ghost_observe'),('ghost_asym','ghost_credit'),('observe32','ghost_observe'),('observe128','observe32'),('return32','observe32'),('return128','observe128'),('return128','return32'),('decay128','return128'),('decay128','observe128'),('decay128_nolife','observe128_nolife'),('observe128_nolife','no_life'),('decay128','native'),('return128','fixed24')]
abl=[]
for new,old in pairs:
 for scope in ['all']+sorted({x['app'] for x in details}):
  ds=[(rank[new,a,sd],rank[old,a,sd]) for a,sd in sorted(cases) if (scope=='all' or scope==a) and (new,a,sd) in rank and (old,a,sd) in rank]
  if not ds:continue
  d=dict(new=new,matched=old,scope=scope,n=len(ds),ipc_pct=100*(gmean([x['ipc']/y['ipc'] for x,y in ds])-1),total_pp=st.mean(x['total_rate']-y['total_rate'] for x,y in ds),demand_pp=st.mean(x['demand_rate']-y['demand_rate'] for x,y in ds))
  for key in ['raceOffers','raceProbes','raceOpened','raceWrites','blockResolved','blockPermitted','raceChanges','headLabels','raceVictim','raceRetained','raceDisplaced','raceStaleLabels','raceStaleWrites','raceStaleAbstain','racePoolPermit','committedDirty','priceOffers','priceAccept','pressureLow','pressureMid','pressureHigh','filterSkips','balanceDemand','balanceWrite','pressureZero','epochComplete','ghostOpened','ghostSkipped','ghostReturn','ghostExpire','ghostLive','ghostUpdates','earlyReturns','lateReturns','ghostAbstain','ghostDecay']:
   for i,label in enumerate(['new','old']):
    d[key+'_'+label]=sum(int(pair[i].get('counter_'+{'priceOffers':'offers','priceAccept':'accept'}.get(key,key),0) or 0) for pair in ds)
  abl.append(d)
write('ablation.csv',abl)
plt.rcParams.update({'font.size':9,'svg.fonttype':'none','axes.spines.top':False,'axes.spines.right':False})
fig,axs=plt.subplots(1,2,figsize=(10,6),layout='constrained')
aa=[a for a in ag if a['scope']=='all']
names=[a['id'] for a in aa]; yy=list(range(len(names)))
axs[0].barh(yy,[a['ipc_pct_vs_LRU'] for a in aa],color=['#2A5474' if '128' in n or '32' in n else '#9E9E9E' for n in names]);axs[0].set_yticks(yy,names);axs[0].invert_yaxis();axs[0].axvline(0,color='black',lw=.6);axs[0].set_xlabel('Geomean IPC change vs LRU (%)')
axs[1].barh(yy,[a['priceAccept'] or 0 for a in aa],color=['#2A5474' if '128' in n or '32' in n else '#9E9E9E' for n in names]);axs[1].set_yticks(yy,[]);axs[1].invert_yaxis();axs[1].set_xlabel('Queue-rule clean-victim acceptances (warmup + ROI)')
fig.savefig(D/'ipc-and-labels.svg');plt.close(fig)
fig,axs=plt.subplots(1,2,figsize=(9,4),layout='constrained')
colors=['#315D80','#333333','#AF7F33','#999999'];styles=['-','--','-.',':']
for arm,col,style in zip(arms,colors,styles):
 for sd in sorted({int(x['seed']) for x in p}):
  rr=sorted([x for x in p if x['arm']==arm and int(x['seed'])==sd],key=lambda x:int(x['step']));steps=[int(x['step'])+1 for x in rr]
  sim=[float(x['similarity']) if x['similarity'] else float('nan') for x in rr]; scores=[float(x['score']) if x['score'] else float('nan') for x in rr]
  for ax,v in zip(axs,[sim,scores]):ax.plot(steps,v,color=col,ls=style,alpha=.65,marker='o',ms=2,label=arm if sd==3001 else None)
axs[0].set(ylabel='Prior-mechanism tag cosine',xlabel='Proposal evaluation');axs[1].set(ylabel='Training selection score',xlabel='Proposal evaluation');axs[0].legend(fontsize=7)
fig.savefig(D/'similarity.svg');plt.close(fig)
# Validate all job manifests against raw files and measured counters.
checks=[]
for stage in ['parity','training','fresh']:
 planned=json.loads((D/(stage+'-job-plan.json')).read_text());finished=[json.loads(x) for x in (D/(stage+'-jobs.jsonl')).read_text().splitlines()]
 assert len(planned)==len(finished)
 assert len({(x['window'],x['id'],x['app'],x['runtime_seed']) for x in finished})==len(planned)
 complete=sum(x['status']=='complete' for x in finished)
 checks.append(f'{stage}: planned={len(planned)} complete={complete} failed={len(planned)-complete}')
par=read('parity-counters.csv')
for a in set(x['app'] for x in par):
 for old,new in [('old29LRU','timedLRU'),('old29','native'),('old29ghost','ghost_asym')]:
  x,y=[next(r for r in par if r['app']==a and r['id']==n) for n in [old,new]]
  assert all(x[k]==y[k] for k in ['instructions','cycles','total_hit','total_access','load_hit','load_access','rfo_hit','rfo_access'])
checks.append('Parity: exact instructions, cycles, LLC total/load/RFO counters for 6 old/new pairs.')
(D/'validation.log').write_text('\n'.join(checks)+'\n')
print('\n'.join(checks));print('Aggregate:')
for a in aa:print(a['id'],round(a['ipc_pct_vs_LRU'],4),round(a['ipc_pct_vs_shippp'],4),round(a['ipc_pct_vs_hawkeye'],4),a['raceWrites'])
