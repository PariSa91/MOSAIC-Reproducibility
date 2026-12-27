from run import *
import math,random
import numpy as np,pandas as pd
sys.path.insert(0,str(R/'round04'))
sys.path.insert(0,str(R/'mosaic-next'))
from screen04 import describe,bank,newbank
def attrs(p):
 pid,g=p.split('_')
 return (pid,0 if g=='off' else 1,-1 if g=='off' else int(g[0]),0 if g=='off' else int(g[1])>0,0 if g=='off' else int(g[1]) in (2,4),0 if g=='off' else int(g[1]) in (3,4))
keys=[sorted(set(attrs(p)[i] for p in catalog)) for i in range(6)]
def vec(p):
 f=attrs(p);x=np.array([int(k==v) for k,ks in zip(f,keys) for v in ks],float)
 return np.r_[x,[x[i]*x[j] for i in range(len(x)) for j in range(i+1,len(x))]]
def hd(a,b):return sum(x!=y for x,y in zip(attrs(a),attrs(b)))/6
def screen(p):
 pid,g=p.split('_');x=list(describe(pid))
 if g!='off':
  mode=int(g[1]);x[4]|={'dirty-mask','dram-write-queue-occupancy'};x[5]|={'clean-first','dirty-victim-condition','score-deficit','queue-price'}
  if mode:
   x[1]|={'single-global-intervention-ticket'};x[2]|={'randomized-committed-action','16-global-fill-window','demand-only-return'}
   if mode>=2:x[3]|={'context-action-ewma','bounded-context-preference'};x[4]|={'incoming-type','queue-bin'}
   if mode in (2,4):x[3]|={'future-queue-cost'}
   if mode in (3,4):x[3]|={'victim-demand-return'}
 def nearest(b):return max((sum(len(a&z)/math.sqrt(len(a)*len(z)) for a,z in zip(x,y))/6,n) for n,y in b)
 aa,nn=nearest(bank);bb,qq=nearest(newbank);return aa,nn,bb,qq
def main():
 df=pd.read_csv(D/'training-counters.csv');piv=df.pivot(index='id',columns='app',values='ipc')
 v=piv.div(piv.loc['LRU']);scores=.5*v.mean(axis=1)+.5*v.min(axis=1);scores[v.notna().sum(axis=1)<3]=np.nan
 seeds=[9031,9032,9033];noms=[];out=[];menus=[]
 for seed in seeds:
  rt=900021+seed-9031
  rng=random.Random(seed);order=[rng.sample(catalog,len(catalog)) for _ in range(18)]
  for arm in ['MOSAIC','Control','Nearest','Random']:
   hist=[catalog[0]];y=[float(scores.get(hist[0],np.nan))]
   a,n,b,q=screen(hist[0]);out.append(dict(seed=seed,arm=arm,step=0,id=hist[0],score=y[0],predicted=np.nan,min_distance=np.nan,cosine=a,nearest=n,expanded_cosine=b,expanded_nearest=q))
   for ix,perm in enumerate(order,1):
    menu=[p for p in perm if p not in hist][:5]
    valid=[k for k,p in enumerate(hist) if np.isfinite(y[k])]
    if valid:
     X=np.stack([vec(hist[k]) for k in valid]);Y=np.array([y[k] for k in valid]);mu=Y.mean()
     beta=X.T@np.linalg.solve(X@X.T+np.eye(len(X)),Y-mu)
     if arm=='Nearest':pred=[float(np.average(Y,weights=[1/(.05+hd(p,hist[k]))**2 for k in valid])) for p in menu]
     else:pred=[float(mu+vec(p)@beta) for p in menu]
    else:pred=[1.0]*len(menu)
    ds=[min(hd(p,h) for h in hist) for p in menu]
    k=0 if arm=='Random' else int(np.argmax(np.array(pred)+np.array(ds)*(.1 if arm=='MOSAIC' else 0)))
    p=menu[k];sc=float(scores.get(p,np.nan));hist.append(p);y.append(sc)
    a,n,b,q=screen(p)
    menus.append(dict(seed=seed,arm=arm,step=ix,menu=menu,predicted=pred,distances=ds,chosen=p))
    out.append(dict(seed=seed,arm=arm,step=ix,id=p,score=sc,predicted=pred[k],min_distance=ds[k],cosine=a,nearest=n,expanded_cosine=b,expanded_nearest=q))
   ok=[k for k,v in enumerate(y) if np.isfinite(v)]
   if not ok:continue
   j=max(ok,key=lambda k:y[k]);p=hist[j];noms.append(dict(seed=seed,runtime_seed=rt,arm=arm,id=p,step=j,score=y[j]))
   if arm=='MOSAIC':
    base,g=p.split('_');price=g[0] if g!='off' else '9'
    for label,i in [('NoGate',base+'_off'),('Fixed',base+'_'+price+'0'),('Probe',base+'_'+price+'1'),('Queue',base+'_'+price+'2'),('Demand',base+'_'+price+'3'),('Combined',base+'_'+price+'4'),('MatchedLRU','00000010_'+g)]:
     noms.append(dict(seed=seed,runtime_seed=rt,arm=label,id=i,step=j,score=''))
 for name,rows in [('proposals',out),('selected',noms)]:pd.DataFrame(rows).to_csv(D/(name+'.csv'),index=False)
 (D/'menus.json').write_text(json.dumps(menus,indent=2))
 print(pd.DataFrame(noms).to_string(index=False))
if __name__=='__main__':main()
