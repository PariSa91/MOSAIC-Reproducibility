from pathlib import Path
import zipfile,io
import numpy as np
import pandas as pd
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D
root=Path(__file__).parent
data=pd.read_csv(root/'MOSAIC-Trend-Study/follow/means.csv')
nom=pd.read_csv(root/'MOSAIC-Trend-Study/core/results/native512.csv')
d=data[data.window=='D'].set_index(['method','fold'])
order=['V2+','GoT','Replay','Top-k']
base={'V2+':'mosaic_n3','GoT':'got','Replay':'replay','Top-k':'topk'}
labels={'V2+':'MOSAIC','GoT':'GoT','Replay':'AlphaEvolve-style','Top-k':'FunSearch-style','LRU':'LRU'}
navy='#175176';gray='#5e6569';dark='#1e262e';light='#dce3e7'
colors=lambda k:navy if k=='V2+' else gray
plt.rcParams.update({'font.family':'DejaVu Sans','font.size':11,'axes.labelcolor':dark,'xtick.color':dark,'ytick.color':dark,'axes.edgecolor':'#788086','axes.spines.top':False,'axes.spines.right':False,'axes.grid':False,'figure.dpi':160})
def decorate(ax,lo,hi,xt,ylabels=False):
    ax.set_xlim(lo,hi);ax.set_xticks(xt);ax.tick_params(axis='x',length=4,color='#a2aeb4');ax.tick_params(axis='y',length=0)
    ax.set_axisbelow(True);ax.grid(axis='x',color=light,lw=.65)
    for lab in ax.get_yticklabels():
        if lab.get_text()=='MOSAIC':lab.set_color(navy);lab.set_fontweight('bold')
def endpoints(k):
    a=d.loc[(k,'Mean')];return a.anchor_hr,a.target_hr
def style_label(ax,text,x=.0):
    ax.set_title(text,loc='left',size=11.5,weight='semibold',pad=13,color=dark)
def save(f,name):
    f.savefig(root/(name+'.png'),dpi=240,bbox_inches='tight',pad_inches=.14,facecolor='white')
    plt.close(f)
fig,axes=plt.subplots(1,2,figsize=(10.7,4.45),gridspec_kw={'width_ratios':[1.0,1.3],'wspace':.2})
fig.subplots_adjust(left=.178,right=.96,bottom=.31,top=.78)
ax,ax2=axes
for i,k in enumerate(order):
    seed=nom[nom.method==base[k]].groupby('seed').panel_nearest.mean()
    assert len(seed)==3
    a=seed.mean(); c=colors(k)
    ax.hlines(i,seed.min(),seed.max(),color=c,lw=1.2)
    ax.scatter(seed.values,[i]*3,marker='|',s=75,color=c,zorder=3)
    ax.scatter(a,i,s=65,color=c,edgecolors='white',linewidths=.8,zorder=4)
    ax.annotate(f'{a:.3f}',(a,i),xytext=(0,10),textcoords='offset points',ha='center',color=c,fontsize=9)
ax.set_yticks(range(4),[labels[k] for k in order]);ax.set_ylim(3.55,-.6)
decorate(ax,0,1.06,[0,.25,.5,.75,1]);ax.set_xlabel('Reviewer-assessed overlap with prior ideas')
style_label(ax,'(a) Idea overlap of selected base policies')
for i,k in enumerate(order):
    a,b=endpoints(k);c=colors(k)
    ax2.plot([a,b],[i,i],lw=1.7 if i==0 else 1.1,color=c,alpha=.8,zorder=2)
    ax2.scatter(a,i,s=59,color=c,edgecolor='white',lw=.7,zorder=3)
    ax2.scatter(b,i,s=60,facecolor='white',edgecolor=c,lw=1.6,zorder=4)
    ax2.annotate(f'{b:.1f}%',(b,i),xytext=(5,0),textcoords='offset points',va='center',color=c,fontsize=9)
    ax2.text((a+b)/2,i-.23,f'+{b-a:.1f}',ha='center',color=c,fontsize=9)
