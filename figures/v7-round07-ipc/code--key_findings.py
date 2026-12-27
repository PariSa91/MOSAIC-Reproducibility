from pathlib import Path
import numpy as np,pandas as pd,matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
D=Path(__file__).parent
p=pd.read_csv(D/'paired.csv')
allnew=p[(p.arm=='MOSAIC')&p.window.isin(['NewLater','NewCanneal','CPU17'])]
gm=lambda x:100*(np.exp(np.log(x).mean())-1)
r={k:gm(allnew['ratio_'+k]) for k in ['LRU','shippp','hawkeye','Control','R6winner','NoGate','NoAdaptive','MatchedLRU']}
s=pd.read_csv(D/'summary.csv').set_index(['window','arm'])
text=f"""\n## Key finding: new-local held-out performance is from the inherited parent, not novelty scoring
Across all seven additional local windows (21 seed-app choices), descriptive equal-weight geometric mean MOSAIC uplift was {r['LRU']:+.3f}% over LRU, {r['shippp']:+.3f}% over SHiP++, {r['hawkeye']:+.3f}% over Hawkeye, {r['Control']:+.3f}% over identical performance-only, {r['R6winner']:+.3f}% over Round06, {r['NoGate']:+.3f}% over ungated inherited parent. This combines distinct new-local windows only and does not imply an untouched suite: the canneal phase lies within prior Perplexity evaluation interval; CPU17 is new to archived local experiments, with mcf a revised version of the development benchmark. Across CPU17, the inherited ungated parent itself achieves {s.loc[('CPU17','NoGate'),'ratio_LRU_pct']:+.3f}% vs LRU, exceeding the selected R7's {s.loc[('CPU17','MOSAIC'),'ratio_LRU_pct']:+.3f}%; R7 is {s.loc[('CPU17','MOSAIC'),'ratio_NoGate_pct']:+.3f}% against that parent and {s.loc[('CPU17','MOSAIC'),'ratio_NoAdaptive_pct']:+.3f}% compared with fixed price. Thus the 6.46% result cannot be credited to the new delayed mechanism or novelty guidance. mcf_s has 46,768 load hits for selected R7 vs zero LRU, but ungated inherited parent has 53,176, SHiP++ 56,173 and Hawkeye 64,504; despite more hits than LRU, the IPC advantage cannot be explained by hit count alone. Full counters retained. CPU17 is an encouraging held-out performance observation and a strong new baseline, not success on the novelty milestone. Prior art analysis supports at most incremental/recombination novelty. No independent human panel, no claim of SOTA on other configs.
"""
with open(D/'RESULTS.md','a') as f:f.write(text)
q=pd.read_csv(D/'by-workload.csv')
labels={'MOSAIC':'MOSAIC R7','Control':'Performance-only','NoGate':'Ungated parent','NoAdaptive':'Fixed price','R6winner':'Round06','shippp':'SHiP++','hawkeye':'Hawkeye'}
x=q[q.window=='CPU17'].pivot(index='app',columns='arm',values='ratio_LRU_pct').reindex(columns=list(labels))
x.loc['Geometric mean']=[s.loc[('CPU17',a),'ratio_LRU_pct'] for a in labels]
x=x.rename(columns=labels)
fig,axs=plt.subplots(2,2,figsize=(10,7.5),sharex=False)
colors=['#234d73','#ab3333','#447747','#869b9f','#a18563','#b0b0b0','#858585']
for ax,(k,v) in zip(axs.flat,x.iterrows()):
 bars=ax.barh(range(len(v)),v,color=colors)
 ax.set_yticks(range(len(v)),labels=v.index);ax.invert_yaxis()
 ax.axvline(0,lw=.7,color='black');ax.set_xlim(min(0,v.min())-.025,max(.2,v.max())*1.2);ax.set_title(k)
 ax.set_xlabel('IPC uplift vs LRU (%)');ax.grid(axis='x',alpha=.2)
 for bar,value in zip(bars,v):ax.annotate(f'{value:+.2f}',(value,bar.get_y()+bar.get_height()/2),xytext=(4,0),textcoords='offset points',ha='left',va='center',fontsize=7)
fig.suptitle('New-to-local CPU2017 windows: shared inherited parent drives the gain',fontsize=11);fig.tight_layout();fig.savefig(D/'cpu17-comparison.pdf');fig.savefig(D/'cpu17-comparison.png',dpi=180)
pd.DataFrame([r]).to_csv(D/'all-new-local-geomean.csv',index=False)
