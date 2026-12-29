"""Summarize the frozen selections and their matched holdout results."""
from pathlib import Path
from collections import Counter
import json
import pandas as pd

D=Path(__file__).resolve().parent

def row_values(r,keys):
    return [f'{r[k]:+.3f}%' if pd.notna(r[k]) else '—' for k in keys]

def panel(frame, order, cols):
    rows=[]
    for arm in order:
        values=frame[frame.arm.eq(arm)]
        if values.empty:continue
        r=values.iloc[0]
        rows.append('| '+' | '.join([arm,str(int(r.completed)),*row_values(r,cols)])+' |')
    return rows

def main():
    a=pd.read_csv(D/'aggregate.csv')
    p=pd.read_csv(D/'paired.csv')
    prop=pd.read_csv(D/'proposals.csv')
    by=pd.read_csv(D/'by-workload.csv')
    sel=pd.read_csv(D/'selected.csv')
    credit=pd.read_csv(D/'credit-events.csv')
    logical_missing=int(p.status.ne('complete').sum())
    refs=['vs_LRU','vs_shippp','vs_hawkeye','vs_R14','vs_Control','vs_raw','vs_pooled-noupdate']
    orders=['MOSAIC','Control','Nearest','Random','LRU','shippp','hawkeye','R14','off','raw',
            'qualified','pooled','queue_gap','signature','pooled-noprobe','pooled-noupdate']
    out=['# MOSAIC Round 15 · Committed-victim feedback',
         '',
         'The policy learns whether to admit a reuse-feedback eviction when it changes the committed victim after the duel and writeback rule. It observes the first demand outcome for the retained shadow nominee or the actually evicted line. It censors invalidated or expired tickets. Pooled, queue/gap and signature-indexed admission were supplied to search.',
         '',
         '## Selection and held-out performance',
         '',
         '| Seed | MOSAIC | Performance only | Nearest | Uniform |',
         '|---:|---|---|---|---|']
    for s,g in sel.groupby('seed'):
        name=g.set_index('arm').id.to_dict()
        out.append('| '+' | '.join([str(s),*[name[k] for k in ('MOSAIC','Control','Nearest','Random')]])+' |')
    out += ['',
            'Fresh windows are Athena SPEC WRF records [30M,40M), disjoint from the archived [140M,142.5M) phase, and PARSEC streamcluster from a different source trace. The 9.8M-instruction simulation combines 1M warmup and 8.8M ROI. The development panel reuses astar and mcf_s. Sampling seeds share the same trace windows. IPC is ROI instructions divided by cycles. Per-workload, per-seed, total and demand hit data and per-comparison sample sizes are released as CSV.',
            '']
    for w,g in a.groupby('window',sort=False):
        out += [f'### {w.capitalize()} cohort','',
                '| Arm | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs Round 14 | vs performance-only | vs raw feedback | vs pooled no-update |',
                '|---|---:|---:|---:|---:|---:|---:|---:|---:|',
                *panel(g,orders,refs),'']
    out += ['### Per-workload ablations','',
            '| Workload | Cohort | Selected vs LRU | Pooled vs prior (R14) | Pooled vs raw | Pooled vs no update | Pooled vs no probe |',
            '|---|---|---:|---:|---:|---:|---:|']
    for (w,app),g in by.groupby(['window','app']):
        m=g.set_index('arm')
        if not {'MOSAIC','pooled','pooled-noprobe'}<=set(m.index):continue
        r=m.loc['pooled']
        on=p[(p.window==w)&(p.app==app)&p.arm.eq('pooled')&p.status.eq('complete')].set_index('seed').ipc
        no=p[(p.window==w)&(p.app==app)&p.arm.eq('pooled-noprobe')&p.status.eq('complete')].set_index('seed').ipc
        k=on.index.intersection(no.index)
        from report import gm
        out.append('| '+' | '.join([app,w,*row_values(m.loc['MOSAIC'],['vs_LRU']),
                         *row_values(r,['vs_R14','vs_raw','vs_pooled-noupdate']),
                         f'{gm(on[k]/no[k]):+.3f}%'])+' |')
    out += ['','## How often did the credit mechanism act?','',
        '| Workload | Cohort | Arm | Proposed changes | Vetoed | Blocking probes | Tickets | Good/bad outcomes | Censored/expired/live |',
        '|---|---|---|---:|---:|---:|---:|---:|---:|']
    for _,r in credit.iterrows():
        cols=['discordProposals','discordReject','discordProbes','discordOpened']
        out.append('| '+' | '.join([r.app,r.window,r.arm,*[str(int(r[c])) for c in cols],
                f'{int(r.discordGood)}/{int(r.discordBad)}',
                f'{int(r.discordCensored)}/{int(r.discordExpired)}/{int(r.discordLive)}'])+' |')
    active=p[p.status.eq('complete') & p.arm.eq('pooled')]
    inactive=p[p.status.eq('complete') & p.arm.eq('pooled-noupdate')]
    key=['window','app','seed']
    compare=active.merge(inactive,on=key,suffixes=('_on','_off'),validate='one_to_one')
    compare['counter_parity']=(compare.instructions_on==compare.instructions_off) & (compare.cycles_on==compare.cycles_off)
    compare['ipc_change_pct']=100*(compare.ipc_on/compare.ipc_off-1)
    compare[key+['counter_parity','ipc_change_pct','discordOpened_on','discordGood_on','discordBad_on','discordReject_on']].to_csv(D/'online-update-pairs.csv',index=False)
    out+=['']
    for cohort,g in compare.groupby('window'):
        labels=int(g.discordGood_on.sum()+g.discordBad_on.sum())
        opened=int(g.discordOpened_on.sum())
        out.append(f'In the {cohort} cohort, the pooled rule resolved {labels:,} of {opened:,} tickets and vetoed {int(g.discordReject_on.sum()):,} proposed changes. It matched retired instructions and cycles for {int(g.counter_parity.sum())} of {len(g)} comparisons against the no-update ablation.')
    out+=['','These counters include warmup. Opened and suppressed tickets exhaust the allowed changes. Censored, expired and unresolved tickets convey no credit. The no-update ablation preserves the same observation and score-restoration path with counters frozen. The no-probe arm retains online learning. An online outcome describes observed behavior under the simulated policy. It does not identify the discarded policy’s unobserved IPC.',
          '',
          'The native simulator stores 16,416 bytes in the 512 tickets and history table. The history comprises 32 signed counters in the largest configuration. On a commit, the controller performs a context lookup, one ticket check and an optional counter update in addition to the prior shadow projection. The native struct includes full-width tags and generation numbers, instrumentation and alignment. No synthesis, cycle cost, or silicon area claim is made.',
          '',
          '## Iteration-by-iteration mechanism similarity',
          '',
          '| Search | Mean cosine | Min–max | Missing scores |','|---|---:|---:|---:|']
    for method,g in prop.groupby('arm',sort=False):
        v=g[g.score.notna()].cosine
        out.append(f'| {method} | {v.mean():.3f} | {v.min():.3f}–{v.max():.3f} | {g.score.isna().sum()} |')
    out+=['','Measured proposal scores and categorical mechanism similarities are available in [proposals.csv](proposals.csv). The [mechanism-similarity](trajectories-cosine.svg) and [training-objective](trajectories-ipc.svg) plots show all 12 chains, including overlaps. The [IPC plot](ipc.svg) separates fresh from reused windows. v1 Figure 2 used a code-embedding quantity. This comparison tests qualitative separation on the new mechanism representation and was never fit to the earlier curves.',
          '',f'Logical evaluation cells missing: {logical_missing}. See individual job plans, statuses and full logs for all attempts. Check REVIEW.md for the mechanism assessment. No LLM was called.']
    (D/'README.md').write_text('\n'.join(out)+'\n')

if __name__=='__main__':main()
