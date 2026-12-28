from run import *
import pandas as pd
import numpy as np
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt

declared={**{s:'Round 10 seed rerun' for s in range(100021,100024)},
          **{s:'Round 11 primary' for s in range(110021,110024)},
          **{s:'Additional diagnostic' for s in range(110101,110107)}}
archived=pd.read_csv(D.parent/'base10/round10/test-counters.csv')
archived=archived.query("window == 'development' and app == 'mcf_s'").set_index(['runtime_seed','id'])
rows=[]
for s,cohort in declared.items():
    off=parse(('development','11021123_off','mcf_s',s))
    for code,old in [('off','off'),('raw','rawj16'),('gate','gatej16')]:
        r=parse(('development','11021123_'+code,'mcf_s',s))
        row=dict(runtime_seed=s,cohort=cohort,arm=code,status='missing')
        if r and off:
            row.update(status='complete',ipc=r['ipc'],instructions=r['instructions'],cycles=r['cycles'],
                delta_ipc_pct=100*(r['ipc']/off['ipc']-1),
                demand_hits=r['load_hit']+r['rfo_hit'],log_sha256=r['log_sha256'])
            if (s,'11021123_'+old) in archived.index:
                orig=archived.loc[(s,'11021123_'+old)]
                row['round10_counter_parity']=bool(r['instructions']==orig.instructions and r['cycles']==orig.cycles and r['load_hit']==orig.load_hit and r['rfo_hit']==orig.rfo_hit)
        rows.append(row)
d=pd.DataFrame(rows)
d.to_csv(D/'seed-diagnostic-pairs.csv',index=False)
fig,ax=plt.subplots(figsize=(9,3.4),layout='constrained')
ax.axhline(0,color='.6',lw=.8)
for i,(arm,label,color) in enumerate([('raw','Raw joint','#6b3837'),('gate','Permanent evidence gate','#275975')]):
    xs=np.arange(len(declared))+(i-.5)*.18
    v=d[d.arm.eq(arm)].set_index('runtime_seed').reindex(declared)
    ax.bar(xs,v.delta_ipc_pct,width=.18,color=color,label=label)
    for x,state in zip(xs,v.status):
        if state!='complete':ax.scatter(x,-.1,marker='x',color='grey')
ax.set_xticks(np.arange(len(declared)),list(declared),rotation=30)
ax.set_ylabel('IPC change vs. no feedback (%)')
ax.set_xlabel('Feedback sampling seed on the reused mcf_s window')
ax.legend(frameon=False)
fig.savefig(D/'seed-diagnostic.pdf')
fig.savefig(D/'seed-diagnostic.png',dpi=145)
print(d[['runtime_seed','cohort','arm','delta_ipc_pct','demand_hits','round10_counter_parity']].to_string(index=False))
