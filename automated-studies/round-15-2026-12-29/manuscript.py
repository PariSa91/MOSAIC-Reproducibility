"""Render the additive appendix section, conditional on verified diagnostic evidence."""
from pathlib import Path
import pandas as pd

D=Path(__file__).resolve().parent

def main():
    paired=pd.read_csv(D/'paired.csv').query("status == 'complete'")
    a=pd.read_csv(D/'aggregate.csv').set_index(['window','arm'])
    credit=pd.read_csv(D/'credit-events.csv')
    selected=pd.read_csv(D/'selected.csv')
    fresh=paired.query("window == 'fresh' and arm == 'pooled'")
    assert len(fresh)==6
    s=selected[selected.arm.isin(['MOSAIC','Control','Nearest','Random'])]
    same=s.id.nunique()==1
    assert same and s.id.iloc[0]=='11021123_pooled'
    g=a.loc[('fresh','MOSAIC')]
    def n(v):
        return format(int(v),',').replace(',',r'\,')
    def pct(n):
        return f'{n:+.3f}'
    if g['vs_pooled-noupdate']==0:
        activation='The pooled controller matched its no-update ablation in geometric-mean IPC on the fresh pairs.'
    else:
        activation=f'The pooled controller changed geometric-mean IPC by {pct(g["vs_pooled-noupdate"])}\\% against the no-update ablation on the fresh pairs.'
    tr=[]
    for (win,app),v in credit[credit.arm.eq('pooled')].groupby(['window','app']):
        r=v.iloc[0]
        fr=paired[(paired.window==win)&(paired.app==app)&paired.arm.eq('pooled')]
        import numpy as np
        gm=100*np.expm1(np.log(fr['vs_pooled-noupdate']).mean())
        label=app.replace('_',r'\_')
        tr.append(rf"\texttt{{{label}}} ({'fresh' if win=='fresh' else 'reused'}) & {n(r.discordOpened)} & {n(r.discordGood+r.discordBad)} & {n(r.discordReject)} & ${pct(gm)}$ \\")
    url='https://github.com/PariSa91/MOSAIC-Reproducibility/tree/main/automated-studies/round-15-2026-12-29'
    tex=rf"""\clearpage
\subsection{{Reuse evidence after committed evictions (Round 15)}}
\label{{sec:mosaic-round15-paired-admission}}
Round 14 showed that score adjustments can change the committed victim even when the preliminary nominee stays fixed. We test a controller that opens a comparison when lifetime feedback changes the final victim. A demand hit on the retained shadow nominee favors the intervention. A demand return to the evicted line favors feedback-off. The first observed outcome updates a signed counter. A ticket expires after four further full-set fills or is censored when its line identity can no longer be verified. A negative counter can block an intervention, with a deterministic one-in-sixteen probe for blocked choices. The ticket rule and history representations were supplied to search.

We trained on three workload windows with two simulator sampling seeds per window. Each of three search chains evaluated nine proposals after a common starting policy. All four controllers chose the same variant, which pools evidence across contexts. Single-core ChampSim used a 512\,KiB, 16-way LLC without prefetching. The fresh evaluation uses a disjoint WRF window and a different \texttt{{streamcluster}} trace, each with three sampling seeds, one million warmup instructions and 8.8 million measured instructions per trial. IPC change on the six fresh pairs was {pct(g['vs_LRU'])}\% versus LRU, {pct(g['vs_shippp'])}\% versus SHiP++, {pct(g['vs_hawkeye'])}\% versus Hawkeye, and {pct(g['vs_R14'])}\% versus the Round 14 nomination.

On the fresh pairs the pooled controller opened {n(fresh.discordOpened.sum())} tickets. Of these, {n(fresh.discordGood.sum()+fresh.discordBad.sum())} produced a signed outcome. The controller vetoed {n(fresh.discordReject.sum())} proposed interventions. {activation} Table~\ref{{tab:mosaic-round15-paired-admission}} gives the results on each window. The counters include warmup. They describe the outcomes available through the simulator callbacks during the four-fill horizon. Sampling seeds share the same trace window per workload.

\begin{{table}}[htbp]
\centering
\small
\caption{{Online evidence and IPC for the pooled admission controller. Counts sum three sampling seeds per workload. A resolved ticket supplied a positive or negative update. IPC is the paired geometric-mean change relative to the same controller with online updates disabled.}}
\label{{tab:mosaic-round15-paired-admission}}
\begin{{tabular}}{{@{{}}lrrrr@{{}}}}
\toprule
Workload & Opened & Resolved & Vetoes & IPC (\%) \\
\midrule
{chr(10).join(tr)}
\bottomrule
\end{{tabular}}

\vspace{{2pt}}
\parbox{{\linewidth}}{{\footnotesize Functional code, workload identifiers, configuration, and run records:\\
\url{{{url}}}}}
\end{{table}}

"""
    print(tex,end="")

if __name__=="__main__":
    main()
