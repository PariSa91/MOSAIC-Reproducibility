"""Screen reads only the encoded mechanism. No reward, run identity or fitness."""
import sys,math,functools,itertools
sys.path.insert(0,'../mosaic-next')
import assess as A, assess_extra as E
bank=list(A._REFERENCE+E._ADDITIONAL)
# Round 01 supplied modes as direct comparators. Deduplicate exact block sets.
known={}
for t,b,s,k,m,w in itertools.product(range(4),range(3),range(3),range(5),range(6),(0,2)):
 if (t==3 and not b) or (not s and (m>=4 or (not m and k))) or (w and (not s or m in [0,5])):continue
 known.setdefault(E._description(t,b,s,k,m,w),'R1 overlay%d mode%d'%(t,m))
bank+=list((n,x)for x,n in known.items())
bank.append(('generic group preference',A._blocks('fill-age','victim runner-up group','first-return expiry','group preference','signature pc','rank live score')))
def describe(pid):
 b,s,k,m,h,w,j=map(int,pid)
 if not m:return A._mechanism(b,s,k,m,w)
 x=list(A._mechanism(b,s,k,3,w));x[2]=(x[2]-{'dual-tags'})|{'ghost-tag','censor'}
 if m>1:
  x[1]=(x[1]-{'pair'})|{'group'}
  x[2]=(x[2]-{'first-return'})|{'return','all-reused','pending-mask'}
  x[3]=(x[3]-{'signed-pair'})|{'group','shared-budget'}
  x[4]=x[4]|{'distinct-keys'}
 return tuple(x)
@functools.lru_cache(None)
def screen(pid,old=False):
 if old:
  t,b,s,k,m,h,w,j=map(int,pid);x=E._description(t,b,s,k,m,w)
  grade=E.assess_extra_expanded(pid)['grade']
 else:
  x=describe(pid);grade=[0,1,2,2][int(pid[3])]
 def score(y):return sum(len(a&z)/math.sqrt(len(a)*len(z)) for a,z in zip(x,y))/6
 sim,name=max(((score(y),n)for n,y in bank),key=lambda q:q[0])
 return sim,name,grade
