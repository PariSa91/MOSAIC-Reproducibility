"""Summarize the separate post-selection audit on reused training data."""
import csv
from report import D, read, csvout
results={(r['id'],r['runtime_seed']):r for r in read('training-counters.csv') if r['app']=='cactu_s3477'}
output=[]
for a in read('training-audit-counters.csv'):
    parent, mode=a['id'].split('_')
    seed=a['runtime_seed']
    c=results.get((parent+'_c'+mode[1:],seed))
    if c is None:
        output.append(dict(parent=parent,seed=seed,horizon=mode[1:],charge_vs_audit_pct=None,
                           native_charge_updates=None,late_returns_audit=int(a['counter_lateReturn'])))
        continue
    output.append(dict(parent=parent,seed=seed,horizon=mode[1:],
                       charge_vs_audit_pct=100*(float(c['ipc'])/float(a['ipc'])-1),
                       native_charge_updates=int(c['counter_lateCharged']),
                       late_returns_audit=int(a['counter_lateReturn'])))
csvout('training-audit-pairs.csv',output)

import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
fig,ax=plt.subplots(figsize=(7,3.2),layout='constrained')
styles={('00000010','180011'):('o','#206080'),('00000010','180012'):('s','#a95025'),
        ('11021123','180011'):('^','#325b48'),('11021123','180012'):('D','#686f85')}
for (parent,seed),(marker,color) in styles.items():
    selected=[r for r in output if r['parent']==parent and r['seed']==seed]
    ax.plot([int(r['horizon']) for r in selected],[r['charge_vs_audit_pct'] for r in selected],
            marker=marker,color=color,label=f'{parent}, seed {seed}')
ax.axhline(0,color='.5',lw=.7)
ax.set(xlabel='Ghost lifetime (full-set fills)', ylabel='Charge vs. audit IPC change (%)',
       title='Matched development diagnostic on cactu_s3477',xticks=(4,16,64))
ax.legend(frameon=False,fontsize=7,ncol=2);ax.grid(alpha=.2)
fig.savefig(D/'training-audit.svg')
