# Figure 5: V2 idea-overlap trajectories, 25 iterations

![Figure 5 as shown in the manuscript](05-manuscript-figure.png)

Figure 5: Eviction rules over 25 search iterations. MOSAIC V0 (grey diamonds) uses embedding distance for crossover. MOSAIC V2 (red circles) scores the novelty of each idea. Panels show (a) the largest overlap with LRU, SHiP++ or Hawkeye, (b) overlap with the closest published policy identified by the model and (c) novelty. Lines show the mean across three runs at each iteration. Shading spans the three runs.

## Versions
V0, V2

## Workloads
Search omnetpp only; selected IPC checks omnetpp, mcf, soplex, bzip2.

## Configuration, measurement and selection
3 runs per method × 25 iterations; reviewer ratings of the code, overlap with LRU/SHiP++/Hawkeye and nearest published policy; full ChampSim selected checks 2 MiB 16-way LLC, no prefetcher, single core, 2M warmup, 8M measured instructions.

## Reproduction

Extract V3/V4 archive; run repro/plot.py with its original recorded scores.

[Repository reproduction instructions](../README.md).

## Available measurement records and source

The files below are unchanged copies of the available records. The original relative paths are listed to support restoring the original source tree before running scripts.

| Original relative path | View file on GitHub |
|---|---|
| `records/repro/out/figure2_measured.pdf` | [figure2_measured.pdf](05--records--repro--out--figure2_measured.pdf) |
| `records/repro/out/mosaic_figure2_report.md` | [mosaic_figure2_report.md](05--records--repro--out--mosaic_figure2_report.md) |
| `records/repro/out/scores.csv` | [scores.csv](05--records--repro--out--scores.csv) |
| `records/repro/plot.py` | [plot.py](05--records--repro--plot.py) |

