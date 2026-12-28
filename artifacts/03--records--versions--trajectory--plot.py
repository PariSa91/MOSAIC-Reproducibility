"""Rebuild MOSAIC Figure 3 and its per-run supplement from the replay records.

Run next to the 03--records--versions--trajectory--measurements.csv release
file or in the original versions/trajectory directory. Requires Matplotlib.
"""
import csv
import json
import math
from pathlib import Path
import statistics as st

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.ticker import NullLocator

D = Path(__file__).resolve().parent
PREFIX = "03--records--versions--trajectory--"
# Keep archived keys, run IDs, point order and color assignments unchanged.
LABELS = {
    "Random": "Random Search",
    "Local": "Local Search",
    "Archive": "MOSAIC-Archive",
    "MOSAIC": "MOSAIC-V1",
    "Split": "MOSAIC-Split",
    "Archive+lease": "MOSAIC-Archive-L",
    "Split+lease": "MOSAIC-Split-L",
}
arms = list(LABELS)
seeds = [10427, 20549, 30661, 40787, 50891, 60937]
xs = list(range(1, 276))
# Frozen LRU reference in config.json and search.py, metadata(): 82 + 7 + 10088.
n = 33662
lru_hits = 10177
lru = 100 * lru_hits / n


def read_rows(path):
    with path.open(newline="", encoding="utf-8") as f:
        yield from csv.DictReader(f)


def load_hits():
    """Recompute every running maximum. Check the archived profiles if present."""
    flat = D / (PREFIX + "measurements.csv")
    source = flat if flat.is_file() else D / "measurements.csv"
    profiles = D / "profiles.csv"
    if not source.is_file() and not profiles.is_file():
        raise FileNotFoundError(f"Expected {flat.name}, measurements.csv or profiles.csv")
    config = D / "config.json"
    if config.is_file() and not flat.is_file():
        cfg = json.loads(config.read_text(encoding="utf-8"))
        if (cfg["accesses"], cfg["lru"]["hits"], cfg["seeds"]) != (n, lru_hits, seeds):
            raise ValueError("Inconsistent replay configuration")

    runs = {(arm, seed): [] for arm in arms for seed in seeds}
    if source.is_file():
        for r in read_rows(source):
            key = r["arm"], int(r["seed"])
            values = runs[key]
            step = int(r["step"])
            if step != len(values) + 1 or int(r["total_accesses"]) != n:
                raise ValueError(f"Unexpected evaluation or denominator for {key} at {step}")
            best = max(values[-1] if values else 0, int(r["total_hits"]))
            if best != int(r["best_hits"]):
                raise ValueError(f"Running maximum mismatch for {key} at {step}")
            values.append(best)

    if profiles.is_file() and not flat.is_file():
        archived = {key: [] for key in runs}
        for r in read_rows(profiles):
            for seed in seeds:
                values = archived[r["arm"], seed]
                if int(r["step"]) != len(values) + 1:
                    raise ValueError("Unexpected step in profiles.csv")
                values.append(int(r[f"seed_{seed}_hits"]))
        if source.is_file() and runs != archived:
            raise ValueError("Measurements and archived profiles disagree")
        runs = archived

    for key, values in runs.items():
        if len(values) != len(xs) or values[0] != 4742 or values != sorted(values):
            raise ValueError(f"Incomplete or invalid replay history for {key}")
    return runs


hits = load_hits()
tracks = {arm: [[100 * count / n for count in hits[arm, seed]]
                for seed in seeds] for arm in arms}
means = {arm: list(map(st.mean, zip(*tracks[arm]))) for arm in arms}
summary = D / (PREFIX + "summary.csv" if (D / (PREFIX + "measurements.csv")).is_file()
               else "summary.csv")
if summary.is_file():
    final = {r["arm"]: float(r["mean_best_pct"]) for r in read_rows(summary)}
    if final.keys() != LABELS.keys() or any(
        not math.isclose(means[k][-1], final[k], rel_tol=0, abs_tol=1e-10) for k in arms
    ):
        raise ValueError("Final mean disagrees with the archived summary")

colors = ["#695C4B", "#62778A", "#235A97", "#933B70", "#238541", "#C24B1F", "#006C76"]
styles = [(0, (1, 1.2)), (0, (3, 1.5)), (0, (6, 1.2)), "-", (0, (4, 1, 1, 1)), (0, (2, 1)), "-"]
ink, grid = "#1D2B33", "#DEE3E6"
plt.rcParams.update({
    "pdf.fonttype": 42, "font.family": ["Liberation Serif", "DejaVu Serif"],
    "font.size": 8.25, "xtick.labelsize": 7.4, "ytick.labelsize": 7.6,
    "text.color": ink, "axes.labelcolor": ink, "xtick.color": ink, "ytick.color": ink,
    "axes.spines.top": False, "axes.spines.right": False,
    "axes.edgecolor": "#AAB6BC", "axes.linewidth": .5,
})


def axes(ax):
    ax.set_axisbelow(True)
    ax.tick_params(length=0, pad=2)
    ax.grid(axis="x", color=grid, lw=.4)


