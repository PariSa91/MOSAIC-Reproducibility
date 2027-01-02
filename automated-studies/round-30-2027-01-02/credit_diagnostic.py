"""Frozen horizon contrasts from full simulator counters; diagnostic analysis, never selection."""
from pathlib import Path
import csv,math,statistics as st
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
D=Path(__file__).resolve().parent
pairs=[('ghost_observe','native'),('observe32','ghost_observe'),('observe128','observe32'),('return32','observe32'),('return128','observe128'),('decay128','observe128'),('decay128_nolife','observe128_nolife')]
fields=['ghostOpened','ghostSkipped','ghostReturn','earlyReturns','lateReturns','ghostExpire','ghostLive','ghostUpdates','ghostAbstain','ghostDecay','pressureHigh']
modes=['ghost_observe','ghost_credit','ghost_asym','observe32','return32','observe128','return128','decay128','observe128_nolife','decay128_nolife']
def read(s):return list(csv.DictReader((D/(s+'-counters.csv')).open()))
def write(n,r):
 with (D/n).open('w') as f:
  w=csv.DictWriter(f,fieldnames=list(r[0]));w.writeheader();w.writerows(r)
out=[];ms=[]
for s in ['training','fresh']:
 rows=read(s);apps=sorted({r['app'] for r in rows})
 for scope in ['all']+apps:
  subset=[r for r in rows if scope=='all' or r['app']==scope]
  for p in modes:
   rr=[r for r in subset if r['id']==p]
   if not rr:continue
   a=dict(stage=s,scope=scope,id=p,n=len(rr))
   a.update({f:sum(int(r.get('counter_'+f,0) or 0) for r in rr) for f in fields})
   assert a['ghostOpened']==a['ghostReturn']+a['ghostExpire']+a['ghostLive']
   assert a['ghostReturn']==a['earlyReturns']+a['lateReturns']
   a['return_fraction_resolved']=a['ghostReturn']/(a['ghostReturn']+a['ghostExpire']) if a['ghostReturn']+a['ghostExpire'] else None
   a['return_fraction_opened']=a['ghostReturn']/a['ghostOpened'] if a['ghostOpened'] else None
   a['live_fraction_opened']=a['ghostLive']/a['ghostOpened'] if a['ghostOpened'] else None
   out.append(a)
  by={(r['id'],r['app'],r['runtime_seed']):r for r in subset}
  cases=sorted({(r['app'],r['runtime_seed']) for r in subset})
  for p,q in pairs:
   z=[(by[p,a,b],by[q,a,b]) for a,b in cases if (p,a,b) in by and (q,a,b) in by]
   if not z:continue
   def ipc(r):return int(r['instructions'])/int(r['cycles'])
   d=[100*(ipc(x)/ipc(y)-1) for x,y in z]
   ms.append(dict(stage=s,scope=scope,policy=p,matched=q,n=len(z),geomean_pct=100*math.expm1(st.mean(math.log(ipc(x)/ipc(y)) for x,y in z)),min_pct=min(d),max_pct=max(d),wins=sum(v>0 for v in d),ties=sum(v==0 for v in d),losses=sum(v<0 for v in d)))
write('credit-labels.csv',out);write('credit-contrasts.csv',ms)
a=[r for r in out if r['stage']=='fresh' and r['scope']=='all']
fig,ax=plt.subplots(1,2,figsize=(10,5),layout='constrained')
y=range(len(a));left=[0]*len(a)
for field,col,label in [('earlyReturns','#555555','Early return'),('lateReturns','#9b9b9b','Late return'),('ghostExpire','#d1d1d1','Expiry'),('ghostLive','#f0f0f0','Still live')]:
 v=[r[field]/max(1,r['ghostOpened'])*100 for r in a];ax[0].barh(list(y),v,left=left,label=label,color=col,edgecolor='black',linewidth=.25);left=[x+z for x,z in zip(left,v)]
ax[0].set_yticks(list(y),[r['id'] for r in a]);ax[0].invert_yaxis();ax[0].set_xlabel('Share of opened histories (%)');ax[0].legend(fontsize=7,loc='lower right')
b=[r for r in ms if r['stage']=='fresh' and r['scope']=='all'];ax[1].barh(range(len(b)),[r['geomean_pct'] for r in b],color='#777777');ax[1].set_yticks(range(len(b)),[r['policy']+' / '+r['matched'] for r in b],fontsize=8);ax[1].invert_yaxis();ax[1].axvline(0,color='black',lw=.7);ax[1].set_xlabel('Matched geomean IPC change (%)')
fig.savefig(D/'credit-diagnostic.svg')
