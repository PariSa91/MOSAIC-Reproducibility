"""Rebuild the seven individual V1 plots using the archived measurements and the Figure 3 labels."""
from pathlib import Path
import pandas as pd
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
from matplotlib.patches import FancyBboxPatch,ConnectionPatch
from matplotlib.ticker import NullLocator
OUT = Path(__file__).resolve().parent
DATA = OUT/'03--records--versions--trajectory--measurements.csv'
if not DATA.is_file():
    DATA = OUT/'measurements.csv'
LABELS = {'Random': 'Random Search', 'Local': 'Local Search', 'Archive': 'MOSAIC-Archive',
          'MOSAIC': 'MOSAIC-V1', 'Split': 'MOSAIC-Split', 'Archive+lease': 'MOSAIC-Archive-L',
          'Split+lease': 'MOSAIC-Split-L'}
plt.rcParams.update({'font.family':'DejaVu Sans','font.size':9,'pdf.fonttype':42,'axes.spines.top':False,'axes.spines.right':False,'axes.linewidth':.7,'xtick.labelsize':8,'ytick.labelsize':8,'axes.labelsize':9})
INK='#24282d'; BLUE='#284a66'; LIGHT='#d4d9de'; GRAY='#777d83'
def setup(figsize):
 return plt.figure(figsize=figsize,facecolor='white')
def box(ax,x,y,w,h,txt,fc='white',ec=INK,fs=8.1,bold=False):
 a=FancyBboxPatch((x,y),w,h,boxstyle='square,pad=0',transform=ax.transAxes,facecolor=fc,edgecolor=ec,lw=.75,clip_on=False)
 ax.add_patch(a);ax.text(x+w/2,y+h/2,txt,ha='center',va='center',fontsize=fs,transform=ax.transAxes,color=INK,weight='bold' if bold else 'normal',linespacing=1.12)
def arr(ax,a,b,**kw):
 ax.annotate('',xy=b,xytext=a,xycoords=ax.transAxes,textcoords=ax.transAxes,arrowprops=dict(arrowstyle='-|>',color=INK,lw=.7,shrinkA=0,shrinkB=0,**kw))
def flow_card(fig,ax,head,signal,state,decision,detail=None):
 ax.set_axis_off()
 ax.text(.5,.97,head,ha='center',va='top',transform=ax.transAxes,fontsize=7.7,weight='bold',color=BLUE,linespacing=1.08)
 box(ax,.025,.65,.95,.16,signal,fc='#f3f4f5',fs=7.25)
 arr(ax,(.5,.65),(.5,.57))
 box(ax,.025,.39,.95,.18,state,fs=7.25)
 arr(ax,(.5,.39),(.5,.31))
 box(ax,.025,.13,.95,.18,decision,fc='#e3e9ee',fs=7.25)
 if detail: ax.text(.5,.055,detail,ha='center',va='center',fontsize=6.6,transform=ax.transAxes,color=GRAY)
def connect(fig,card,ax,x,y,xa=.5,ya=.105,rad=0):
 c=ConnectionPatch(xyA=(xa,ya),coordsA=card.transAxes,xyB=(x,y),coordsB=ax.transData,arrowstyle='-|>',shrinkA=0,shrinkB=5,mutation_scale=10,lw=.95,color=BLUE,connectionstyle=f'arc3,rad={rad}',zorder=9,clip_on=False)
 fig.add_artist(c)
 ax.scatter([x],[y],s=45,facecolors='white',edgecolors=BLUE,linewidths=1.2,zorder=10);ax.scatter([x],[y],s=10,color=BLUE,zorder=11)
def save(fig,f):
 fig.savefig(OUT/f);plt.close(fig)
def axstyle(ax):
 ax.set_axisbelow(True);ax.grid(axis='y',lw=.5,color='#e2e5e8');ax.tick_params(length=3,color=GRAY)
