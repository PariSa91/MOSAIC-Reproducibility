import glob,re,os,sys,math
rows=[]
for l in sorted(glob.glob('cal/out/*.log')):
    T,n=os.path.basename(l)[:-4].split('_',1)
    m=re.findall(r'^CPU 0 cumulative IPC: ([\d.]+)',open(l).read(),re.M)
    if not m or not os.path.exists(l[:-4]+'.h'): continue
    h=open(l[:-4]+'.h').readline().split(); rows.append((T,n,float(m[-1]),float(h[1])/float(h[2])))
for T in sorted(set(r[0] for r in rows)):
    R=[r for r in rows if r[0]==T]; b=[r for r in R if r[1]=='none']
    if not b: continue
    b=b[0]; xs=[];ys=[]
    for _,n,c,h in R:
        x=100*(h/b[3]-1); y=100*(c/b[2]-1); xs.append(x); ys.append(y); print(f"{T[:10]} {n:8s} champsim {c:.4f} ({y:+6.1f}%)  model {h:.4f} ({x:+6.1f}%)  diff {x-y:+5.1f}")
    n=len(xs)
    if n>3:
        mx,my=sum(xs)/n,sum(ys)/n; r=sum((a-mx)*(b_-my) for a,b_ in zip(xs,ys))/math.sqrt(sum((a-mx)**2 for a in xs)*sum((b_-my)**2 for b_ in ys))
        rk=lambda v:[sorted(v).index(a) for a in v]; rx,ry=rk(xs),rk(ys); mrx=sum(rx)/n
        rho=sum((a-mrx)*(b_-mrx) for a,b_ in zip(rx,ry))/math.sqrt(sum((a-mrx)**2 for a in rx)*sum((b_-mrx)**2 for b_ in ry))
        print(f"{T}: n={n} Pearson r={r:.3f} Spearman rho={rho:.3f} max |diff|={max(abs(a-b_) for a,b_ in zip(xs,ys)):.1f} points")
