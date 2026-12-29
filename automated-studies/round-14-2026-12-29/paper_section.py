"""Render the additive manuscript section from the final checked records."""
import argparse
import sys
from pathlib import Path

import pandas as pd

ROOT = Path(__file__).resolve().parent
URL = ("https://github.com/PariSa91/MOSAIC-Reproducibility/"
       "tree/main/automated-studies/round-14-2026-12-29")


def main():
    args = argparse.ArgumentParser()
    args.add_argument("--output", type=Path)
    opts = args.parse_args()
    aggregate = pd.read_csv(ROOT / "aggregate.csv").set_index(["window", "arm"])
    paired = pd.read_csv(ROOT / "paired.csv").query("status == 'complete'")
    diag = pd.read_csv(ROOT / "diagnostic-pairs.csv").query("status == 'complete'")
    raw = paired.query("arm == 'raw'")
    fresh = paired.query("window == 'fresh' and arm == 'qualified'")
    no_feedback = aggregate.loc[("fresh", "MOSAIC")]
    workload = pd.read_csv(ROOT / "by-workload.csv").set_index(["window", "app", "arm"])
    astar = workload.loc[("fresh", "astar", "MOSAIC"),"ratio_LRU"]
    gobmk = workload.loc[("fresh", "gobmk", "MOSAIC"),"ratio_LRU"]
    verify = (ROOT / "validation.log").read_text()

    assert "parity with Round 13" in verify
    assert len(fresh) == 6 and no_feedback["completed"] == 6
    assert abs(no_feedback["ratio_Control"]) < 1e-9
    assert raw.loc[raw["window"].eq("fresh"),"app"].nunique() == 2

    rows = []
    for code, label in [
        ("off","Feedback off"),
        ("raw","Unrestricted feedback"),
        ("gate","Permanent evidence gate"),
        ("prequalified","Preliminary gate with evidence (Round 13)"),
        ("final","Final-victim margin"),
        ("qualified","Final-victim margin with evidence"),
    ]:
        values = diag.loc[diag["arm"].eq(code),"delta_ipc_pct"]
        assert len(values) == 5
        eligible = aggregate.loc[("fresh",code),"ratio_off"]
        n = int(values.lt(-10).sum())
        rows.append(rf"{label} & {n}/5 & ${values.min():+.3f}$ & ${eligible:+.3f}$ \\")

    cnt = (raw["leader_changes"].sum(),raw["actual_final"].sum(),
           raw["same_leader_changed_final"].sum(),raw["changed_leader_same_final"].sum())
    lead, actual, overlooked, undone = (f"{int(x):,}".replace(",",r"\,") for x in cnt)
    ablated = int(fresh["actual_final"].gt(0).sum())
    out = rf"""\clearpage
\subsection{{Measuring feedback at the final eviction decision (Round 14)}}
\label{{sec:mosaic-round14-final-victim}}
The Round 13 gate examines the highest-scoring way before the signature duel and the writeback-queue rule. To test whether that way accounts for the eviction decisions changed by feedback, we project the final victim twice at each full-set fill, with feedback scores enabled and disabled, holding the resident state and downstream rules fixed. We also test a gate that permits a change only within a margin of 3,072 baseline score units, optionally requiring positive reuse evidence for the victim selected with feedback disabled. A rejected change restores the feedback-off scores. The simulator checks that the projected victim agrees with the committed decision whenever the final gate is active.

We compare three seeds of nine proposals after a shared starting policy, with two simulator seeds on each of three training workloads. A common proposal menu and selection rule support comparisons with performance-only, nearest-neighbor and uniform search. All runs use single-core ChampSim with a 512\,KiB, 16-way LLC and prefetching disabled. The six fresh workload--seed pairs use one window each of \texttt{{astar}} and \texttt{{gobmk}}, with 500,000 warmup and 4.4 million measured instructions per run. The reused windows use \texttt{{mcf\_s}} and \texttt{{bwaves\_s}}.

Over the fresh and reused test windows, unrestricted feedback changed the preliminary leader on {lead} fills and the final victim on {actual}. The final victim changed on {overlooked} fills with an unchanged leader, and the leader changed on {undone} fills with an unchanged victim. These counts include warmup and compare choices from the same resident state. IPC compares separate full simulations. The final margin with evidence changed a victim in {ablated} of six fresh workload--seed pairs.

MOSAIC and the matched performance-only search selected the same feedback-disabled policy in all three chains. Its geometric-mean IPC change on the fresh pairs was {no_feedback["ratio_LRU"]:+.3f}\% versus LRU ({astar:+.2f}\% on \texttt{{astar}}, {gobmk:+.2f}\% on \texttt{{gobmk}}), {no_feedback["ratio_shippp"]:+.3f}\% versus SHiP++, and {no_feedback["ratio_hawkeye"]:+.3f}\% versus Hawkeye. The gates were supplied to the search. Table~\ref{{tab:mosaic-round14-final-victim}} quantifies how they affect the downside of feedback on a reused workload.

\begin{{table}}[htbp]
\centering
\small
\caption{{IPC change for feedback variants of the selected parent. The first two columns after the policy summarize five sampling seeds on the reused \texttt{{mcf\_s}} window. The final column is the geometric-mean IPC change over six fresh workload--seed pairs. Every comparison uses the same parent with feedback disabled.}}
\label{{tab:mosaic-round14-final-victim}}
\begin{{tabular}}{{lrrr}}
\toprule
Feedback variant & Reused loss $>10\%$ & Reused worst (\%) & Fresh change (\%) \\
\midrule
{chr(10).join(rows)}
\bottomrule
\end{{tabular}}

\vspace{{2pt}}
\parbox{{\linewidth}}{{\footnotesize Functional code, workload identifiers, configuration, and run records:\\
\url{{{URL}}}}}
\end{{table}}

"""
    if opts.output:
        opts.output.write_text(out)
    else:
        sys.stdout.write(out)


if __name__ == "__main__":
    main()
