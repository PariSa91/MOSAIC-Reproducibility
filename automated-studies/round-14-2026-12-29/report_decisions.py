"""Tabulate same-state attribution without conflating it with IPC effects."""

from pathlib import Path

import pandas as pd

ROOT = Path(__file__).resolve().parent
COUNTERS = [
    "committed_full_fills",
    "leader_changes",
    "actual_final",
    "same_leader_changed_final",
    "changed_leader_same_final",
]
ARMS = ["raw", "gate", "prequalified", "final", "qualified"]


def main():
    paired = pd.read_csv(ROOT / "paired.csv")
    active = paired.loc[paired["status"].eq("complete") & paired["arm"].isin(ARMS)].copy()
    for col in COUNTERS:
        assert active[col].notna().all(), col
    assert (active["same_leader_changed_final"] <= active["actual_final"]).all()
    assert (active["changed_leader_same_final"] <= active["leader_changes"]).all()
    assert (active["actual_final"] <= active["committed_full_fills"]).all()
    # Raw and prequalified commits apply both downstream operators directly.
    raw = active.loc[active["arm"].eq("raw")]
    assert (raw["actual_final"] == raw["leader_changes"] +
            raw["same_leader_changed_final"] - raw["changed_leader_same_final"]).all()
    totals = active.groupby(["window", "app", "arm"], sort=False)[COUNTERS].sum().astype(int)
    totals.to_csv(ROOT / "decision-counts.csv")

    with (ROOT / "README.md").open("a") as report:
        report.write("\n## Final-victim attribution\n\n")
        report.write("| Cohort | Workload | Feedback | Full fills | Leader changes | Final changes | Same leader, different victim | Different leader, same victim |\n")
        report.write("|---|---|---|---:|---:|---:|---:|---:|\n")
        for (cohort, app, arm), row in totals.iterrows():
            counts = " | ".join(f"{value:,}" for value in row)
            report.write(f"| {cohort} | {app} | {arm} | {counts} |\n")
        report.write("\nRaw feedback can change the final victim despite an unchanged preliminary leader, and the downstream rules can also undo a leader change. The same-state shadow isolates the immediate operator choice at a fill. Independently evolving runs provide the separate IPC comparison. The counts include warmup.\n")
        a = active.loc[active["window"].eq("fresh") & active["arm"].eq("qualified")]
        n = int(a["actual_final"].gt(0).sum())
        report.write(f"\nThe final gate with evidence changed a victim on {n} of {len(a)} completed fresh workload/seed cases. The preregistered activity condition was at least two. This activity condition does not establish improved IPC.\n")
        report.write("\nThe milestone requires a gain over the matched performance-only search. Both controllers nominated the identical policy at all three seeds. The next experiment should use raw-feedback-relevant disagreement cases to design a new credit assignment on development windows, then freeze it before longer, prespecified confirmation windows.\n")
    print(totals.to_string())


if __name__ == "__main__":
    main()
