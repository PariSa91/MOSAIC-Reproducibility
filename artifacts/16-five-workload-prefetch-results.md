# Figure 16: Five-window prefetch transfer

![Figure 16 as shown in the manuscript](16-manuscript-figure.png)

Figure 16: Measured L1D prefetching transfer on five evaluation windows. Each bar is computed from regionof-interest instructions and cycles relative to the same no-prefetch run. The selected stride configuration was nominated using only the two search windows.

## Versions
V0

## Workloads
Search omnetpp and soplex; evaluation lbm, mcf, milc, zeusmp, namd.

## Configuration, measurement and selection
Single core, LRU, 512 KiB LLC, no L2 prefetcher; 256-entry PC-stride table; tune degree 1/2/4, confidence 1/2/3 on 100k warmup / 850k measured. Frozen degree=4, confidence=1; evaluation 200k warmup / 2.2M measured.

## Reproduction

Use replacement-r04/prefetch-summary.csv and counter/log records; original analyze.py.

[Repository reproduction instructions](../README.md).

## Available measurement records and source

The files below are unchanged copies of the available records. The original relative paths are listed to support restoring the original source tree before running scripts.

| Original relative path | View file on GitHub |
|---|---|
| `records/replacement-r04/all-counters.csv` | [all-counters.csv](16--records--replacement-r04--all-counters.csv) |
| `records/replacement-r04/prefetch-summary.csv` | [prefetch-summary.csv](16--records--replacement-r04--prefetch-summary.csv) |
| `records/replacement-r04/prefetch-training-summary.csv` | [prefetch-training-summary.csv](16--records--replacement-r04--prefetch-training-summary.csv) |
| `records/replacement-r04/prefetch-transfer.pdf` | [prefetch-transfer.pdf](16--records--replacement-r04--prefetch-transfer.pdf) |

