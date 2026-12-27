"""Plot geometric-mean IPC comparisons from the checked full-simulation summary."""
from pathlib import Path
import csv
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D
p=Path(__file__).resolve().parent
with (p/'data.csv').open() as f:
 d={(r['panel'],r['configuration']):r for r in csv.DictReader(f)}
refs=['vs_LRU_pct','vs_SHiPpp_pct','vs_Hawkeye_pct','vs_control_pct','vs_no_opponent_pct']
labels=['LRU','SHiP++','Hawkeye','Performance-only','No opponent']
fig,ax=plt.subplots(1,2,figsize=(7.2,2.8),gridspec_kw=dict(wspace=.68))
for a,panel,title in zip(ax,['W2','Athena'],['(a) SPEC (five workloads)','(b) Athena (three workloads)']):
 for i,n in enumerate(refs):
  a.plot(float(d[panel,'primary'][n]),i-.12,'o',color='black',ms=4)
  a.plot(float(d[panel,'exploratory streaming fallback'][n]),i+.12,'o',mfc='white',mec='black',ms=4)
 a.set_yticks(range(len(refs)),labels);a.invert_yaxis();a.set_xlim(-4.2,4.2);a.axvline(0,color='gray',lw=.7);a.grid(axis='x',alpha=.2);a.set_title(title,fontsize=10);a.set_xlabel('Geometric-mean IPC change (%)',fontsize=9);a.spines[['top','right']].set_visible(False);a.tick_params(labelsize=8)
fig.legend(handles=[Line2D([0],[0],marker='o',color='black',ls='',label='MOSAIC V5'),Line2D([0],[0],marker='o',mfc='white',mec='black',ls='',label='MOSAIC V6 (exploratory)')],loc='lower center',ncol=2,fontsize=8,frameon=False)
fig.subplots_adjust(left=.19,right=.97,bottom=.23,top=.86);fig.savefig(p/'figure.pdf',bbox_inches='tight')
