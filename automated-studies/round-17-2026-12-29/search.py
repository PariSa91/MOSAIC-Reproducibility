from run import *
import math,random
import numpy as np,pandas as pd
sys.path.insert(0,str(R/'round04'))
sys.path.insert(0,str(R/'mosaic-next'))
from screen04 import describe,bank,newbank
def attrs(p):
 pid,g=p.split('_',1)
 mode,weight,evidence,margin,required,final,paired,probe,update,horizon,late,lateHorizon=configs[g]
 return (pid,mode,weight,paired,update,horizon if paired else 0,late,lateHorizon)
keys=[sorted(set(attrs(p)[i] for p in catalog)) for i in range(8)]
def vec(p):
 f=attrs(p);x=np.array([int(k==v) for k,ks in zip(f,keys) for v in ks],float)
 return np.r_[x,[x[i]*x[j] for i in range(len(x)) for j in range(i+1,len(x))]]
def hd(a,b):return sum(x!=y for x,y in zip(attrs(a),attrs(b)))/8
def screen(p):
 pid,g=p.split('_',1);x=list(describe(pid))
 mode,weight,evidence,margin,required,final,paired,probe,update,horizon,late,lateHorizon=configs[g]
 x[4]|={'dirty-mask','dram-write-queue-occupancy'}
 x[5]|={'clean-first','dirty-victim-condition','score-deficit','queue-price'}
 if mode:
  x[1]|={'resident-interval-hit-bit','resident-interval-ewma-table'}
  x[2]|={'sampled-set-fill-exposure','demand-hit-interval-outcome'}
  x[3]|={'bounded-binary-ewma'}
  x[5]|={'predicted-resident-hit-score'}
  if mode==3:x[4]|={'signature-conditioned-resident-event'}
  if mode in (2,3):x[4]|={'fill-age-conditioned-resident-event'}
  if evidence:
   x[1]|={'saturating-exposure-count','saturating-positive-count'}
   x[5]|={'minimum-exposure-gate','minimum-positive-outcome-gate'}
  if evidence==2:x[5]|={'pooled-age-residual'}
 if margin:x[5]|={'victim-change-gap','no-feedback-score-restoration'}
 if required:x[5]|={'incumbent-positive-evidence'}
 if final:x[5]|={'final-victim-shadow-gap','no-feedback-score-restoration'}
 if paired:
  x[1]|={'final-victim-disagreement-ticket','signed-admission-history'}
  x[2]|={'first-demand-outcome','retained-generation-validation',f'{horizon}-fill-censor'}
  x[3]|={'bounded-signed-counter'}
  x[5]|={'final-victim-veto','deterministic-exploration','no-feedback-score-restoration'}
  if paired>1:x[4]|={'writeback-occupancy','victim-gap-bucket'}
  if paired==3:x[4]|={'retained-signature'}
 if late:
  x[1]|={'post-censor-ghost-tag'}
  x[2]|={'post-censor-demand-return',f'{lateHorizon}-ghost-fills'}
  if late==2:x[3]|={'negative-late-return-charge'}
 def nearest(b):return max((sum(len(a&z)/math.sqrt(len(a)*len(z)) for a,z in zip(x,y))/6,n) for n,y in b)
 aa,nn=nearest(bank);bb,qq=nearest(newbank);return aa,nn,bb,qq
def main():
 df=pd.read_csv(D/'training-counters.csv');piv=df.pivot(index='id',columns=['app','runtime_seed'],values='ipc')
 v=piv.div(piv.loc['LRU']);scores=.5*v.mean(axis=1)+.5*v.min(axis=1);scores[v.notna().sum(axis=1)<6]=np.nan
 seeds=[1701,1702,1703];noms=[];out=[];menus=[]
 for seed in seeds:
  rt=170021+seed-1701
  rng=random.Random(seed);order=[rng.sample(catalog,len(catalog)) for _ in range(8)]
  for arm in ['MOSAIC','Control','Nearest','Random']:
   hist=[parents[0]+"_off"];y=[float(scores.get(hist[0],np.nan))]
   a,n,b,q=screen(hist[0]);out.append(dict(seed=seed,arm=arm,step=0,id=hist[0],score=y[0],predicted=np.nan,min_distance=np.nan,cosine=a,nearest=n,expanded_cosine=b,expanded_nearest=q))
   for ix,perm in enumerate(order,1):
    menu=[p for p in perm if p not in hist][:4]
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
    base,g=p.split('_',1)
    for code in [*configs,*ablation]:
     noms.append(dict(seed=seed,runtime_seed=rt,arm=code,id=base+'_'+code,step=j,score=''))
 for name,rows in [('proposals',out),('selected',noms)]:pd.DataFrame(rows).to_csv(D/(name+'.csv'),index=False)
 (D/'menus.json').write_text(json.dumps(menus,indent=2))
 print(pd.DataFrame(noms).to_string(index=False))
if __name__=='__main__':main()