# V1 use grammar literally; the score is the eviction priority, not performance.
BASE=['Recency rank','Stored rank','Rank − hit count'];READ=['Fill snapshot','Refresh on hit','Live prediction','Drift-corrected'];KEY=['PC','Page','PC + page','PC + prev. PC','PC + set pressure'];SIG=['Hit/no-hit','Early hit','Evicted line returns','Old/new reuse duel'];EST=['Counter','EMA','Fast/slow trend'];MIX=['','Mean','Min (veto)','Fallback','Switch after hit']
d=pd.read_csv(DATA, dtype={"policy":str})
arms=['Random','Local','Archive','MOSAIC','Split','Archive+lease','Split+lease']
for arm in arms:
 g=d[d.arm==arm].sort_values(['seed','step']); pivot=g.pivot(index='step',columns='seed',values='best_hit_pct')
 h=g[g.seed==10427].copy().sort_values('step');h['jump']=h.best_hits.diff().fillna(0)
 # Selection declared: largest improvement, first strict LRU exceedance, first attaining final maximum.
 # True baseline from config; no rounding/guessing.
 lru = 82 + 7 + 10088  # LRU hit counts in the original search.py metadata
 assert pivot.shape == (275,6) and not pivot.isna().any().any() and (g.total_accesses == 33662).all()
 ix=[h.jump.idxmax(),h[h.best_hits>lru].index[0] if (h.best_hits>lru).any() else h.best_hits.idxmax(),h.best_hits.idxmax()]
 sel=h.loc[sorted(set(ix),key=lambda i:h.loc[i,'step'])]
 f=setup((7.2,4.45));plot=f.add_axes([.105,.11,.86,.43]);axstyle(plot)
 for seed in pivot:plot.step(pivot.index,pivot[seed],where='post',color=LIGHT,lw=.85)
 plot.step(pivot.index,pivot.mean(axis=1),where='post',color=GRAY,lw=1.3,ls='--')
 plot.step(h.step,h.best_hit_pct,where='post',color=BLUE,lw=1.5)
 plot.axhline(lru/33662*100,color='black',ls=':',lw=.95);plot.text(1.1,lru/33662*100+.35,'LRU',fontsize=7.5)
 plot.set_xscale('log');plot.set_xlim(1,280);plot.set_ylim(13.2,31.4);plot.set_xticks([1,2,5,10,25,50,100,275],['1','2','5','10','25','50','100','275']);plot.xaxis.set_minor_locator(NullLocator())
 plot.set_xlabel('Policy evaluation (log scale)');plot.set_ylabel('Best total LLC hit rate (%)')
 f.text(.105,.975,LABELS[arm],fontsize=11,weight='bold',va='top')
 f.text(.965,.975,'Seed 10427 (blue)  •  six-run mean (dashed)  •  other seeds (gray)',fontsize=7.15,ha='right',va='top')
 n=len(sel)
 for i,(_,r) in enumerate(sel.iterrows()):
  p=str(r.policy); code=p.split('_')[0]; b,rd,m=map(int,code[:3]);nodes=[list(map(int,code[k:k+3])) for k in range(3,len(code),3)]
  signals='\n'.join(KEY[k]+': '+SIG[t] for k,t,e in nodes)
  states=' + '.join(EST[e] for k,t,e in nodes)+'\n'+READ[rd]
  if m:states=states.replace('\n','; '+MIX[m]+'\n',1)
  base=['Recency','Rank','Rank−hits'][b]
  decision=base+' score − 0.65 pred.'
  if r.lease_fills:decision+='\n−4 if age < '+str(int(r.lease_fills))+' fills'
  else:decision+='\nEvict max; oldest tie'
  card=f.add_axes([.105+i*(.86/n),.58,.86/n-.013,.34])
  flow_card(f,card,f'Eval {int(r.step)}  |  {r.best_hit_pct:.3f}%\n{p}',signals,states,decision)
  connect(f,card,plot,int(r.step),r.best_hit_pct,rad=[.10,0,-.10][i] if n==3 else 0)
 save(f,'curve-v1-'+arm.lower().replace('+','-')+'.pdf')
