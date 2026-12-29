"""Verify captured logs and report measurements made under the frozen plan."""
import math
from collections import Counter
import numpy as np
import pandas as pd
import matplotlib
matplotlib.use('Agg')
matplotlib.rcParams['svg.fonttype']='none'
from matplotlib import pyplot as plt
from run import D, json, sources, sha, path, refs, configs, ablation

SUMMARY_REFS = [*refs, 'Control', 'off', 'raw', 'h4', 'h4-noupdate', 'h16-noupdate', 'h64-noupdate']
TELEMETRY = ['discordProposals','discordReject','discordProbes','discordOpened','discordSuppressed',
             'discordGood','discordBad','discordExpired','discordCensored','discordLive','discordBytes',
             'actualFinalChanges','commits','pairHorizon','lossIdentity','lossRetained','lossReinsert']

def gm(v):
    v=v.dropna()
    return float(100*np.expm1(np.log(v).mean())) if len(v) else float('nan')

def measured():
    all_frames=[]
    for stage in ['training','fresh','development']:
        records=[json.loads(line) for line in (D/f'{stage}-jobs.jsonl').read_text().splitlines()]
        plan=json.loads((D/f'{stage}-job-plan.json').read_text())
        keys=[tuple(r[k] for k in ('window','id','app','runtime_seed')) for r in records]
        assert len(records)==len(plan) and set(keys)==set(map(tuple,plan))
        for key,record in zip(keys,records):
            if record['status'] in ('complete','existing'):
                assert sha(path(key))==record['sha256']
            elif 'sha256' in record:
                assert sha(path(key).with_suffix('.failed'))==record['sha256']
        print(stage,Counter(r['status'] for r in records))
        try:
            all_frames.append(pd.read_csv(D/f'{stage}-counters.csv'))
        except pd.errors.EmptyDataError:
            continue
    data=pd.concat(all_frames,ignore_index=True)
    assert np.allclose(data.ipc,data.instructions/data.cycles,atol=1e-14,rtol=1e-12)
    a=data[data.counter_pairAdmission.gt(0)].copy()
    assert (a.counter_discordProposals-a.counter_discordReject==a.counter_actualFinalChanges).all()
    assert (a.counter_discordOpened+a.counter_discordSuppressed==a.counter_actualFinalChanges).all()
    assert (a[['counter_'+k for k in ('discordGood','discordBad','discordExpired','discordCensored','discordLive')]]
            .sum(axis=1)==a.counter_discordOpened).all()
    new=a[a.counter_pairHorizon.notna()]
    assert (new[['counter_lossIdentity','counter_lossRetained','counter_lossReinsert']].sum(axis=1)==new.counter_discordCensored).all()
    for f in sorted((D/'download').glob('*.json')):
        z=json.loads(f.read_text())
        if z['status']=='complete':
            assert sha(D/'fresh'/z['filename'])==z['trace_sha256']
    return data

def table(data):
    test=data[data.window.ne('training')].set_index(['window','app','runtime_seed','id'])
    nominations=pd.read_csv(D/'selected.csv')
    rows=[]
    for cohort in ('fresh','development'):
        for app in sources[cohort]:
            for seed,g in nominations.groupby('runtime_seed'):
                sel=g.set_index('arm').id.to_dict()
                for arm in [*sel,*refs]:
                    policy=sel.get(arm,arm)
                    row=dict(window=cohort,app=app,seed=seed,arm=arm,id=policy,status='missing')
                    key=(cohort,app,seed,policy)
                    if key in test.index:
                        v=test.loc[key]
                        row.update(status='complete',ipc=v.ipc,instructions=int(v.instructions),cycles=int(v.cycles),
                                   total_hit_rate=v.total_hit/v.total_access,
                                   demand_hit_rate=(v.load_hit+v.rfo_hit)/(v.load_access+v.rfo_access),
                                   dram_writes=v.dram_write)
                        row.update({k:v.get('counter_'+k,float('nan')) for k in TELEMETRY})
                        for ref in SUMMARY_REFS:
                            ref_key=(cohort,app,seed,sel.get(ref,ref))
                            row['vs_'+ref]=v.ipc/test.loc[ref_key,'ipc'] if ref_key in test.index else float('nan')
                    rows.append(row)
    return pd.DataFrame(rows)

