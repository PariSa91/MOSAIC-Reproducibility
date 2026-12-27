import sys,statistics as st,re,json,collections
sys.path.insert(0,'held'); from load import *
cfg=sys.argv[1]
T=merged(HELDFILES if NS else [f'{cfg}_base',f'v3_{cfg}',f'v4_{cfg}'])
G=collections.defaultdict(list)
for s,d in T.items():
    m=re.search(r'runs/(\w+?)_r(\d)_'+cfg+r'/code/(\d+_\d+)(_g)?\.cc',s)
    if not m or any(w not in d for w in HELD): continue
    key=m.group(1)+(' guarded' if m.group(4) else ' raw') if m.group(1) in('v3_n3','v4_h') else m.group(1)
    g=[d[w][0]-LRU[w][0] for w in HELD]; gd=[d[w][1]-LRU[w][1] for w in HELD]
    G[key].append((min(g),st.mean(g),st.mean(gd)))
out={}
for k,L in sorted(G.items()):
    n=len(L); out[k]=dict(n=n,lose5=sum(x[0]<-5 for x in L)/n,near=sum(x[0]>-.5 and max(0,0)==0 and abs(x[1])<=.5 and x[0]>-.5 for x in L)/n,medworst=st.median(x[0] for x in L),medmean=st.median(x[1] for x in L),meddemand=st.median(x[2] for x in L))
    print('%-16s n=%3d lose>5: %3.0f%%  median worst %6.2f  median mean %5.2f  median demand mean %5.2f'%(k,n,100*out[k]['lose5'],out[k]['medworst'],out[k]['medmean'],out[k]['meddemand']))
json.dump(out,open(f'out2/allprop_{cfg}{SUF}.json','w'),indent=1)