def trajectory(ax):
    axes(ax)
    ax.set_xscale("log")
    ax.set_xlim(.975, 290)
    ax.set_ylim(13.25, 31.45)
    ticks = [1, 2, 5, 10, 25, 50, 100, 275]
    ax.set_xticks(ticks, [str(k) for k in ticks])
    ax.xaxis.set_minor_locator(NullLocator())
    ax.set_yticks([14, 18, 22, 26, 30])
    ax.grid(axis="y", color=grid, lw=.4)
    ax.axhline(lru, color=ink, ls=(0, (4, 2)), linewidth=.85, zorder=3)


def pack(values, scale):
    # Stack nearby endpoints vertically. Each horizontal coordinate is exact.
    groups = []
    for value in sorted(values):
        if not groups or value - groups[-1][-1] > scale:
            groups.append([])
        groups[-1].append(value)
    for cluster in groups:
        for i, value in enumerate(cluster):
            yield value, (i - (len(cluster) - 1) / 2) * .154


fig = plt.figure(figsize=(5.5, 2.2))
a = fig.add_axes([.077, .172, .378, .687])
b = fig.add_axes([.699, .172, .228, .687])
trajectory(a)
axes(b)
a.set_title("(a) Mean best hit rate", fontsize=9.5, weight="bold", pad=10)
a.set_xlabel("Policy evaluation (log scale)", labelpad=2)
a.set_ylabel("Total LLC hit rate (%)", labelpad=1)
b.set_title("(b) Hit rate at evaluation 275", fontsize=9.5, weight="bold", pad=10, x=.20)
b.set_ylim(6.5, -.5)
b.set_xlim(30.201, 30.533)
b.set_xticks([30.23, 30.32, 30.41, 30.50])
b.set_yticks([])
b.spines["left"].set_visible(False)
b.set_xlabel("Total LLC hit rate (%)", labelpad=2)
b.axvline(lru, color=ink, ls=(0, (4, 2)), linewidth=.8, zorder=2)
for i, k in enumerate(arms):
    a.step(xs, means[k], where="post", color=colors[i], linewidth=1.1, ls=styles[i], zorder=2.6)
    if i % 2 == 0:
        b.axhspan(i - .5, i + .5, color="#F1F4F5", linewidth=0, zorder=0)
    b.text(-.045, i, LABELS[k], ha="right", va="center", fontsize=7.8,
           color=colors[i], transform=b.get_yaxis_transform())
    b.plot([-.995, -.835], [i, i], transform=b.get_yaxis_transform(), color=colors[i],
           ls=styles[i], lw=1.2, clip_on=False)
    vals = [tr[-1] for tr in tracks[k]]
    b.hlines(i, min(vals), max(vals), lw=.8, color=colors[i], alpha=.6)
    for x, j in pack(vals, .011):
        b.plot(x, i + j, "o", color=colors[i], ms=2.05, mew=.2)
    b.text(1.03, i, f"{st.mean(vals):.3f}", ha="left", va="center", fontsize=8,
           transform=b.get_yaxis_transform())
b.text(1.135, 1.02, "Mean", transform=b.transAxes, ha="center", fontsize=7.3)
b.text((lru - 30.201) / .332, 1.02, "LRU", transform=b.transAxes, ha="center", fontsize=7.3)
a.text(.79, .827, f"LRU {lru:.3f}%", ha="center", transform=a.transAxes, fontsize=7.5)
a.plot(1, means[arms[0]][0], "o", color=ink, ms=2.8, zorder=6)
a.text(.52, .046, f"Initial {means[arms[0]][0]:.3f}%", ha="center", transform=a.transAxes, fontsize=7.5)
fig.savefig(D / "trajectory.pdf")
fig.savefig(D / "03-manuscript-figure.png", dpi=400)

fig, axs = plt.subplots(4, 2, figsize=(7.6, 8.1))
fig.subplots_adjust(hspace=.54, wspace=.19, left=.085, right=.98, bottom=.069, top=.93)
for j, (k, ax) in enumerate(zip(arms, axs.flat)):
    trajectory(ax)
    for tr in tracks[k]:
        ax.step(xs, tr, where="post", lw=.7, alpha=.48, color=colors[j])
    ax.step(xs, means[k], where="post", color=ink, lw=1.5)
    ax.set_title(f"{LABELS[k]}     /     final mean {means[k][-1]:.3f}%",
                 fontsize=10, weight="bold", color=colors[j])
axs[-1, -1].axis("off")
axs[-1, -1].text(
    .04, .9,
    "Each colored step curve is one complete run.\n"
    "The solid dark curve averages all six runs.\n"
    f"The dashed line marks LRU ({lru:.3f}%).\n\n"
    "All 42 runs start at 4,742 hits on the same\n"
    "33,662 replay events, including writebacks.\n"
    "IPC is measured separately in ChampSim.",
    fontsize=10, va="top", linespacing=1.32,
)
fig.suptitle("Best total LLC hit rate on the fixed omnetpp stream", weight="bold", fontsize=14, y=.99)
fig.supylabel("Hit rate (%)", fontsize=11, x=.012)
fig.supxlabel("Policy evaluation (log scale)", fontsize=11, y=.017)
fig.savefig(D / "all-trajectories.pdf")
