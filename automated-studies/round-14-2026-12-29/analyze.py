from run import *
import numpy as np
import pandas as pd
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt

def gm(a):
    return 100*np.expm1(np.log(a).mean())

def main():
    counters=pd.read_csv(D/'test-counters.csv')
    selected=pd.read_csv(D/'selected.csv')
    p=counters.set_index(['window','app','runtime_seed','id'])
    arms=list(selected.arm.unique())+refs
    rows=[]
    for w in ['fresh','development']:
        for app in sources[w]:
            for seed in sorted(selected.runtime_seed.unique()):
                sel=selected[selected.runtime_seed.eq(seed)].set_index('arm').id.to_dict()
                for arm in arms:
                    pid=sel.get(arm,arm)
                    row=dict(window=w,app=app,seed=seed,arm=arm,id=pid,status='missing')
                    key=(w,app,seed,pid)
                    if key not in p.index:
                        rows.append(row)
                        continue
                    q=p.loc[key]
                    assert q.ipc == q.ipc and np.isclose(q.ipc,q.instructions/q.cycles)
                    row.update(status='complete',ipc=q.ipc,instructions=q.instructions,cycles=q.cycles,
                               total_hit_rate=q.total_hit/q.total_access,
                               demand_hit_rate=(q.load_hit+q.rfo_hit)/(q.load_access+q.rfo_access),
                               dram_writes=q.dram_write,evidence_accept=q.get('counter_evidenceAccept',np.nan),
                               evidence_reject=q.get('counter_evidenceReject',np.nan),
                               storage_bytes=q.get('counter_bytes',np.nan),
                               age_updates=q.get('counter_ageUpdates',np.nan),
                               leader_changes=q.get('counter_leaderChanges',np.nan),
                               admitted_changes=q.get('counter_admittedChanges',np.nan),
                               projected_final=q.get('counter_projectedFinalChanges',np.nan),actual_final=q.get('counter_actualFinalChanges',np.nan),
                               same_leader_changed_final=q.get('counter_sameLeaderDifferentFinal',np.nan),
                               changed_leader_same_final=q.get('counter_changedLeaderSameFinal',np.nan),
                               committed_full_fills=q.get('counter_lifeIntervals',np.nan))
                    for ref in refs+['Control','off','raw','gate','qualified']:
                        k=(w,app,seed,sel.get(ref,ref))
                        if k in p.index: row['ratio_'+ref]=q.ipc/p.loc[k].ipc
                    rows.append(row)
    df=pd.DataFrame(rows)
    df.to_csv(D/'paired.csv',index=False)
    good=df[df.status=='complete']
    ratios=[c for c in good if c.startswith('ratio_')]
    means=good.groupby(['window','arm'])[ratios].agg(gm)
    counts=good.groupby(['window','arm']).size().rename('completed')
    means.join(counts).to_csv(D/'aggregate.csv')
    workload=good.groupby(['window','app','arm'])[ratios].agg(gm)
    workload.to_csv(D/'by-workload.csv')
    per_seed=good.groupby(['window','seed','arm'])[ratios].agg(gm)
    per_seed.to_csv(D/'by-seed.csv')
    for w in ('fresh','development'):
        panel=means.loc[w] if w in means.index.levels[0] else None
        if panel is not None:print(w, panel.round(4).to_string())
    pp=pd.read_csv(D/'proposals.csv')
    fig,axes=plt.subplots(2,2,figsize=(10,6),sharex=True,sharey=True,layout='constrained')
    for ax,(arm,group) in zip(axes.flat,pp.groupby('arm',sort=False)):
        for seed,g in group.groupby('seed'):
            valid=g.score.notna()
            ax.plot(g.step,g.cosine.where(valid),marker='.',label=str(seed),alpha=.85)
            ax.scatter(g.step[~valid],np.full((~valid).sum(),.32),marker='x',c='red')
        ax.set_title(arm)
        ax.set_ylim(.3,1)
        ax.set_xlabel('Iteration')
        ax.set_ylabel('Closest prior mechanism cosine')
        ax.legend(title='Search seed',frameon=False)
    fig.savefig(D/'trajectories.png',dpi=145)
    fig.savefig(D/'trajectories.pdf')
    fig,axes=plt.subplots(1,2,figsize=(10,4),sharey=False,layout='constrained')
    colors={'MOSAIC':'#284a6c','Control':'#727272','prequalified':'#598087','final':'#814838','off':'#242424'}
    for ax,w in zip(axes,['fresh','development']):
        g=good[good.window.eq(w)&good.arm.isin(colors)]
        ax.axvline(0,c='.7',lw=1)
        if g.empty:
            ax.text(.5,.5,'No completed cases',ha='center',transform=ax.transAxes)
        for i,(arm,color) in enumerate(colors.items()):
            v=g[g.arm.eq(arm)].groupby('app')['ratio_LRU'].agg(gm).reindex(list(sources[w]))
            ax.scatter(v,np.arange(len(v))+(i-2)*.10,label=arm,c=color,s=19,marker=['o','s','^','D','x'][i])
        ax.set_yticks(np.arange(len(sources[w])),list(sources[w]))
        ax.tick_params(labelleft=True)
        ax.set_title(w.capitalize())
        ax.set_xlabel('IPC change vs. LRU (%)')
    axes[0].legend(frameon=False,fontsize=8)
    fig.savefig(D/'ipc.png',dpi=145)
    fig.savefig(D/'ipc.pdf')
    print('Unique measured cases',len(counters),'paired result rows',len(good),'missing',len(df)-len(good))
    for name in ['training','test']:
        jobs=[json.loads(l) for l in (D/(name+'-jobs.jsonl')).read_text().splitlines()]
        print(name,pd.Series([j['status'] for j in jobs]).value_counts().to_dict())
        for j in jobs:
            if j['status'] in ('complete','existing'):
                key=[j[k] for k in ('window','id','app','runtime_seed')]
                assert sha(path(key))==j['sha256']
    for pcol,qcol in [('R13','prequalified')]:
        a=counters[counters.id.eq(pcol)].set_index(['window','app','runtime_seed'])
        b=counters[counters.id.eq('11021123_'+qcol)].set_index(['window','app','runtime_seed'])
        ix=a.index.intersection(b.index)
        matches=(a.loc[ix,['instructions','cycles','load_hit','rfo_hit','writeback_hit']]==b.loc[ix,['instructions','cycles','load_hit','rfo_hit','writeback_hit']]).all(axis=1)
        print('R13 parity',pcol,qcol,int(matches.sum()),'/',len(ix))

if __name__=='__main__':main()
