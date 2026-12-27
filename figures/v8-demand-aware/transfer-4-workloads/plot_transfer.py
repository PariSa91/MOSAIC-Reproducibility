from pathlib import Path
import csv, math
import numpy as np
import matplotlib.pyplot as plt
from matplotlib.colors import TwoSlopeNorm
from matplotlib import rcParams
p=Path(__file__).parent
rows=list(csv.DictReader((p/'ipc-transfer.csv').open()))
data={(r['policy'],r['fallback'],r['workload']):float(r['ipc_change_pct']) for r in rows}
ws=['soplex','omnetpp','lbm','mcf']
series=[
 ('MOSAIC V8 lean','LRU','V8 lean (LRU)'),
 ('MOSAIC V8 lean','none','V8 lean (raw)'),
 ('MOSAIC V8 chain 7','LRU','V8 chain 7 (LRU)'),
 ('MOSAIC V8 chain 6','LRU','V8 chain 6 (LRU)'),
 ('MOSAIC V8 chain 8','LRU','V8 chain 8 (LRU)'),
 ('AlphaEvolve-style chain 8','native','AlphaEvolve-style 8'),
 ('AlphaEvolve-style chain 7','native','AlphaEvolve-style 7'),
 ('GoT chain 8','native','GoT 8'),
 ('SHiP++ (official)','native','SHiP++'),
 ('Hawkeye (official)','native','Hawkeye')]
mat=np.array([[data[(n,f,w)] for w in ws] for n,f,_ in series])
geom=(np.prod(1+mat/100,axis=1)**.25-1)*100
rcParams.update({'font.family':'DejaVu Serif','font.size':9,'pdf.fonttype':42,'ps.fonttype':42})
fig,(ax,bx)=plt.subplots(1,2,figsize=(7.55,3.65),gridspec_kw={'width_ratios':[4.0,2.0]},sharey=True)
im=ax.imshow(mat,cmap='RdBu',norm=TwoSlopeNorm(vmin=-5,vcenter=0,vmax=30),aspect='auto')
ax.set_xticks(range(4),['soplex*','omnetpp','lbm','mcf'])
ax.xaxis.tick_top(); ax.tick_params(axis='both',length=0,pad=5)
ax.set_yticks(range(len(series)),[lab for _,_,lab in series])
ax.set_title('(a) IPC gain by workload (%)',fontsize=10,pad=28)
for i in range(len(series)):
    for j in range(4):
        v=mat[i,j]; ax.text(j,i,f'{v:+.2f}',ha='center',va='center',fontsize=8.2,color='white' if v>=18 or v<=-3.6 else '#17202a')
for x in np.arange(-.5,4,.999999): ax.axvline(x,color='white',lw=.8)
for y in np.arange(-.5,len(series),1): ax.axhline(y,color='white',lw=.8)
for spine in ax.spines.values(): spine.set_visible(False)
for i,lab in enumerate(ax.get_yticklabels()):
    if i<5: lab.set_color('#18538c')
bx.barh(np.arange(len(series)),geom,height=.59,color=['#205b96']*5+['#777777']*5)
bx.axvline(0,color='black',lw=.65); bx.set_xlim(0,14.5)
bx.set_title('(b) Geometric mean (%)',fontsize=10,pad=28)
bx.xaxis.tick_top(); bx.set_xticks([0,5,10]); bx.grid(axis='x',alpha=.2); bx.set_axisbelow(True)
bx.tick_params(axis='both',length=0,labelleft=False,pad=5)
for i,v in enumerate(geom): bx.text(v+.23,i,f'{v:.2f}',va='center',fontsize=8.3)
for spine in bx.spines.values(): spine.set_visible(False)
for y in [4.5,7.5]:
    bx.axhline(y,color='#bdc3c7',lw=.75)
    ax.axhline(y,color='#bdc3c7',lw=.8)
fig.subplots_adjust(left=.25,right=.98,top=.81,bottom=.035,wspace=.09)
fig.savefig(p/'mosaic-v8-transfer.pdf',bbox_inches='tight',pad_inches=.06)
fig.savefig(p/'mosaic-v8-transfer.png',dpi=200,bbox_inches='tight',pad_inches=.06)
fig.savefig(p/'mosaic-v8-transfer.svg',bbox_inches='tight',pad_inches=.06)
for (_,_,lab),vals,g in zip(series,mat,geom): print(lab,*vals,f'{g:.2f}',f'{min(vals):.2f}')
