"""Render an additive report from measured tables for manuscript review."""
from pathlib import Path
import pandas as pd

D=Path(__file__).resolve().parent
def main():
    a=pd.read_csv(D/'aggregate.csv').set_index(['window','arm'])
    w=pd.read_csv(D/'by-workload.csv').set_index(['window','app','arm'])
    late=pd.read_csv(D/'matched-late-summary.csv').set_index(['window','app','horizon'])
    overall=a.loc[('fresh','MOSAIC')]
    assert overall.completed==6
    assert late.xs(64,level='horizon').cases.eq(3).all()
    entries=[]
    for cohort,app in [('fresh','cf'),('fresh','fluidanimate'),('development','pagerank'),('development','raytrace')]:
        r=late.loc[(cohort,app,64)]
        label=r'\texttt{'+app+'} ('+('held out' if cohort=='fresh' else 'reused')+')'
        fields=[str(int(r[k])) for k in ['late_eligible','late_opened','late_returns','late_charged']]
        entries.append(' & '.join([label,*fields, f'${r.ipc_change:+.3f}$']) + r' \\')
    print(rf"""\clearpage
\subsection{{Victim reuse after comparison censoring (Round 17)}}
\label{{sec:mosaic-round17-late-reuse}}
We recorded whether an evicted line returned after the other line in a paired comparison left the cache. The supplied mechanism stores the evicted tag in one extra slot per set when replacement of the retained line censors the comparison. The tag remains eligible for 16, 32, or 64 additional full-set fills, ending at the first reinsertion or expiry. An audit-only run records late demand returns while preserving the inherited paired update rule. A matched run additionally subtracts one unit from the pooled admission history for each late return. The late event establishes reuse of the observed victim. It cannot establish that the alternative action would have retained the line.

The four search controllers shared the same starting point, proposal budget and performance measurements. Three training workloads each used two sampling seeds. Out of three search seeds, MOSAIC selected the 64-fill charge policy once and raw lifetime feedback twice. The performance-only, nearest-neighbor and uniform controllers selected raw feedback in all seeds. The held-out phases were records 30 to 35 million of the designated Ligra CF and PARSEC \texttt{{fluidanimate}} traces. Each single-core ChampSim trial used 500,000 warmup instructions and 4.4 million measured instructions with a 512\,KiB, 16-way LLC and prefetching disabled.

The nominated MOSAIC policies changed geometric-mean IPC by {overall['vs_LRU']:+.3f}\% versus LRU, {overall['vs_shippp']:+.3f}\% versus SHiP++, {overall['vs_hawkeye']:+.3f}\% versus Hawkeye, and {overall['vs_R16']:+.3f}\% versus Round 16. IPC relative to LRU changed by {w.loc[('fresh','cf','MOSAIC'),'vs_LRU']:+.3f}\% on CF and {w.loc[('fresh','fluidanimate','MOSAIC'),'vs_LRU']:+.3f}\% on \texttt{{fluidanimate}}. The geometric-mean difference versus the matched performance-only search was {overall['vs_Control']:+.3f}\%.

Table~\ref{{tab:mosaic-round17-late-reuse}} separates the number of opportunities to track an evicted tag from the late demand returns observed within the 64-fill horizon. The table also compares the audit condition with its matched charge intervention. Simulator event counts include warmup. The two reused phases repeat the Round 16 inputs and the sampling seeds within a workload share a trace window.

\begin{{table}}[htbp]
\centering\small
\caption{{Evicted-tag observations after comparison censoring at the 64-fill horizon. Counts sum three sampling seeds per workload. The audit condition supplies eligibility, openings and late demand returns. Charges and the paired geometric-mean IPC change come from the run that also decrements the admission history on each observed late return.}}
\label{{tab:mosaic-round17-late-reuse}}
\begin{{tabular}}{{@{{}}lrrrrr@{{}}}}
\toprule
Window & Eligible & Opened & Returns & Charges & IPC (\%) \\
\midrule
{chr(10).join(entries)}
\bottomrule
\end{{tabular}}

\vspace{{2pt}}
\parbox{{\linewidth}}{{\footnotesize Functional code, workload identifiers, configuration, and run records:\\
\url{{https://github.com/PariSa91/MOSAIC-Reproducibility/tree/main/automated-studies/round-17-2026-12-29}}}}
\end{{table}}

""",end='')

if __name__=='__main__':
    main()
