"""Summarize observed late reuse and the matched effect of charging it."""
from pathlib import Path
import numpy as np
import pandas as pd

D=Path(__file__).resolve().parent
METRICS=['vs_LRU','vs_shippp','vs_hawkeye','vs_R16','vs_Control','vs_h4','vs_g64-audit']
def pct(v):
    return f'{v:+.3f}%' if pd.notna(v) else '—'
def gm(v):
    return 100*np.expm1(np.log(v).mean())

def main():
    pairs=pd.read_csv(D/'paired.csv')
    good=pairs[pairs.status.eq('complete')]
    agg=pd.read_csv(D/'aggregate.csv')
    work=pd.read_csv(D/'by-workload.csv')
    n=pd.read_csv(D/'selected.csv')
    props=pd.read_csv(D/'proposals.csv')
    ct=pd.read_csv(D/'credit-events.csv')
    training=pd.read_csv(D/'training-counters.csv')
    training_cols=['counter_lateEligible','counter_lateOpened','counter_lateReturn','counter_lateCharged']
    activity=training[training.id.str.contains(r'_g(?:16|32|64)$')].groupby(['id','app'])[training_cols].sum()
    activity.to_csv(D/'training-ghost-by-workload.csv')
    matches=[]
    key=['window','app','seed']
    for h in (16,32,64):
        charge=good[good.arm.eq(f'g{h}')]
        audit=good[good.arm.eq(f'g{h}-audit')]
        for _,r in charge.merge(audit,on=key,suffixes=('_charge','_audit'),validate='one_to_one').iterrows():
            matches.append(dict(**{k:r[k] for k in key},horizon=h,ratio=r.ipc_charge/r.ipc_audit,
                paired_early_positive=r.discordGood_audit,paired_early_negative=r.discordBad_audit,
                late_eligible=r.lateEligible_audit,late_opened=r.lateOpened_audit,late_returns=r.lateReturn_audit,
                late_charged=r.lateCharged_charge,late_suppressed=r.lateSuppressed_audit,vetoes_charge=r.discordReject_charge,
                vetoes_audit=r.discordReject_audit,
                exact_counts=(r.instructions_charge==r.instructions_audit and r.cycles_charge==r.cycles_audit)))
    m=pd.DataFrame(matches)
    m.to_csv(D/'matched-late.csv',index=False)
    t=m.groupby(['window','app','horizon']).agg(cases=('ratio','size'),ipc_change=('ratio',gm),exact=('exact_counts','sum'),
        late_eligible=('late_eligible','sum'),late_opened=('late_opened','sum'),late_returns=('late_returns','sum'),
        late_charged=('late_charged','sum'),vetoes_charge=('vetoes_charge','sum'),vetoes_audit=('vetoes_audit','sum')).reset_index()
    t.to_csv(D/'matched-late-summary.csv',index=False)
    lines=['# MOSAIC Round 17 — Reuse after comparison censoring','',
      'A one-entry per-set ghost remembers the evicted tag after the retained comparison line is itself replaced. A later demand return of that tag is evidence of reuse, with the discarded pairwise contrast still unresolved. The study tests 16-, 32- and 64-fill ghost horizons. Horizon-matched audit runs record these events and leave the existing paired history update rule intact. Charge runs additionally subtract one unit from pooled admission credit for each late return.',
      '',
      '## Selections and full ChampSim IPC','',
      '| Search seed | MOSAIC | Performance-only | Nearest | Uniform |','|---:|---|---|---|---|']
    for seed,g in n.groupby('seed'):
        arms=g.set_index('arm').id
        lines.append('| '+' | '.join([str(seed),*[arms[k] for k in ('MOSAIC','Control','Nearest','Random')]])+' |')
    lines+=['','Held-out windows use records [30M,35M) of Ligra CF and PARSEC fluidanimate, with 500k warmup and 4.4M measured instructions. Both workload families appeared in earlier work. The PageRankDelta and raytrace phases are reused diagnostics. All comparisons use single-core ChampSim with the same 512 KiB, 16-way configuration. Sampling seeds share trace windows. IPC is measured from instructions and cycles. The aggregation gives equal weight to matched cases.',
      '',
      '| Cohort | Arm | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs R16 | vs performance-only | vs h4 | vs 64-fill audit |',
      '|---|---|---:|---:|---:|---:|---:|---:|---:|---:|']
    for _,r in agg.iterrows():
        lines.append('| '+' | '.join([r.window,r.arm,str(int(r.completed)),*[pct(r[c]) for c in METRICS]])+' |')
    lines+=['','### Nominated arm by workload','',
      '| Cohort | Workload | vs LRU | vs SHiP++ | vs Hawkeye | vs R16 | vs performance-only |',
      '|---|---|---:|---:|---:|---:|---:|']
    for _,r in work[work.arm.eq('MOSAIC')].iterrows():
        lines.append('| '+' | '.join([r.window,r.app,*[pct(r[c]) for c in METRICS[:5]]])+' |')
    lines+=['','## Diagnostic evidence and ablations','',
      '| Cohort | Workload | Ghost lifetime | Eligible audit events | Opened | Late returns | Charges | IPC vs audit | Exact pairs |',
      '|---|---|---:|---:|---:|---:|---:|---:|---:|']
    for _,r in t.iterrows():
        lines.append(f'| {r.window} | {r.app} | {r.horizon:.0f} | {r.late_eligible:.0f} | {r.late_opened:.0f} | {r.late_returns:.0f} | {r.late_charged:.0f} | {pct(r.ipc_change)} | {r.exact:.0f}/{r.cases:.0f} |')
    lines+=['','Counts include warmup. Audit counts reflect behavior with unchanged early credit, while charge counts can follow a different later trajectory. Retained replacement, slot capacity, expiry, live tickets, nondemand reinsertion, and vetoes are available in [credit-events.csv](credit-events.csv). Per-pair instruction/cycle and hit counts are in [paired.csv](paired.csv).',
      '', 'The [training activation counters](training-ghost-by-workload.csv) document the contexts that supplied late events during search. There is no matched training audit panel for estimating the IPC effect of charging those events.',
      '',
      'The per-set ghost array adds 8,192 native bytes for complete tags and expiry counters in the 512-set cache. The policy struct grew by 8,256 native bytes including instrumentation and alignment. The added operations are a slot lookup per callback when enabled, a bounded decrement or cancellation, and a counter update on a charged return. These are simulator representation costs. Hardware timing and area were not synthesized.',
      '',
      '## Similarity across proposal histories','',
      '| Controller | Measured points | Mean mechanism cosine | Range | Missing |','|---|---:|---:|---:|---:|']
    for arm,g in props.groupby('arm',sort=False):
        z=g[g.score.notna()].cosine
        lines.append(f'| {arm} | {len(z)} | {z.mean():.3f} | {z.min():.3f}–{z.max():.3f} | {g.score.isna().sum()} |')
    lines+=['','See [ghost outcomes](ghost-evidence.svg), [IPC](ipc.svg), [proposal similarities](trajectories-cosine.svg), and [training scores](trajectories-ipc.svg). The v1 Figure 2 comparison is qualitative. The current nearest-prior mechanism cosine uses a different representation from that figure. Every proposal, including losing, overlapping and missing outcomes, is preserved in the experimental record.',
      '',f'Missing logical evaluation cells: {pairs.status.ne("complete").sum()}. No LLM was called. See [METHOD.md](METHOD.md), [REVIEW.md](REVIEW.md), and [REPRODUCE.md](REPRODUCE.md).']
    (D/'README.md').write_text('\n'.join(lines)+'\n')

if __name__=='__main__':
    main()
