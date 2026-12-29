"""Summarize horizon sensitivity and its matched online-learning ablations."""
from pathlib import Path
import numpy as np
import pandas as pd

D=Path(__file__).resolve().parent
H=[4,8,16,64]
METRICS=['vs_LRU','vs_shippp','vs_hawkeye','vs_R15','vs_Control','vs_raw']

def percent(x):
    return f'{x:+.3f}%' if pd.notna(x) else '—'

def main():
    agg=pd.read_csv(D/'aggregate.csv')
    stage=pd.read_csv(D/'by-workload.csv')
    p=pd.read_csv(D/'paired.csv')
    good=p[p.status.eq('complete')]
    search=pd.read_csv(D/'proposals.csv')
    noms=pd.read_csv(D/'selected.csv')
    q=pd.read_csv(D/'credit-events.csv')
    s=['# MOSAIC Round 16 — Eviction comparison horizon', '',
       'The four-, eight-, sixteen-, and sixty-four-fill horizons change only the expiry of the Round 15 pooled comparator. The controller still uses one live ticket per set, the same censoring rules, the same signed updates and threshold, and the same blocked-choice probe probability. Online learning is compared with a frozen-score ablation at horizons 4, 16 and 64.',
       '',
       '## Selection and measured IPC',
       '',
       '| Seed | MOSAIC | Performance only | Nearest neighbor | Uniform |',
       '|---:|---|---|---|---|']
    for seed,g in noms.groupby('seed'):
        n=g.set_index('arm').id
        s+=['| '+' | '.join([str(seed),*[n[k] for k in ('MOSAIC','Control','Nearest','Random')]])+' |']
    s+=['','IPC is computed from retired instructions and cycles in full single-core ChampSim. Fresh trace windows are records [20M,25M) of PageRankDelta and raytrace. The first 500k simulated instructions warm the cache and 4.4M instructions are measured. The same source workload families appear in older experiments. The astar and mcf_s diagnostic windows reuse older inputs. Sampling seeds on a workload share the same trace window. Geometric means give equal weight to matched pairs.',
    '',
    '| Cohort | Arm | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs R15 | vs performance-only | vs raw |',
    '|---|---|---:|---:|---:|---:|---:|---:|---:|']
    for _,r in agg.iterrows():
        s+=['| '+' | '.join([r.window,r.arm,str(int(r.completed)),*[percent(r[m]) for m in METRICS]])+' |']
    s+=['','### Selected policy by workload','',
        '| Cohort | Workload | vs LRU | vs SHiP++ | vs Hawkeye | vs R15 | vs performance-only |',
        '|---|---|---:|---:|---:|---:|---:|']
    for _,r in stage[stage.arm.eq('MOSAIC')].iterrows():
        s+=['| '+' | '.join([r.window,r.app,*[percent(r[m]) for m in METRICS[:-1]]])+' |']
    s+=['','## Horizon and attribution','',
        '| Cohort | Workload | Variant | Proposed | Opened | Resolved | Labels per 1,000 proposals | Suppressed | Expired | Censored | Vetoes |',
        '|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|']
    for _,r in q.iterrows():
        labels=r.discordGood+r.discordBad
        per=1000*labels/r.discordProposals if r.discordProposals else np.nan
        s+=['| '+' | '.join([r.window,r.app,r.arm,f'{r.discordProposals:.0f}',f'{r.discordOpened:.0f}',
             f'{labels:.0f}',f'{per:.2f}' if pd.notna(per) else '—',f'{r.discordSuppressed:.0f}',
             f'{r.discordExpired:.0f}',f'{r.discordCensored:.0f}',f'{r.discordReject:.0f}'])+' |']
    keys=['window','app','seed']
    comparisons=[]
    for h in (4,16,64):
        on=good[good.arm.eq(f'h{h}')]
        off=good[good.arm.eq(f'h{h}-noupdate')]
        for _,r in on.merge(off,on=keys,suffixes=('_on','_off'),validate='one_to_one').iterrows():
            comparisons.append(dict(**{k:r[k] for k in keys},horizon=h,
                ipc_on=r.ipc_on,ipc_off=r.ipc_off,
                exact_ipc_counters=bool(r.instructions_on==r.instructions_off and r.cycles_on==r.cycles_off),
                labels_on=r.discordGood_on+r.discordBad_on,vetoes_on=r.discordReject_on,
                ratio=r.ipc_on/r.ipc_off))
    trial=pd.DataFrame(comparisons)
    trial.to_csv(D/'matched-online.csv',index=False)
    gs=trial.groupby(['window','app','horizon'])
    panel=gs.agg(cases=('ratio','size'),ipc_change=('ratio',lambda a:100*np.expm1(np.log(a).mean())),
                  parity=('exact_ipc_counters','sum'),labels=('labels_on','sum'),vetoes=('vetoes_on','sum')).reset_index()
    panel.to_csv(D/'online-summary.csv',index=False)
    s+=['','| Cohort | Workload | Horizon | IPC vs no-update | Exact pairs | Vetoes |',
         '|---|---|---:|---:|---:|---:|']
    for _,r in panel.iterrows():
        s+=[f'| {r.window} | {r.app} | {r.horizon:.0f} | {percent(r.ipc_change)} | {r.parity:.0f}/{r.cases:.0f} | {r.vetoes:.0f} |']
    s+=['','The [horizon plot](horizon-evidence.svg) shows signed outcomes and ticket occupancy by workload. Counter totals include warmup. Some outcomes are censored because the retained line is replaced or the evicted line returns on a non-demand callback. The signed outcomes are conditional on admitted choices and are not an estimate of the unobserved alternate stream. A label count and an IPC change answer different questions.',
        '','The previous 16,416-byte ticket and signed-history implementation is retained. Round 16 changes one global horizon parameter and adds simulator counters for three censoring paths. In the native build the policy struct grows by 32 bytes relative to Round 15. No synthesized area or timing is reported.',
        '','## Proposal trajectories','',
        '| Controller | Scored points | Mean mechanism cosine | Min–max | Missing |',
        '|---|---:|---:|---:|---:|']
    for arm,g in search.groupby('arm',sort=False):
        v=g[g.score.notna()].cosine
        s+=[f'| {arm} | {len(v)} | {v.mean():.3f} | {v.min():.3f}–{v.max():.3f} | {g.score.isna().sum()} |']
    s+=['','[All four mechanism trajectories](trajectories-cosine.svg), [training-objective trajectories](trajectories-ipc.svg) and [per-workload IPC](ipc.svg) come from captured proposal and simulator records. The comparison to v1 Figure 2 is qualitative. The reference-bank mechanism cosine is different from that figure’s code-embedding quantity. No values were fit to v1. See [REVIEW.md](REVIEW.md) for the independent mechanism assessment.',
        '',f'Missing logical evaluation cells: {p.status.ne("complete").sum()}. Initial reference path failures and the recovered attempts are both retained. No language model was invoked.']
    (D/'README.md').write_text('\n'.join(s)+'\n')

if __name__=='__main__':
    main()