def report():
    data=measured()
    one=data[data.id.eq('11021123_h4')].set_index(['window','app','runtime_seed'])
    prior=data[data.id.eq('R15')].set_index(['window','app','runtime_seed'])
    idx=one.index.intersection(prior.index)
    parity=['instructions','cycles','load_hit','rfo_hit','total_hit','counter_discordGood','counter_discordBad','counter_discordReject']
    same=one.loc[idx,parity].eq(prior.loc[idx,parity]).all(axis=1)
    print('Four-fill port parity on prior policy, counters and IPC:',int(same.sum()),'/',len(idx))
    assert same.all()
    paired=table(data)
    paired.to_csv(D/'paired.csv',index=False)
    good=paired[paired.status.eq('complete')]
    metrics=[x for x in paired if x.startswith('vs_')]
    def summarize(group):
        return {**{col:gm(group[col]) for col in metrics},
                **{col+'_n':int(group[col].count()) for col in metrics},
                'completed':int(len(group))}
    aggregate=pd.DataFrame([dict(window=w,arm=arm,**summarize(g)) for (w,arm),g in good.groupby(['window','arm'])])
    workloads=pd.DataFrame([dict(window=w,app=app,arm=arm,**summarize(g)) for (w,app,arm),g in good.groupby(['window','app','arm'])])
    aggregate.to_csv(D/'aggregate.csv',index=False)
    workloads.to_csv(D/'by-workload.csv',index=False)
    good.groupby(['window','seed','arm'])[metrics].agg(gm).to_csv(D/'by-seed.csv')
    credit=good[good.arm.isin(['h4','h8','h16','h64',*ablation])]
    evidence=credit.groupby(['window','app','arm'])[TELEMETRY].sum(min_count=1)
    evidence.to_csv(D/'credit-events.csv')
    fig,axes=plt.subplots(1,2,figsize=(10,3.7),layout='constrained',sharex=True)
    for (cohort,app),group in evidence.reset_index().groupby(['window','app']):
        h=group.set_index('arm').reindex(['h4','h8','h16','h64'])
        denominator=h.discordProposals.where(h.discordProposals.gt(0))
        label=f'{app} ({cohort})'
        style='--' if cohort=='development' else '-'
        axes[0].plot([4,8,16,64],1000*(h.discordGood+h.discordBad)/denominator,linestyle=style,marker='o',label=label)
        axes[1].plot([4,8,16,64],100*h.discordSuppressed/denominator,linestyle=style,marker='o',label=label)
    axes[0].set_ylabel('Signed labels per 1,000 proposed changes')
    axes[1].set_ylabel('Proposals with occupied ticket slot (%)')
    for ax in axes:
        ax.set_xscale('log',base=2)
        ax.set_xticks([4,8,16,64],['4','8','16','64'])
        ax.set_xlabel('Comparison horizon (full-set fills)')
    axes[1].legend(frameon=False,fontsize=8)
    fig.savefig(D/'horizon-evidence.pdf')
    fig.savefig(D/'horizon-evidence.png',dpi=145)
    fig.savefig(D/'horizon-evidence.svg',metadata={'Date':None})
    plt.close(fig)
    print(aggregate[['window','arm','vs_LRU','vs_shippp','vs_hawkeye','vs_R15','vs_Control','vs_h4-noupdate','completed']].round(4).to_string(index=False))
    print('Unique simulation measurements:',len(data),'Missing logical cells:',int(paired.status.eq('missing').sum()))
    prop=pd.read_csv(D/'proposals.csv')
    for kind in ('cosine','ipc'):
        fig,axes=plt.subplots(2,2,figsize=(10,6),sharex=True,sharey=True,layout='constrained')
        for ax,(arm,g) in zip(axes.flat,prop.groupby('arm',sort=False)):
            for seed,v in g.groupby('seed'):
                y=v.cosine.where(v.score.notna()) if kind=='cosine' else 100*(v.score-1)
                ax.plot(v.step,y,marker='.',label=str(seed),linewidth=1.25)
                for step in v.step[y.isna()]:
                    ax.plot(step,.04,marker='x',color='firebrick',transform=ax.get_xaxis_transform())
            ax.set_title(arm)
            if kind=='cosine':ax.set_ylim(.25,1)
            else:ax.axhline(0,color='.65',lw=.8)
            ax.legend(frameon=False)
        fig.supxlabel('Proposal iteration')
        fig.supylabel('Nearest prior mechanism cosine' if kind=='cosine' else 'Measured training objective above LRU (%)')
        fig.savefig(D/f'trajectories-{kind}.pdf')
        fig.savefig(D/f'trajectories-{kind}.png',dpi=150)
        fig.savefig(D/f'trajectories-{kind}.svg',metadata={'Date': None})
        plt.close(fig)
    fig,axes=plt.subplots(1,2,figsize=(11,4),sharey=True,layout='constrained')
    for ax,(w,g) in zip(axes,workloads.groupby('window')):
        names=['MOSAIC','Control','R15','raw','h4','h8','h16','h64','h64-noupdate']
        for i,(app,v) in enumerate(g.groupby('app')):
            s=v.set_index('arm')['vs_LRU'].reindex(names)
            ax.scatter(s.values,np.arange(len(s))+(i-.5)*.15,label=app)
        ax.set_yticks(np.arange(len(names)),names)
        ax.axvline(0,color='.65',lw=.8);ax.set_title(w.capitalize());ax.legend(frameon=False)
        ax.set_xlabel('Geometric-mean IPC change vs LRU (%)')
    fig.savefig(D/'ipc.pdf')
    fig.savefig(D/'ipc.png',dpi=150)
    fig.savefig(D/'ipc.svg',metadata={'Date': None})

if __name__=='__main__':
    report()
