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
arms=['MOSAIC','Control','Nearest','Random','off','raw','gate','expire4','expire16','centerexpire','center']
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
    '# MOSAIC Round 11 — Expiring reuse evidence (2026-12-28)',
    '',
    'Full single-core ChampSim, 512 KiB 16-way LLC, no prefetch, 200k warmup and 2.2M ROI instructions. IPC is retired instructions divided by cycles. Each row below is a geometric mean of paired IPC ratios over the measured workload and seed cases.',
    '',
    'Evidence gating requires 32 sampled exposures and 4 positive demand-hit observations before a learned score can affect eviction. The centered variant subtracts the pooled age estimate. The expiration variants halve the gate evidence at elapsed fill epochs, with the reuse forecast unchanged. All arms retain the same dirty-victim rule, and ablations share the nominated parent policy.',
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
    '| Windows | Arm | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs R10 | vs performance-only | vs matched off |',
    '|---|---|---:|---:|---:|---:|---:|---:|---:|']
for w in ['fresh','development']:
    for method in arms:
        if (w,method) not in agg.index: continue
        r=agg.loc[w,method]
        m.append('| '+' | '.join([w,method,str(int(r.completed))]+[signed(r['ratio_'+x]) for x in ['LRU','shippp','hawkeye','R10','Control','off']])+' |')
m+=['','Fresh traces are the prespecified BC, BFSCC and leslie3d from Athena. They were absent from the recovered local simulation inventories. The development panel reuses mcf_s. Only completed matched cases enter geometric means, and missing cases remain in paired.csv. For per-workload and per-seed timing, hit rates and DRAM measurements see [paired.csv](paired.csv), [by-workload.csv](by-workload.csv), and [by-seed.csv](by-seed.csv).']
m+=['','## Matched credit ablations by workload','',
    '| Windows | Workload | Raw joint | Permanent gate | Expire 4,096 | Expire 16,384 | Centered expire |',
    '|---|---|---:|---:|---:|---:|---:|']
for (w,app),g in good.groupby(['window','app']):
    d=g.groupby('arm').ratio_off.agg(gm_ratio)
    m.append('| '+' | '.join([w,app]+[signed(d.get(x,np.nan)) for x in ['raw','gate','expire4','expire16','centerexpire']])+' |')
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
    'Round 11 adds a 32-bit epoch tag to each of 2,048 evidence entries (8 KiB over Round 10), plus the existing counters and instrumentation. The active expiration path performs an epoch difference, bounded bit shifts, and the inherited threshold checks. The centered variants also read the pooled age estimate. This is an implementation state count without synthesized hardware latency or power. Teardown instrumentation includes warmup.',
    '',
    f"Unique simulation logs in the completed training matrix: {len(pd.read_csv(work/'training-counters.csv'))}. Unique test measurements: {len(pd.read_csv(work/'test-counters.csv'))}. Logical paired cells missing: {len(rows)-len(good)}. Initial download and development issues are retained in [ATTEMPTS.md](ATTEMPTS.md) and the attempts directory.",
    '',
    'See [REPRODUCE.md](REPRODUCE.md), [workloads.csv](workloads.csv), [config.json](config.json), [review](REVIEW.md), and the SHA-256 inventory.'
]
(work/'README.md').write_text('\n'.join(m)+'\n')
