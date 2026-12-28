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
arms=['MOSAIC','Control','Nearest','Random','off','raw','gate','cap256','cap1024','cap4096']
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
    '# MOSAIC Round 12 — Bounded reuse adjustments (2026-12-28)',
    '',
    'Full single-core ChampSim, 512 KiB 16-way LLC, no prefetch, 500k warmup and 4.4M ROI instructions for fresh workloads, 200k and 2.2M for development. IPC is retired instructions divided by cycles. Each row below is a geometric mean of paired IPC ratios over the measured workload and seed cases.',
    '',
    'The signed adjustment is clipped symmetrically. The practical bounds are 256 and 1,024. The 4,096 bound exceeds the maximum adjustment and is the placebo. Forecast learning and the parent queue rule are unchanged.',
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
    '| Windows | Arm | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs R11 | vs performance-only | vs matched off |',
    '|---|---|---:|---:|---:|---:|---:|---:|---:|']
for w in ['fresh','development']:
    for method in arms:
        if (w,method) not in agg.index: continue
        r=agg.loc[w,method]
        m.append('| '+' | '.join([w,method,str(int(r.completed))]+[signed(r['ratio_'+x]) for x in ['LRU','shippp','hawkeye','R11','Control','off']])+' |')
m+=['','Fresh traces are the prespecified bwaves_s, GemsFDTD and fotonik3d_s from Athena. They were absent from the recovered local simulation inventories. The development panel reuses mcf_s. Only completed matched cases enter geometric means, and missing cases remain in paired.csv. For per-workload and per-seed timing, hit rates and DRAM measurements see [paired.csv](paired.csv), [by-workload.csv](by-workload.csv), and [by-seed.csv](by-seed.csv).']
m+=['','## Matched credit ablations by workload','',
    '| Windows | Workload | Raw joint | Permanent gate | Cap 256 | Cap 1,024 | Cap 4,096 |',
    '|---|---|---:|---:|---:|---:|---:|']
for (w,app),g in good.groupby(['window','app']):
    d=g.groupby('arm').ratio_off.agg(gm_ratio)
    m.append('| '+' | '.join([w,app]+[signed(d.get(x,np.nan)) for x in ['raw','gate','cap256','cap1024','cap4096']])+' |')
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
    'Clipping adds two signed comparisons and a configurable 32-bit cap in the simulation implementation. The forecast and its learning state are inherited. Counters distinguish candidate evaluations from the clipped score of an actual committed victim. These are teardown counts including warmup. No synthesized timing or power estimate was made.',
    '',
    f"Unique simulation logs in the completed training matrix: {len(pd.read_csv(work/'training-counters.csv'))}. Unique test measurements: {len(pd.read_csv(work/'test-counters.csv'))}. Logical paired cells missing: {len(rows)-len(good)}. Initial download and development issues are retained in [ATTEMPTS.md](ATTEMPTS.md) and the attempts directory.",
    '',
    'See [REPRODUCE.md](REPRODUCE.md), [workloads.csv](workloads.csv), [config.json](config.json), [review](REVIEW.md), and the SHA-256 inventory.'
]
(work/'README.md').write_text('\n'.join(m)+'\n')
