from pathlib import Path
import csv,json,statistics as st,math
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.ticker import NullLocator
from matplotlib.lines import Line2D
D=Path(__file__).resolve().parent
cfg=json.loads((D/"config.json").read_text())
n=cfg["accesses"]; lru=100*cfg['lru']['hits']/n
rows=list(csv.DictReader((D/"profiles.csv").open()))
label=lambda k:'MOSAIC V1' if k=='MOSAIC' else k
arms=list(dict.fromkeys(r["arm"] for r in rows))
seeds=cfg['seeds']
xs=list(range(1,276))
tracks={k:[[100*int(r[f"seed_{s}_hits"])/n for r in rows if r["arm"]==k]for s in seeds]for k in arms}
means={k:list(map(st.mean,zip(*tracks[k])))for k in arms}
colors=['#695C4B','#62778A','#235A97','#933B70','#238541','#C24B1F','#006C76']
styles=[(0,(1,1.2)),(0,(3,1.5)),(0,(6,1.2)),'-',(0,(4,1,1,1)),(0,(2,1)),'-']
ink='#1D2B33';grid='#DEE3E6'
plt.rcParams.update({'pdf.fonttype':42,'font.family':'Liberation Serif','font.size':8.25,'xtick.labelsize':7.4,
                     'ytick.labelsize':7.6,'text.color':ink,'axes.labelcolor':ink,'xtick.color':ink,'ytick.color':ink,
                     'axes.spines.top':False,'axes.spines.right':False,'axes.edgecolor':'#AAB6BC','axes.linewidth':.5})
def axes(ax):
    ax.set_axisbelow(True)
    ax.tick_params(length=0,pad=2)
    ax.grid(axis='x',color=grid,lw=.4)
def trajectory(ax):
    axes(ax)
    ax.set_xscale("log")
    ax.set_xlim(.975,290)
    ax.set_ylim(13.25,31.45)
    ticks=[1,2,5,10,25,50,100,275]
    ax.set_xticks(ticks,[str(k)for k in ticks]);ax.xaxis.set_minor_locator(NullLocator())
    ax.set_yticks([14,18,22,26,30])
    ax.grid(axis='y',color=grid,lw=.4)
    ax.axhline(lru,color=ink,ls=(0,(4,2)),linewidth=.85,zorder=3)
def pack(values,scale):
    # Vertical stacks separate coincident endpoints. Horizontal positions are always exact.
    groups=[]
    for v in sorted(values):
        if not groups or v-groups[-1][-1]>scale:groups.append([])
        groups[-1].append(v)
    for cluster in groups:
        for i,v in enumerate(cluster):yield v,(i-(len(cluster)-1)/2)*.143
fig=plt.figure(figsize=(5.5,2.2))
a=fig.add_axes([.077,.172,.411,.687]);b=fig.add_axes([.659,.172,.269,.687])
trajectory(a);axes(b)
a.set_title('(a) Mean best hit rate',fontsize=9.5,weight='bold',pad=10)
a.set_xlabel('Policy evaluation (log scale)',labelpad=2)
a.set_ylabel('Total LLC hit rate (%)',labelpad=1)
b.set_title('(b) Hit rate at evaluation 275',fontsize=9.5,weight='bold',pad=10,x=.29)
b.set_ylim(6.5,-.5);b.set_xlim(30.201,30.533)
b.set_xticks([30.23,30.32,30.41,30.50])
b.set_yticks([]);b.spines['left'].set_visible(False)
b.set_xlabel('Total LLC hit rate (%)',labelpad=2)
b.axvline(lru,color=ink,ls=(0,(4,2)),linewidth=.8,zorder=2)
for i,k in enumerate(arms):
    a.step(xs,means[k],where='post',color=colors[i],linewidth=1.1,ls=styles[i],zorder=2.6)
    if i%2==0:b.axhspan(i-.5,i+.5,color='#F1F4F5',linewidth=0,zorder=0)
    b.text(-.038,i,label(k),ha="right",va="center",fontsize=7.8,color=colors[i],transform=b.get_yaxis_transform())
    b.plot([-.62,-.515],[i,i],transform=b.get_yaxis_transform(),color=colors[i],ls=styles[i],lw=1.2,clip_on=False)
    vals=[tr[-1]for tr in tracks[k]]
    b.hlines(i,min(vals),max(vals),lw=.8,color=colors[i],alpha=.6)
    for x,j in pack(vals,.011):
        b.plot(x,i+j,'o',color=colors[i],ms=2.05,mew=.2)
    b.text(1.03,i,f'{st.mean(vals):.3f}',ha='left',va='center',fontsize=8,transform=b.get_yaxis_transform())
b.text(1.125,1.02,"Mean",transform=b.transAxes,ha='center',fontsize=7.3)
b.text((lru-30.201)/.332,1.02,'LRU',transform=b.transAxes,ha='center',fontsize=7.3)
a.text(.79,.827,'LRU 30.233%',ha='center',transform=a.transAxes,fontsize=7.5)
a.plot(1,means[arms[0]][0],'o',color=ink,ms=2.8,zorder=6)
a.text(.52,.046,'Initial 14.087%',ha='center',transform=a.transAxes,fontsize=7.5)
fig.savefig(D/'trajectory.pdf')
fig,axs=plt.subplots(4,2,figsize=(7.6,8.1));fig.subplots_adjust(hspace=.54,wspace=.19,left=.085,right=.98,bottom=.069,top=.93)
for j,(k,ax) in enumerate(zip(arms,axs.flat)):
    trajectory(ax)
    for tr in tracks[k]:ax.step(xs,tr,where='post',lw=.7,alpha=.48,color=colors[j])
    ax.step(xs,means[k],where='post',color=ink,lw=1.5)
    ax.set_title(f'{label(k)}     /     final mean {means[k][-1]:.3f}%',fontsize=10,weight='bold',color=colors[j])
axs[-1,-1].axis("off")
axs[-1,-1].text(.04,.9,'Each colored step curve is one complete run.\nThe solid dark curve averages all six runs.\nThe dashed line marks LRU (30.233%).\n\nAll 42 runs start at 4,742 hits on the same\n33,662 replay events, including writebacks.\nIPC is measured separately in ChampSim.',fontsize=10,va='top',linespacing=1.32)
fig.suptitle('Best total LLC hit rate on the fixed omnetpp stream',weight='bold',fontsize=14,y=.99)
fig.supylabel('Hit rate (%)',fontsize=11,x=.012);fig.supxlabel('Policy evaluation (log scale)',fontsize=11,y=.017)
fig.savefig(D/'all-trajectories.pdf')
