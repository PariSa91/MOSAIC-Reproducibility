from pathlib import Path
import csv,json
import numpy as np
import pandas as pd

work=Path(__file__).resolve().parent
rows=pd.read_csv(work/'paired.csv')
good=rows[rows.status=='complete'].copy()
agg=pd.read_csv(work/'aggregate.csv').set_index(['window','arm'])
prop=pd.read_csv(work/'proposals.csv')
sel=pd.read_csv(work/'selected.csv')
arms=['MOSAIC','Control','Nearest','Random','off','raw','gate','prequalified','final','qualified']
charts={
    'ipc':'IPC change by workload and feedback variant',
    'trajectories':'Mechanism overlap throughout all 12 search chains',
}
def signed(x,digits=3):
    return '—' if pd.isna(x) else f'{x:+.{digits}f}%'
def counts(frame,key):
    return frame.groupby(key).size().to_dict()
def gm_ratio(s):
    return 100*np.expm1(np.log(s).mean())

m=[
    '# MOSAIC Round 14 — Final-victim admission (2026-12-29)',
    '',
    'Full single-core ChampSim, 512 KiB 16-way LLC, no prefetch. Fresh workloads and the reused bwaves window have 500k warmup and 4.4M ROI instructions. The reused mcf_s window and training use 200k and 2.2M. IPC is retired instructions divided by cycles. The aggregate uses a geometric mean of paired IPC ratios over the measured workload and seed cases.',
    '',
    'Under fixed queue settings, two non-mutating projections compute the feedback-off and feedback-on final victims in the current resident state. A final gate can reject a change based on its baseline score gap and optionally require positive evidence for the feedback-off victim. The original scores are restored after rejection.',
    '',
    '## Nominations',
    '',
    '| Seed | MOSAIC | Performance only | Nearest neighbor | Uniform |',
    '|---:|---|---|---|---|',
]
for seed,g in sel.groupby('seed'):
    ids=g.set_index('arm').id
    m.append(f"| {seed} | {ids['MOSAIC']} | {ids['Control']} | {ids['Nearest']} | {ids['Random']} |")
m+=['','## IPC comparisons','',
    '| Windows | Arm | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs R13 | vs performance-only | vs matched off |',
    '|---|---|---:|---:|---:|---:|---:|---:|---:|']
for w in ['fresh','development']:
    for method in arms:
        if (w,method) not in agg.index: continue
        r=agg.loc[w,method]
        m.append('| '+' | '.join([w,method,str(int(r.completed))]+[signed(r['ratio_'+x]) for x in ['LRU','shippp','hawkeye','R13','Control','off']])+' |')
m+=['','Fresh traces are the prespecified SPEC astar and gobmk from Athena. They were absent from the recovered local simulation inventories. The development panel reuses mcf_s and bwaves_s. Only completed matched cases enter geometric means, and missing cases remain in paired.csv. For per-workload and per-seed timing, hit rates and DRAM measurements see [paired.csv](paired.csv), [by-workload.csv](by-workload.csv), and [by-seed.csv](by-seed.csv).']
m+=['','## Matched credit ablations by workload','',
    '| Windows | Workload | Raw joint | Permanent gate | Preliminary qualified | Final margin | Final qualified |',
    '|---|---|---:|---:|---:|---:|---:|']
for (w,app),g in good.groupby(['window','app']):
    d=g.groupby('arm').ratio_off.agg(gm_ratio)
    m.append('| '+' | '.join([w,app]+[signed(d.get(x,np.nan)) for x in ['raw','gate','prequalified','final','qualified']])+' |')
m+=['','IPC changes in this table are relative to the matched no-feedback parent at weight 16 for active policies.',
    '',
    '## Mechanism overlap',
    '',
    '| Controller | Proposals including common initial states | Mean closest mechanism cosine | Minimum |',
    '|---|---:|---:|---:|']
for arm,g in prop.groupby('arm',sort=False):
    m.append(f'| {arm} | {len(g)} | {g.cosine.mean():.4f} | {g.cosine.min():.4f} |')
m+=['','The categorical mechanism cosine is defined in [search.py](search.py). It differs from the v1 figure’s code-embedding measure. No value was calibrated to that figure. The searches traversed supplied policy components and no language model was invoked.',
    '',
    '## Overhead and reproducibility',
    '',
    'The final-victim gate evaluates the inherited duel and fixed writeback rule on both score vectors for a full-set nomination. Each evaluation scans at most 16 ways for a signature rival and 16 for a clean alternative. The instrumented build runs the existing commit path for an assertion, including when the gate is disabled. The native lab policy struct is 1,364,216 bytes, 48 bytes more than Round 13, inclusive of counters and alignment. This is simulator storage. Timing, area and energy have not been synthesized.',
    '',
    f"Unique simulation logs in the completed training matrix: {len(pd.read_csv(work/'training-counters.csv'))}. Unique test measurements: {len(pd.read_csv(work/'test-counters.csv'))}. Logical paired cells missing: {len(rows)-len(good)}. Individual outcomes, including failures and retries where applicable, are indexed in [ATTEMPTS.md](ATTEMPTS.md).",
    '',
    'See [REPRODUCE.md](REPRODUCE.md), [workloads.csv](workloads.csv), [config.json](config.json), [review](REVIEW.md), and the SHA-256 inventory.'
]
(work/'README.md').write_text('\n'.join(m)+'\n')
