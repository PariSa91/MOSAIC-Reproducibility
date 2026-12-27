from pathlib import Path
import csv, numpy as np, matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
ROOT=Path(__file__).resolve().parent
rows=list(csv.DictReader((ROOT/'signature-summary.csv').open()))
b=rows[0]; rows=rows[1:]
fields=['ipc_gain_pct','total_hit_pct','novelty_1_to_5','ipc_gain_pp_per_100_calls','estimated_power_mW','transistors_M','victim_latency_ps']
vals=np.array([[float(r[k]) if r[k] else np.nan for k in fields] for r in rows])
vals[:,1]-=float(b['total_hit_pct'])
vals[:,:2]/=np.nanmax(vals[:,:2],axis=0)
vals[:,2:4]/=np.nanmax(vals[:,2:4],axis=0)
vals[:,4:]=np.nanmin(vals[:,4:],axis=0)/vals[:,4:]
labels=['IPC gain','HR gain','Novelty','IPC/calls','Power$^{-1}$','Trans.$^{-1}$','Latency$^{-1}$']
theta=np.linspace(0,2*np.pi,7,endpoint=False); theta=np.r_[theta,theta[0]]
names=['SHiP++','Hawkeye','FunSearch-style','GoT','AlphaEvolve-style','MOSAIC V4','MOSAIC V3','MOSAIC V3 lean','MOSAIC V8','MOSAIC V8 lean']
plt.rcParams.update({'font.family':'DejaVu Sans','font.size':8,'pdf.fonttype':42,'svg.fonttype':'none'})
fig,axs=plt.subplots(3,4,subplot_kw={'projection':'polar'},figsize=(10,7.7))
for ax,name,r,v in zip(axs.flat,names,rows,vals):
  col='#23588a' if name.startswith('MOSAIC') else '#555555'
  v=np.r_[v,v[0]]
  ax.set_theta_offset(np.pi/2);ax.set_theta_direction(-1)
  ax.set_xticks(theta[:-1],labels,fontsize=7.5);ax.tick_params(axis='x',pad=2)
  ax.set_ylim(0,1);ax.set_yticks([.25,.5,.75,1],['']*4)
  ax.grid(color='#bababa',linewidth=.5); ax.spines['polar'].set_color('#9a9a9a')
  ax.plot(theta,v,color=col,lw=1.6,marker='o',ms=2.7)
  if np.isfinite(v).all():ax.fill(theta,v,color=col,alpha=.13)
  ax.set_title(f'{name}\nIPC {float(r["ipc_gain_pct"]):+.2f}%  |  {r["storage_KiB"]} KiB',fontsize=9,color=col,fontweight='bold',pad=13)
for ax in axs.flat[len(rows):]:ax.set_visible(False)
fig.subplots_adjust(left=.07,right=.94,top=.92,bottom=.07,wspace=.62,hspace=.83)
# Missing axes are omitted, not set to zero.
fig.savefig(ROOT/'signature.pdf',bbox_inches='tight',pad_inches=.09)
fig.savefig(ROOT/'signature.svg',bbox_inches='tight',pad_inches=.09)
