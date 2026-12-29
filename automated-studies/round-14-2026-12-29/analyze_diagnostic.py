from run import *
import math
import pandas as pd
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt

def main():
    selected=list(csv.DictReader((D/'selected.csv').open()))
    parents=sorted({r['id'].split('_')[0] for r in selected if r['arm']=='MOSAIC'})
    seeds=[100021,110021,140021,140022,140023]
    entries=[]
    for pid in parents:
        for seed in seeds:
            off=parse(('development',pid+'_off','mcf_s',seed))
            for arm in codes:
                row=dict(parent=pid,runtime_seed=seed,arm=arm,status='missing')
                r=parse(('development',pid+'_'+arm,'mcf_s',seed))
                if r and off:
                    row.update(status='complete',ipc=r['ipc'],instructions=r['instructions'],cycles=r['cycles'],
                       delta_ipc_pct=100*(r['ipc']/off['ipc']-1),demand_hits=r['load_hit']+r['rfo_hit'],
                       proposed=r.get('counter_leaderChanges'),actual_final=r.get('counter_actualFinalChanges'),projected_final=r.get('counter_projectedFinalChanges'),log_sha256=r['log_sha256'])
                entries.append(row)
    result=pd.DataFrame(entries)
    result.to_csv(D/'diagnostic-pairs.csv',index=False)
    print(result.to_string(index=False))
    fig,ax=plt.subplots(figsize=(8,3.6),layout='constrained')
    for i,(arm,marker,color) in enumerate([('raw','o','#8c3932'),('final','s','#275977'),('qualified','^','#4c806b'),('gate','D','#454545')]):
        for j,(parent,g) in enumerate(result.query("arm == @arm").groupby('parent')):
            g=g.set_index('runtime_seed').reindex(seeds)
            ax.scatter([k+(i-1.5)*.15 for k in range(len(seeds))],g.delta_ipc_pct,marker=marker,color=color,label=arm if j==0 else None)
    ax.axhline(0,color='.7',lw=.8)
    ax.set_xticks(range(len(seeds)),seeds)
    ax.set_xlabel('Sampling seed on reused mcf_s window')
    ax.set_ylabel('IPC change vs. feedback off (%)')
    ax.legend(frameon=False,ncol=4)
    fig.savefig(D/'diagnostic.pdf')
    fig.savefig(D/'diagnostic.png',dpi=145)
if __name__=='__main__':main()
