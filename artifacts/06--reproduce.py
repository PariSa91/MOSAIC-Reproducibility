"""Plot the two measured summaries; no synthetic observations."""
from pathlib import Path
import csv
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D
p=Path(__file__).resolve().parent
with (p/'overlap.csv').open() as f:
 o={(r['search'],r['method']):float(r['mean_overlap']) for r in csv.DictReader(f)}
with (p/'data.csv').open() as f:
 d={(r['search'],r['method']):int(r['losing_gt_5pp'])/int(r['scored'])*100 for r in csv.DictReader(f)}
names1=['MOSAIC','MOSAIC hybrid','GoT','AlphaEvolve-style','FunSearch-style']
names2=['MOSAIC V3 guarded','MOSAIC hybrid guarded','MOSAIC V3 raw','MOSAIC hybrid raw','GoT','Replay','Top-k']
labels1=['MOSAIC V3','MOSAIC V4','GoT','Replay','Top-k']; labels2=['V3 + guard','V4 + guard','V3, no guard','V4, no guard','GoT','Replay','Top-k']
fig,ax=plt.subplots(1,2,figsize=(7.2,2.9),gridspec_kw=dict(wspace=.67))
for a,names,labels,data,xlim,title,xlab in [(ax[0],names1,labels1,o,(0,1),'(a) Reviewer-assessed idea overlap','Mean overlap (lower is better)'),(ax[1],names2,labels2,d,(0,100),'(b) Large losses on non-SPEC replay','Proposals with loss >5 pp (%)')]:
 for i,n in enumerate(names):
  a.plot(data['soplex',n],i-.12,'o',color='black',ms=4,clip_on=False)
  a.plot(data['soplex+omnetpp',n],i+.12,'o',mfc='white',mec='black',ms=4,clip_on=False)
 a.set_yticks(range(len(names)),labels);a.invert_yaxis();a.set_xlim(*xlim);a.set_title(title,fontsize=10);a.set_xlabel(xlab,fontsize=9);a.grid(axis='x',alpha=.2);a.spines[['top','right']].set_visible(False);a.tick_params(labelsize=8)
fig.legend(handles=[Line2D([0],[0],marker='o',color='black',ls='',label='soplex only'),Line2D([0],[0],marker='o',mfc='white',mec='black',ls='',label='soplex + omnetpp')],loc='lower center',ncol=2,fontsize=8,frameon=False)
fig.subplots_adjust(left=.19,right=.97,bottom=.23,top=.86);fig.savefig(p/'figure.pdf',bbox_inches='tight')
