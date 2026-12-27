import csv,numpy as np,matplotlib;matplotlib.use("Agg");import matplotlib.pyplot as plt
from analyze import rows,M
plt.rcParams.update({"font.family":"DejaVu Sans","font.size":9,"axes.spines.top":False,"axes.spines.right":False,"pdf.fonttype":42})
ST={"replay":("Replay (AlphaEvolve-style)","#111111","-","o"),"topk":("Top-k (FunSearch-style)","#555555","--","s"),"got":("Graph-of-Thought","#8c8c8c",":","^"),"mosaic":("MOSAIC, original objective","#a9a9a9","-.","D"),"mosaic_n3":("MOSAIC, idea-novelty objective","#c8102e","-","o")}
def mat(m,R,k): return np.array([[x[k] for x in sorted([x for x in rows if x["method"]==m and x["rep"]==r],key=lambda x:x["it"])] for r in R],float)
def panel(ax,k,yl,ms=M):
    for m,R in ms:
        n,c,l,mk=ST[m];Y=mat(m,R,k);x=np.arange(1,26)
        ax.fill_between(x,Y.min(0),Y.max(0),color=c,alpha=.13 if m=="mosaic_n3" else .05,lw=0)
        ax.plot(x,Y.mean(0),c=c,ls=l,marker=mk,ms=3,lw=2 if m=="mosaic_n3" else 1.3,label=n)
    ax.set(xlabel="Search iteration",ylabel=yl,xlim=(.5,25.5));ax.grid(axis="y",color="#e6e6e6",lw=.6);ax.set_axisbelow(True)
f,a=plt.subplots(1,3,figsize=(11,3.5))
panel(a[0],"overlap_canon","Idea overlap with nearest of\nLRU, SHiP++, Hawkeye");a[0].set_ylim(0,1.02)
panel(a[1],"overlap_nearest","Idea overlap with nearest\npublished policy");a[1].set_ylim(0,1.02)
panel(a[2],"novelty","Reviewer novelty score (1-5)");a[2].set_ylim(1,3.6)
for x,t in zip(a,"abc"):x.set_title(f"({t})",loc="left",fontsize=10,fontweight="bold")
h,l=a[0].get_legend_handles_labels();f.legend(h,l,ncol=5,loc="upper center",frameon=False,fontsize=8.3,columnspacing=1.3)
f.tight_layout(rect=(0,0,1,.93));f.savefig("out/figure2_measured.pdf");f.savefig("out/figure2_measured.png",dpi=220)
P=list(csv.DictReader(open("../att/fig2_plotted_values.csv")));print(P[0])
f,a=plt.subplots(1,2,figsize=(9,4.2),sharey=True)
K=list(P[0]);xk=K[0]
for k in K[1:]:
    lk=k.lower();m="replay" if "alpha" in lk else "topk" if "fun" in lk else "got" if ("got" in lk or "graph" in lk) else "mosaic_n3"
    n,c,l,mk=ST[m];a[0].plot([float(p[xk]) for p in P],[float(p[k]) for p in P],c=c,ls=l,lw=2 if m=="mosaic_n3" else 1.3,label={"mosaic_n3":"MOSAIC"}.get(m,n))
a[0].set(title="Draft v2 Figure 2 (formula curves)",xlabel="Search iteration",ylabel="Similarity to nearest of\nLRU, SHiP++, Hawkeye",ylim=(0,1.02),xlim=(.5,50));a[0].grid(axis="y",color="#e6e6e6",lw=.6)
panel(a[1],"overlap_canon","");a[1].set_title("Measured: idea overlap (3 runs per method)");a[1].set_xlabel("Search iteration");h,l=a[1].get_legend_handles_labels();f.legend(h,l,ncol=3,loc="upper center",frameon=False,fontsize=8.5)
f.tight_layout(rect=(0,0,1,.88));f.savefig("out/figure2_draft_vs_measured.png",dpi=200)
