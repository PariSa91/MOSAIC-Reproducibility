"""Render the result excerpt from checked tables for the live append."""
from pathlib import Path
import pandas as pd

D=Path(__file__).resolve().parent

def main():
    counts=pd.read_csv(D/'credit-events.csv')
    grouped=counts.set_index(['window','app','arm'])
    agg=pd.read_csv(D/'aggregate.csv').set_index(['window','arm'])
    effects=pd.read_csv(D/'online-summary.csv').set_index(['window','app','horizon'])
    by=pd.read_csv(D/'by-workload.csv').set_index(['window','app','arm'])
    nominations=pd.read_csv(D/'selected.csv')
    m=nominations[nominations.arm.eq('MOSAIC')]
    c=nominations[nominations.arm.eq('Control')]
    assert all(m.id.eq('11021123_off')) and all(c.id.eq('11021123_off'))
    assert all(agg.loc[('fresh',v),'completed']==6 for v in ['MOSAIC','h4','h64'])
    rows=[]
    for win,app in [('fresh','pagerank'),('fresh','raytrace'),('development','astar'),('development','mcf_s')]:
        r4=grouped.loc[(win,app,'h4')]
        r64=grouped.loc[(win,app,'h64')]
        labels=lambda r: int(r.discordGood+r.discordBad)
        arrow=lambda a,b: f'${int(a)}\\to {int(b)}$'
        label=app.replace('_',r'\_')
        rows.append(rf"\texttt{{{label}}} ({'fresh' if win=='fresh' else 'reused'}) & {arrow(labels(r4),labels(r64))} & {arrow(r4.discordSuppressed,r64.discordSuppressed)} & {arrow(r4.discordCensored,r64.discordCensored)} & ${effects.loc[(win,app,64),'ipc_change']:+.3f}$ \\")
    fr=agg.loc[('fresh','MOSAIC')]
    plot_url='https://github.com/PariSa91/MOSAIC-Reproducibility/tree/main/automated-studies/round-16-2026-12-29'
    print(rf"""\clearpage
\subsection{{Lifetime of eviction comparisons (Round 16)}}
\label{{sec:mosaic-round16-horizon}}
We vary the Round 15 comparison lifetime over 4, 8, 16, and 64 full-set fills. The comparator still keeps one live ticket per set and uses the same pooled signed counter, censoring rules, and blocked-choice probes. The longer lifetimes were supplied to search. We use horizon-matched runs with frozen updates to isolate how online learning affects IPC.

Four search controllers shared training measurements from three workloads with two sampling seeds each. Each controller evaluated nine proposals after the same starting policy in each of three search seeds. MOSAIC, performance-only ridge, and nearest-neighbor all selected the feedback-off policy in all three seeds. The fresh windows use separate trace phases of Ligra PageRankDelta and PARSEC \texttt{{raytrace}}, with three sampling seeds, 500,000 warmup instructions, and 4.4 million measured instructions per evaluation. The simulator and 512\,KiB, 16-way LLC are unchanged from Round 15. The fresh gains for the selected policy were {fr['vs_LRU']:+.3f}\% over LRU, {fr['vs_shippp']:+.3f}\% over SHiP++, {fr['vs_hawkeye']:+.3f}\% over Hawkeye, and {fr['vs_R15']:+.3f}\% over the previous nomination. The matched performance-only controller had identical IPC.

Table~\ref{{tab:mosaic-round16-horizon}} reports when a longer lifetime yielded a signed outcome and when a live ticket occupied the only slot. These are counts from the executed policy, including warmup. The populations of observed comparisons can change as the policy acts. The frozen-update runs quantify IPC separately.

\begin{{table}}[htbp]
\centering
\small
\caption{{Sensitivity to the eviction comparison lifetime. Counts sum three seeds per workload, with the four-fill result on the left of each arrow and the 64-fill result on the right. An admitted comparison can be suppressed when the set already has a live ticket. IPC is the paired geometric-mean change of the 64-fill controller over the same controller with online updates disabled.}}
\label{{tab:mosaic-round16-horizon}}
\begin{{tabular}}{{@{{}}lrrrr@{{}}}}
\toprule
Window & Signed outcomes & Suppressed & Censored & IPC (\%) \\
\midrule
{chr(10).join(rows)}
\bottomrule
\end{{tabular}}

\vspace{{2pt}}
\parbox{{\linewidth}}{{\footnotesize Functional code, workload identifiers, configuration, and run records:\\
\url{{{plot_url}}}}}
\end{{table}}

""",end='')

if __name__=='__main__':
    main()
