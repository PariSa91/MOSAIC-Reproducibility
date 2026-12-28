#!/bin/bash
cd /home/user/workspace/repro/pf; T=450.soplex-247B; mkdir -p cal/var
while read n src fl; do g++ -O2 -std=c++17 -w -I inc $fl "$@" -o /tmp/hv_$n $src harness_pf.cc && /tmp/hv_$n streams/$T.pfs 2000000 6000000 | head -1 > cal/var/$n.h; done < cal/list.txt
python3 - <<'PY'
import re,glob,os,math
cs={}
for l in glob.glob('cal/out/450.soplex-247B_*.log'):
    m=re.findall(r'^CPU 0 cumulative IPC: ([\d.]+)',open(l).read(),re.M); cs[os.path.basename(l)[:-4].split('_',1)[1]]=float(m[-1])
h={n:(lambda x:float(x[1])/float(x[2]))(open(f'cal/var/{n}.h').read().split()) for n in cs}
xs=[100*(h[n]/h['none']-1) for n in cs]; ys=[100*(cs[n]/cs['none']-1) for n in cs]; n=len(xs)
mx,my=sum(xs)/n,sum(ys)/n; r=sum((a-mx)*(b-my) for a,b in zip(xs,ys))/math.sqrt(sum((a-mx)**2 for a in xs)*sum((b-my)**2 for b in ys))
rk=lambda v:[sorted(v).index(a) for a in v]; rx,ry=rk(xs),rk(ys); m=sum(rx)/n
rho=sum((a-m)*(b-m) for a,b in zip(rx,ry))/math.sqrt(sum((a-m)**2 for a in rx)*sum((b-m)**2 for b in ry))
print(f"none {h['none']:.3f} r={r:.3f} rho={rho:.3f} maxdiff={max(abs(a-b) for a,b in zip(xs,ys)):.1f} | "+" ".join(f"{k}:{x:+.0f}/{y:+.0f}" for k,x,y in zip(cs,xs,ys)))
PY
