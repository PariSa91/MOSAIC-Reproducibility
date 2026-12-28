"""Recompute the MOSAIC V1 comparisons from the released Figure 3 files.

Run python3 artifacts/03-compare-variants.py with Python 3.10 or later.
The three CSV outputs default to the script directory. Use --input-dir
for an extracted trajectory directory, or --output-dir for a separate copy.
"""

import argparse
import csv
import math
import runpy
from collections import defaultdict
from pathlib import Path
from statistics import mean, median

HERE = Path(__file__).resolve().parent
PREFIX = "03--records--versions--trajectory--"
ARMS = {"Random": "Random", "Local": "Local", "Archive": "Archive",
        "MOSAIC": "V1", "Split": "Split", "Archive+lease": "Archive-L",
        "Split+lease": "Split-L"}
SEEDS = (10427, 20549, 30661, 40787, 50891, 60937)
LRU_HITS = 10177
WINDOWS = ("short_omnetpp", "short_soplex", "later_omnetpp")


def read(path):
    with path.open(newline="", encoding="utf-8") as handle:
        return list(csv.DictReader(handle))


def write(path, rows):
    with path.open("w", newline="", encoding="utf-8") as handle:
        out = csv.DictWriter(handle, fieldnames=list(rows[0]), lineterminator="\n")
        out.writeheader()
        out.writerows(rows)


def structural_distance(policies, language, include_lease):
    """Mean minimum Jaccard distance to the anchors and earlier proposals."""
    bits = {}

    def mask(policy):
        base, _, suffix = policy.partition("_")
        tokens = set(language["features"](base))
        if include_lease and int(suffix or 0):
            # Match extended() in extension.py for an active lease.
            tokens.update((f"delay{int(suffix)}", f"base{base[0]}-delay{int(suffix)}"))
        return sum(1 << bits.setdefault(token, len(bits)) for token in tokens)

    prior = [mask(anchor) for anchor in language["ANCHORS"]]
    prior.append(mask(policies[0]))  # Exclude the common start from the mean.
    scores = []
    for policy in policies[1:]:
        current = mask(policy)
        scores.append(min(1 - (current & p).bit_count() / (current | p).bit_count()
                          for p in prior))
        prior.append(current)
    return mean(scores)


def summarize_run(arm, seed, rows, language):
    rows.sort(key=lambda row: int(row["step"]))
    policies = [row["policy"] for row in rows]
    if ([int(row["step"]) for row in rows] != list(range(1, 276))
            or len(set(policies)) != 275 or policies[0] != language["SOURCE"]):
        raise ValueError(f"Invalid trajectory for {arm} seed {seed}")
    hits = [int(row["total_hits"]) for row in rows]
    peak = max(hits)
    index = hits.index(peak)  # Preserve the earliest policy in a tie.
    winner = rows[index]
    demand = int(winner["demand_hits"])
    wb = int(winner["writeback_hits"])
    if (peak != demand + wb or peak != int(rows[-1]["best_hits"])
            or winner["policy"] != rows[-1]["best_policy"]
            or index + 1 != int(rows[-1]["best_step"])):
        raise ValueError(f"Inconsistent winner for {arm} seed {seed}")
    result = dict(variant=ARMS[arm], arm=arm, seed=seed,
                  first_above_lru=next(i for i, n in enumerate(hits, 1) if n > LRU_HITS),
                  peak_step=index + 1, policy=winner["policy"],
                  lease_fills=int(winner["lease_fills"]),
                  total_hits=peak, demand_hits=demand, writeback_hits=wb)
    for kind in ("total", "demand", "writeback"):
        result[kind + "_hit_pct"] = 100 * result[kind + "_hits"] / int(winner[kind + "_accesses"])
    result["base_distance"] = structural_distance(policies, language, False)
    result["full_distance"] = structural_distance(policies, language, True)
    return result


def summarize_arm(arm, runs, source):
    result = dict(variant=ARMS[arm], arm=arm, runs=len(runs),
                  by_20=sum(r["first_above_lru"] <= 20 for r in runs),
                  median_first_above_lru=median(r["first_above_lru"] for r in runs))
    for field in ("total_hits", "demand_hits", "writeback_hits", "total_hit_pct",
                  "demand_hit_pct", "writeback_hit_pct", "base_distance", "full_distance"):
        result[field] = mean(row[field] for row in runs)
    for key, field in (("mean_best_hits", "total_hits"), ("mean_best_pct", "total_hit_pct"),
                       ("mean_demand_hits", "demand_hits"), ("mean_wb_hits", "writeback_hits"),
                       ("by_20", "by_20"), ("median_first_above_lru", "median_first_above_lru")):
        if not math.isclose(result[field], float(source[key]), rel_tol=1e-12):
            raise ValueError(f"Summary mismatch for {arm} in {key}")
    # ChampSim provides aggregate IPC, distinct from replay counts.
    for window in WINDOWS:
        for suffix in ("_ipc", "_ipc_gain_pct", "_total_hit_pct", "_demand_hit_pct"):
            result[window + suffix] = float(source[window + suffix])
    return result


def compare(a, b, means, runs):
    margins = [runs[a, s]["total_hits"] - runs[b, s]["total_hits"] for s in SEEDS]
    result = dict(A=ARMS[a], B=ARMS[b], wins=sum(n > 0 for n in margins),
                  ties=margins.count(0), losses=sum(n < 0 for n in margins))
    for field in ("total_hits", "demand_hits", "writeback_hits", "base_distance",
                  "short_omnetpp_ipc", "short_soplex_ipc", "later_omnetpp_ipc"):
        # Counts and rates have identical ratios on this shared request stream.
        result[field + "_change_pct"] = 100 * (means[a][field] / means[b][field] - 1)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-dir", type=Path, default=HERE)
    parser.add_argument("--output-dir", type=Path, default=HERE)
    args = parser.parse_args()
    prefix = PREFIX if (args.input_dir / (PREFIX + "measurements.csv")).exists() else ""
    language = runpy.run_path(str(args.input_dir / (prefix + "language.py")))
    summary = {r["arm"]: r for r in read(args.input_dir / (prefix + "summary.csv"))}
    groups = defaultdict(list)
    for row in read(args.input_dir / (prefix + "measurements.csv")):
        groups[row["arm"], int(row["seed"])].append(row)
    keys = [(arm, seed) for arm in ARMS for seed in SEEDS]
    if set(keys) != set(groups) or set(summary) != set(ARMS):
        raise ValueError("Expected seven searches with six paired seeds each")
    runs = {key: summarize_run(*key, groups[key], language) for key in keys}
    means = {a: summarize_arm(a, [runs[a, s] for s in SEEDS], summary[a]) for a in ARMS}
    base = ["Archive", "MOSAIC", "Split"]
    ordered = [(a, b) for i, a in enumerate(base) for b in base[:i]]
    ordered += [(a, b) for a in ("Archive+lease", "Split+lease") for b in base]
    ordered.append(("Archive+lease", "Split+lease"))
    pairs = [compare(a, b, means, runs) for a, b in ordered]
    args.output_dir.mkdir(exist_ok=True, parents=True)
    for name, rows in (("seeds", list(runs.values())), ("means", list(means.values())),
                       ("pairs", pairs)):
        write(args.output_dir / f"03-variant-{name}.csv", rows)


if __name__ == "__main__":
    main()
