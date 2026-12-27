# Figure 4: Four held-out SPEC workload hit rates

![Figure 4 as shown in the manuscript](04-manuscript-figure.png)

Figure 4: Total LLC hit rates on four held-out SPEC2006 workloads. The filled point is mean anchor hit rate on omnetpp; the four open markers identify the respective targets. ∆is the mean target minus paired anchor rate, in percentage points. MOSAIC combines V2 with adaptive reuse-aware eviction; the other plotted policies are unmodified. The vertical line marks the four-target LRU mean.

## Versions
V2

## Workloads
omnetpp (anchor); bzip2, hmmer, soplex, gobmk (four held-out targets); training uses anchor and three non-targets per fold.

## Configuration, measurement and selection
Single core, 512 KiB 16-way LLC, 64-byte lines, no prefetching. Three nominations per fold, chosen on window A replay; frozen for window D simulation (1M warmup / 5.9M measured instructions); 147 distinct cases, including 40 reverified cases. The adaptive reuse-aware rule is added to V2; original baselines are unmodified in plotted comparison, with matched-rule controls in the records.

## Reproduction

Same transfer data as Figure 1; chart uses per-target means rather than a single held-out mean.

[Repository reproduction instructions](../README.md).

The first and fourth figures share the same measurement records; see also [Figure 1](01-v2-transfer-overlap-results.md).

## Available measurement records and source

The files below are unchanged copies of the available records. The original relative paths are listed to support restoring the original source tree before running scripts.

| Original relative path | View file on GitHub |
|---|---|
| `records/transfer/MOSAIC-Trend-Study/core/results/native512.csv` | [native512.csv](01--records--transfer--MOSAIC-Trend-Study--core--results--native512.csv) |
| `records/transfer/MOSAIC-Trend-Study/follow/counters.csv` | [counters.csv](01--records--transfer--MOSAIC-Trend-Study--follow--counters.csv) |
| `records/transfer/MOSAIC-Trend-Study/follow/paired.csv` | [paired.csv](01--records--transfer--MOSAIC-Trend-Study--follow--paired.csv) |
| `records/transfer/MOSAIC-Trend-Study/v2/late_similarity.csv` | [late_similarity.csv](01--records--transfer--MOSAIC-Trend-Study--v2--late_similarity.csv) |
| `records/transfer/plot_mosaic_figures.py` | [plot_mosaic_figures.py](01--records--transfer--plot_mosaic_figures.py) |
| `records/transfer/plot_mosaic_publication.py` | [plot_mosaic_publication.py](01--records--transfer--plot_mosaic_publication.py) |

