"""Frozen descriptive screen: only mechanism ID, no trial or scores."""
import functools,math
from screen02 import bank,describe as old_description,A
def describe(p):
    b,s,k,m,h,w,j,c=map(int,p)
    base=p[:2]+('1' if k==5 else p[2])+p[3:7]
    x=list(old_description(base))
    if k==5 and (s or m):x[4]=x[4]|{'pressure'}
    if m and c:
        x[1]=(x[1]-{'group'})|{'pair','multi-alternative'} if m>1 else x[1]|{'pair'}
        x[2]=(x[2]-{'all-reused','pending-mask','return','first-return'})|{'first-return','independent-resolution','pair-censor','common-deadline'}
        x[3]=(x[3]-{'group','shared-budget'})|{'signed-pair','fixed-share'}
        if c==2:x[3]=x[3]|{'deadline-discount'}
    if c==3:
        x[3]=x[3]|{'opponent-table','antisymmetric'}
        x[4]=x[4]|{'key-pair'}
        x[5]=x[5]|{'margin-gate','rerank'}
    return tuple(x)
newbank=list(bank)+[('independent pair ranking comparator',A._blocks('fill-age','pair multi-alternative victim runner-up','first-return independent-resolution pair-censor common-deadline','signed-pair fixed-share','signature pc','rank live score'))]
@functools.lru_cache(None)
def screen(p):
    x=describe(p)
    def nearest(b):
        return max(((sum(len(a&z)/math.sqrt(len(a)*len(z)) for a,z in zip(x,y))/6,n) for n,y in b),key=lambda v:v[0])
    a,n=nearest(bank); b,q=nearest(newbank)
    # No grade 3: multi-pair and deadline variants are engineered recombinations.
    m,c=map(int,(p[3],p[7]))
    grade=0 if not m else 1 if m==1 else 2
    return a,n,b,q,grade
