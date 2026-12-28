from pathlib import Path
import numpy as np
import pandas as pd

work = Path(__file__).resolve().parent
d = pd.read_csv(work/'paired.csv').query("status == 'complete'")
metrics = pd.read_csv(work/'aggregate.csv').set_index(['window','arm'])

def gm(x):
    return 100*np.expm1(np.log(x).mean())

def fmt(value):
    return f'{value:+.3f}'

def overlap(arm):
    p=pd.read_csv(work/'proposals.csv')
    return p.loc[p.arm.eq(arm),'cosine'].mean()

fresh=metrics.loc['fresh','MOSAIC']
mc=d.query("window == 'development' and app == 'mcf_s'")
assert mc[mc.arm.eq('gatej16')].seed.nunique()==3
assert d.query("window == 'fresh' and arm == 'MOSAIC'").shape[0]==9
raw=gm(mc.loc[mc.arm.eq('rawj16'),'ratio_off'])
gate=gm(mc.loc[mc.arm.eq('gatej16'),'ratio_off'])
fresh_gate=metrics.loc[('fresh','gatej16'),'ratio_off']
url=r'https://github.com/PariSa91/MOSAIC-Reproducibility/tree/main/automated-studies/round-10-2026-12-28'
lines=[]
for arm,name in [('off','Feedback disabled'),('rawj16','Raw signature and age'),('gatej16','Evidence-gated'),('center16','Evidence-gated and age-centered'),('gatea16','Evidence-gated age only')]:
    m=gm(mc.loc[mc.arm.eq(arm),'ratio_off'])
    f=metrics.loc[('fresh',arm),'ratio_off']
    lines.append(f'{name} & {fmt(m)} & {fmt(f)} '+r'\\')
case=r"""\subsection{Evidence thresholds for resident-reuse feedback (Round 10)}
\label{sec:mosaic-round10-evidence-gate}

We tested whether a signature-conditioned reuse estimate should be allowed to change the victim before it has observed demand reuse. The estimator records demand hits between consecutive full fills to the same set. The evidence gate admits a signature--age entry into victim scoring once it has accumulated 32 sampled line exposures and four positive labels. A second variant subtracts the pooled estimate for that age bucket. Both keep the parent and writeback-queue rule fixed. We supplied these mechanisms to all four controllers, which each searched the same 18 configurations for 14 proposals after a shared starting policy in each of three seeds.

In full single-core ChampSim with a 512\,KiB, 16-way LLC and no prefetching, requiring positive evidence reduced the raw estimator's IPC loss on the reused \texttt{mcf\_s} window from RAW\% to GATE\% relative to its matched parent with feedback disabled (Table~\ref{tab:mosaic-round10-evidence-gate}). On three new, nonoverlapping windows from previously studied traces, the same ablation changed geometric-mean IPC by FRESHGATE\%. MOSAIC, the performance-only ridge controller, and nearest-neighbor search all selected the raw signature--age variant in all three seeds. The selected policy changed IPC by LRU\%, SHIP\%, and HAWK\% relative to LRU, SHiP++, and Hawkeye, with identical IPC to the matched performance-only selection. The categorical mechanism similarity means were OVERLAPM for MOSAIC and OVERLAPC for performance-only. The gate limited a large workload-specific loss. The implementation adds roughly 4\,KiB of counter state per LLC, with no hardware timing estimate. These windows offer no evidence of a search advantage or a substantial IPC gain from gating.

\begin{table}[t]
\centering\small
\caption{Round 10 reuse-feedback ablations at weight 16. Values are geometric-mean IPC changes (\%) against the same parent with feedback disabled. The reused \texttt{mcf\_s} column pairs three sampling seeds. The new-window column pairs those seeds on \texttt{wrf}, \texttt{libquantum}, and \texttt{cactuBSSN\_s}. Each run used 200,000 warmup and 2.2 million measured instructions.}
\label{tab:mosaic-round10-evidence-gate}
\begin{tabular}{lrr}
\toprule
Feedback & Reused \texttt{mcf\_s} & New windows \\
\midrule
ROWS
\bottomrule
\end{tabular}

\vspace{2pt}
\parbox{\linewidth}{\footnotesize Functional code, workload identifiers, configuration, and run records:\\
\url{LINK}}
\end{table}
"""
for key,val in {'FRESHGATE':fmt(fresh_gate),'RAW':fmt(raw),'GATE':fmt(gate),'LRU':fmt(fresh.ratio_LRU),'SHIP':fmt(fresh.ratio_shippp),'HAWK':fmt(fresh.ratio_hawkeye),'OVERLAPM':f'{overlap("MOSAIC"):.4f}','OVERLAPC':f'{overlap("Control"):.4f}','ROWS':'\n'.join(lines),'LINK':url}.items():
    case=case.replace(key+'\\%' if key in {'RAW','GATE','FRESHGATE','LRU','SHIP','HAWK'} else key,(val+r'\%') if key in {'RAW','GATE','FRESHGATE','LRU','SHIP','HAWK'} else val)
(work/'round10-manuscript.tex').write_text(case)
