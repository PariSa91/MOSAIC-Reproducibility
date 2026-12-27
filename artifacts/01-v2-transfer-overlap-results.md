# Figure 1: Reviewer overlap and four-workload transfer

![Figure 1 as shown in the manuscript](01-manuscript-figure.png)

Figure 1: Idea overlap and total LLC hit rate in the four-fold transfer experiment. (a) Mean reviewer-assessed overlap with the nearest published mechanism for selected base policies, before applying the reuse-aware eviction rule. Bars span the three run means. (b) Mean measured LLC hit rate on the omnetpp anchor (filled) and four held-out targets (open). MOSAIC denotes V2 with adaptive reuse-aware eviction; the other searches use their unmodified policies. See §5.2 for matched-rule comparisons.

## Versions
V2

## Workloads
omnetpp (anchor); bzip2, hmmer, soplex, gobmk (four held-out targets); training uses anchor and three non-targets per fold.

## Configuration, measurement and selection
Single core, 512 KiB 16-way LLC, 64-byte lines, no prefetching. Three nominations per fold, chosen on window A replay; frozen for window D simulation (1M warmup / 5.9M measured instructions); 147 distinct cases, including 40 reverified cases. The adaptive reuse-aware rule is added to V2; original baselines are unmodified in plotted comparison, with matched-rule controls in the records. Reviewer overlap describes selected base policies before adaptive eviction.

## Reproduction

Recorded data and original plotting scripts in transfer bundle.

[Repository reproduction instructions](../README.md).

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