lru=endpoints('LRU')[1]
ax2.axvline(lru,color='#8f999d',ls='--',lw=1)
ax2.text(lru,-.5,'LRU test mean',ha='center',fontsize=8,color='#626d73')
ax2.set_ylim(3.55,-.6);ax2.set_yticks(range(4),['']*4)
decorate(ax2,8,64,[10,20,30,40,50,60]);ax2.set_xlabel('Total LLC hit rate (%)')
style_label(ax2,'(b) Anchor vs. held-out workload mean')
fig.suptitle('Figure 1  |  MOSAIC transfer results (window D)',x=.178,y=.96,ha='left',fontweight='bold',size=15,color=dark)
fig.legend(handles=[Line2D([],[],marker='o',ls='',color=gray,label='omnetpp anchor'),Line2D([],[],marker='o',ls='',markerfacecolor='white',markeredgecolor=gray,label='Four-target mean')],loc='lower right',bbox_to_anchor=(.96,.12),frameon=False,ncol=2,fontsize=9)
fig.text(.178,.05,'Overlap is for archived base programs before adding the reuse-aware eviction rule. Bars span three seed means.\nRates use frozen nominations and full ChampSim runs. Values above connectors are target minus anchor (percentage points).',fontsize=8.6,color='#526068',linespacing=1.5)
save(fig,'MOSAIC-Figure-1-D')
fig,ax=plt.subplots(figsize=(10.7,4.75));fig.subplots_adjust(left=.177,right=.86,top=.76,bottom=.24)
methods=order+['LRU'];workloads=['bzip2','hmmer','soplex','gobmk'];marks=['o','s','D','^']
for i,k in enumerate(methods):
    a,b=endpoints(k);c=colors(k);xs=[d.loc[(k,w)].target_hr for w in workloads]
    ax.hlines(i,min([a]+xs),max([a]+xs),lw=1.3 if i else 2.0,color=c,alpha=.75)
    ax.vlines(a,i-.15,i,color=c,lw=.9,alpha=.8)
    ax.scatter(a,i-.15,s=85,color=c,edgecolor='white',linewidth=.8,zorder=4)
    for w,x,m in zip(workloads,xs,marks):
        ax.scatter(x,i,marker=m,s=63,facecolors='white',edgecolors=c,lw=1.5,zorder=5)
    ax.text(1.015,i,f'+{b-a:.2f}',transform=ax.get_yaxis_transform(),va='center',color=c,weight='semibold' if i==0 else 'normal',fontsize=10)
ax.axvline(lru,color='#a3a9ac',lw=1,ls='--',zorder=1)
ax.text(lru,-.52,'LRU test mean',ha='center',color='#626d73',fontsize=8)
ax.set_yticks(range(5),[labels[k] for k in methods]); ax.set_ylim(4.5,-.65)
decorate(ax,9,76,[10,20,30,40,50,60,70]);ax.set_xlabel('Total LLC hit rate (%)',labelpad=8)
ax.text(1.015,1.045,'Δ (pp)',transform=ax.transAxes,ha='left',fontsize=9,weight='semibold',color=dark)
fig.suptitle('Figure 4  |  Measured hit rates across four held-out workloads',x=.177,y=.96,ha='left',fontweight='bold',size=15,color=dark)
handles=[Line2D([],[],marker='o',color=gray,ls='',label='omnetpp anchor')]+[Line2D([],[],marker=m,markerfacecolor='white',markeredgecolor=gray,ls='',label=w)for w,m in zip(workloads,marks)]
fig.legend(handles=handles,loc='upper left',bbox_to_anchor=(.17,.90),frameon=False,ncol=5,fontsize=9.5,handletextpad=.3,columnspacing=1.5)
fig.text(.177,.065,'Window D  •  512 KiB LLC  •  Three frozen search nominations per fold (one policy for LRU).\nThe solid point is the mean anchor rate (offset vertically for clarity). Δ is mean target minus paired anchor.',fontsize=9,color='#526068',linespacing=1.5)
save(fig,'MOSAIC-Figure-4-D')
