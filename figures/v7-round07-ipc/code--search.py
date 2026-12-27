from run import *
import numpy as np,pandas as pd,random,math
sys.path.insert(0,str(R/'round04'))
from screen04 import describe,bank,newbank
def attrs(p):
 pid,g=p.split('_'); a,t,h,s=map(int,g);ad=a in (5,6,8)
 return (pid,'none' if a==0 else 'stream' if a==1 else 'clean' if a==2 else 'price',
 'none' if a==0 else 'probation' if a>=7 else 'newest' if a in (1,3,5) else 'best',
 int(ad),t if a>=3 else -1,h if ad else -1,s if ad else -1)
keys=[sorted(set(attrs(p)[i] for p in catalog)) for i in range(7)]
def vec(p):
 f=attrs(p);x=np.array([int(k==v) for k,ks in zip(f,keys) for v in ks],float)
 return np.r_[x,[x[i]*x[j] for i in range(len(x)) for j in range(i+1,len(x))]]
def hd(a,b):return sum(x!=y for x,y in zip(attrs(a),attrs(b)))/7
def screen(p):
 pid,g=p.split('_'); a,t,h,s=map(int,g);x=list(describe(pid))
 if a:
  x[4]|={'dirty-mask'};x[5]|={'clean-first','dirty-victim-condition'}
 if a==1:x[0]|={'stream-streak'};x[5]|={'stream-gate','most-recent-insertion'}
 if a>=3:
  x[4]|={'dram-write-queue-occupancy'};x[5]|={'score-deficit','queue-price'}
  if a in (3,5,7,8):x[5]|={'most-recent-insertion'}
 if a>=7:x[0]|={'demand-probation'};x[5]|={'unreused-clean-filter'}
 if a in (5,6,8):
  x[1]|={'one-pair-context-ticket'};x[2]|={'demand-only-first-return','commit-only'}
  if h==0:x[2]|={'next-fill-censor'}
  else:
   x[1]|={'bounded-overlapping-pair-tickets'}
   x[2]|={'delayed-fill-expiry','retained-generation-censor'}
   if s:x[2]|={'sampled-commit'}
  x[3]|={'bounded-context-preference','pressure-discount'};x[4]|={'incoming-type','queue-bin'}
 def nearest(b):return max((sum(len(a&z)/math.sqrt(len(a)*len(z)) for a,z in zip(x,y))/6,n) for n,y in b)
 aa,nn=nearest(bank);bb,qq=nearest(newbank)
 return aa,nn,bb,qq
def main():
 df=pd.read_csv(D/'training-counters.csv');piv=df.pivot(index='id',columns='app',values='ipc')
 v=piv.div(piv.loc['LRU']);scores=.5*v.mean(axis=1)+.5*v.min(axis=1);scores[v.notna().sum(axis=1)<3]=np.nan
 seeds=[8021,8022,8023];noms=[];out=[];menus=[]
 for seed in seeds:
  rng=random.Random(seed);order=[rng.sample(catalog,len(catalog)) for _ in range(20)]
  for arm in ['MOSAIC','Control','Nearest','Random']:
   hist=[catalog[0]];y=[float(scores.get(hist[0],np.nan))]
   a,n,b,q=screen(hist[0])
   out.append(dict(seed=seed,arm=arm,step=0,id=hist[0],score=y[0],predicted=np.nan,min_distance=np.nan,cosine=a,nearest=n,expanded_cosine=b,expanded_nearest=q))
   for ix,perm in enumerate(order,1):
    menu=[p for p in perm if p not in hist][:5]
    valid=[k for k,p in enumerate(hist) if np.isfinite(y[k])]
    if valid:
     X=np.stack([vec(hist[k]) for k in valid]);Y=np.array([y[k] for k in valid]);mu=Y.mean()
     beta=X.T@np.linalg.solve(X@X.T+np.eye(len(X)),Y-mu)
     if arm=='Nearest':
      pred=[float(np.average(Y,weights=[1/(.05+hd(p,hist[k]))**2 for k in valid])) for p in menu]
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
   j=max(ok,key=lambda k:y[k]);p=hist[j];noms.append(dict(seed=seed,arm=arm,id=p,step=j,score=y[j]))
   if arm=='MOSAIC':
    base,g=p.split('_');a,t,h,s=map(int,g)
    twin={5:'3100',6:'4100',8:'7100'}.get(a,g)
    for label,i in [('NoGate',base+'_0000'),('CleanFirst',base+'_2000'),('StreamGate',base+'_1000'),
     ('NoAdaptive',base+'_'+twin),('MatchedLRU','00000010_'+g),
     ('ShortTwin',base+'_'+g[:2]+'00' if a in (5,6,8) else p)]:
      noms.append(dict(seed=seed,arm=label,id=i,step=j,score=''))
 for name,rows in [('proposals',out),('selected',noms)]:pd.DataFrame(rows).to_csv(D/(name+'.csv'),index=False)
 (D/'menus.json').write_text(json.dumps(menus,indent=2))
 print(pd.DataFrame(noms).to_string(index=False))
if __name__=='__main__':main()
