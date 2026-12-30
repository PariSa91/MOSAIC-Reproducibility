"""Generate the short continuation report after paired records are complete."""
from statistics import mean
from collections import Counter
from report import read
from run import D

agg=read('aggregate.csv')
audit=read('ablation.csv')
sels=read('selected.csv')
proposals=read('proposals.csv')
fresh=read('fresh-counters.csv')
training=read('training-counters.csv')
by={(r['app'],r['arm']):r for r in agg}
def val(s):
    return f'{float(s):+.3f}%' if s else 'missing'

lines=[
 '# MOSAIC Round 18 — Correcting credit after an apparent win',
 '',
 'A demand hit to the retained line earns the inherited reward and can open a ghost for the evicted line. '
 'If the actual victim is requested again within the horizon, the charge arm deducts one unit of pooled credit. '
 'This is a delayed penalty, even after intervening updates or saturation, and does not exactly roll back the original update. '
 'Audit arms record the same kind of event without changing credit.',
 '',
 f'Full ChampSim ROIs completed: {len(training)}/78 development and {len(fresh)}/120 confirmation. '
 'CF and fluidanimate use new nonoverlapping phases of familiar trace families. Three seeds per phase share the input window. '
 'IPC is native ROI instructions divided by cycles, with equal-weight paired geometric means.',
 '',
 '| Search | Seed 1801 | Seed 1802 | Seed 1803 |',
 '|---|---|---|---|'
]
for method in ('MOSAIC','Performance-only','Nearest','Uniform'):
    lines.append('| '+method+' | '+' | '.join(r['id'] or 'missing' for r in sels if r['arm']==method)+' |')
lines += ['', '| Cohort | Nominee | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs previous MOSAIC | vs matched performance-only |',
          '|---|---|---:|---:|---:|---:|---:|---:|']
for w in ('all','cf','fluidanimate'):
    for arm in ('MOSAIC','Performance-only','Nearest','Uniform','R17'):
        r=by[w,arm]
        lines.append(f"| {w} | {arm} | {r['cases']}/{r['expected']} | "+
                     ' | '.join(val(r[k]) for k in ('vs_LRU_pct','vs_shippp_pct','vs_hawkeye_pct','vs_R17_pct','vs_Performance-only_pct'))+' |')

lines += ['', '## Mechanism activation and matched audit',
          '', 'Counters include warm-up. Multiple parents, horizons and seeds can observe the same underlying access.',
          '', '| Workload | Horizon | Audit opportunities | Audit late returns | Charge updates | Exact measured counter pairs |',
          '|---|---:|---:|---:|---:|---:|']
for w in ('cf','fluidanimate'):
    for h in (4,16,64):
        rows=[r for r in audit if r['app']==w and int(r['horizon'])==h]
        sums=[sum(int(r[k] or 0) for r in rows) for k in ('audit_lateEligible','audit_lateReturn','charge_lateCharged')]
        lines.append(f'| {w} | {h} | '+ ' | '.join(map(str,sums)) + f" | {sum(r['exact_counters']=='True' for r in rows)}/{len(rows)} |")
effect=[float(r['charge_vs_audit_pct']) for r in audit if r['charge_vs_audit_pct']]
lines += ['', f'Charge-minus-audit paired IPC ranged from {min(effect):+.4f}% to {max(effect):+.4f}%.' if effect else 'Charge-minus-audit IPC is missing.',
          'The full tag and lifetime array is 8,192 native bytes over a design without ghost state. Round 18 reuses the same allocation as Round 17. '
          'Enabled lookup checks one slot on callbacks, with decrement/cancel logic and a bounded update on a charged return. '
          'No synthesized cost or integrated timing estimate is claimed.',
          '', '## Proposal trajectories',
          '', '| Arm | Measured points | Missing | Mean mechanism cosine | Range |',
          '|---|---:|---:|---:|---:|']
for arm in ('MOSAIC','Performance-only','Nearest','Uniform'):
    group=[r for r in proposals if r['arm']==arm]
    sims=[float(r['similarity']) for r in group if r['status']=='measured']
    lines.append(f'| {arm} | {len(sims)} | {len(group)-len(sims)} | {mean(sims):.3f} | {min(sims):.3f}–{max(sims):.3f} |')
lines += ['', 'See [similarity trajectories](similarity.svg), [IPC plot](ipc.svg), [proposal ledger](proposals.csv), '
          'and [paired audit results](ablation.csv). The overlap and losses are retained. The comparison to Figure 2 of v1 '
          'is qualitative because this binary mechanism vocabulary and reference bank differ from the original representation. '
          'No model was invoked.',
          '', '## Interpretation',
          '', 'The supplied correction combines familiar ghost history with a different enrollment trigger. It does not establish '
          'a substantially distinct replacement family. Search selected from the supplied candidates. The next discriminating test '
          'should record whether observed second returns alter actual victim decisions near the admission threshold, and compare '
          'against a lightweight regret mechanism under the same storage budget on another workload family.']
(D/'README.md').write_text('\n'.join(lines)+'\n')
