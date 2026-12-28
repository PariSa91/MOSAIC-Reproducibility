"""Canonical programs, provenance, and search-only coverage features."""
from functools import lru_cache
from itertools import product
BASE='age rank rankFreq'.split()
USE='fill touch live drift'.split()
MIX='one mean veto fallback reuse'.split()
KEY='PC page PCpage path pressure'.split()
LABEL='hit early return duel'.split()
EST='count EMA trend'.split()
SOURCE='100000'
MODS=[''.join(map(str,q))for q in product(range(5),range(4),range(3))]
def norm(p):
    if len(p)not in (6,9)or not p.isdigit():return None
    b,r,m=map(int,p[:3])
    if b>2 or r>3 or m>4 or (m==4 and r==0)or (m==0)!=(len(p)==6):return None
    if any(p[k:k+3]not in MODS for k in range(3,len(p),3)):return None
    if m and p[3:6]==p[6:]:return None
    if m in [1,2] and p[3:6]>p[6:]:return p[:3]+p[6:]+p[3:6]
    return p
def desc(p):
    b,r,m=map(int,p[:3]);nodes=[]
    for i in range(3,len(p),3):
        k,t,e=map(int,p[i:i+3]);nodes.append(KEY[k]+'-'+LABEL[t]+'-'+EST[e])
    return BASE[b]+' '+USE[r]+' '+(MIX[m]+' ' if m else '')+' '.join(nodes)
@lru_cache(None)
def features(p):
    b,r,m=p[:3];out={'base'+b,'time'+r,'mix'+m,'act'+b+r}
    nodes=[p[k:k+3] for k in range(3,len(p),3)]
    for j,(k,t,e) in enumerate(nodes):
        role=str(j)if m in '34'else ''
        out.update({'key'+k,'lab'+t,'est'+e,'key-label'+k+t,'label-fit'+t+e,
          'label-action'+t+r,'fit-action'+e+r,'role'+m+role+t})
    if m!='0':
        q=[z[1]for z in nodes];q=sorted(q)if m in '12'else q
        out.add('merge'+m+''.join(q))
    return frozenset(out)
# Simplified anchor mechanisms in the same language, not replicas of entire published policies.
ANCHORS=['000000','100000','100100','110010','200000','120000','100020','100030']
def distance(x,y):
    a=features(x);b=features(y);return 1-len(a&b)/len(a|b)
def root(rng):
    while True:
        n=rng.choice([1,2]);q=str(rng.randrange(3))+str(rng.randrange(4))+('0'if n==1 else str(rng.randrange(1,5)))+''.join(rng.sample(MODS,n))
        if norm(q):return norm(q)
def edit(p,rng):
    z=rng.randrange(8)
    if z==0:
        if len(p)==6:return norm(p[:2]+str(rng.randrange(1,5))+p[3:]+rng.choice(MODS))
        else:return p[:2]+'0'+rng.choice([p[3:6],p[6:]])
    if z==1:
        j=rng.choice(range(3,len(p),3));return norm(p[:j]+rng.choice(MODS)+p[j+3:])
    q=list(p)
    for j in rng.sample(range(len(q)),1 if z<6 else 2):
        a=''.join(str(i)for i in range([3,4,5,5,4,3,5,4,3][j])if str(i)!=p[j]and (j!=2 or (len(q)==9 and i)))
        if a:q[j]=rng.choice(a)
    return norm(''.join(q))
def inherits(p,a,b):
    # Each parent must contribute at least one distinguishing choice. Learner roles are compared by slot.
    return all(any(j<len(parent) and v==parent[j] and (j>=len(other)or v!=other[j]) for j,v in enumerate(p))for parent,other in [(a,b),(b,a)])
def cross(a,b,rng):
    if rng.randrange(2):a,b=b,a
    if rng.randrange(2):p=a[:2]+str(rng.randrange(1,5))+rng.choice([a[i:i+3]for i in range(3,len(a),3)])+rng.choice([b[i:i+3]for i in range(3,len(b),3)])
    else:p=''.join(rng.choice([v,b[j]])if j<len(b)else v for j,v in enumerate(a))
    p=norm(p)
    if p and rng.randrange(2):p=edit(p,rng)
    return p if p and inherits(p,a,b)else None
