# Figure 17: Next-line and PC-stride prefetch IPC

![Figure 17 as shown in the manuscript](17-manuscript-figure.png)

Figure 17: IPC improvement relative to no prefetch for stock next-line and the frozen PC-stride configuration. Results include every evaluated workload and both search prefixes.

## Versions
V0

## Workloads
omnetpp, soplex, bzip2, gobmk, hmmer, lbm, mcf, milc, namd, zeusmp

## Configuration, measurement and selection
Same frozen stride configuration as Figure 16; 30 ChampSim cases, native LRU, L2 prefetch disabled, 100k warmup / 850k measured. Compare no-prefetch and next-line.

## Reproduction

Use replacement-r05/prefetch.py and prefetch-counters.csv, prefetch-gains.csv.

[Repository reproduction instructions](../README.md).

## Available measurement records and source

The files below are unchanged copies of the available records. The original relative paths are listed to support restoring the original source tree before running scripts.

| Original relative path | View file on GitHub |
|---|---|
| `records/replacement-r05/prefetch-counters.csv` | [prefetch-counters.csv](17--records--replacement-r05--prefetch-counters.csv) |
| `records/replacement-r05/prefetch-gains.csv` | [prefetch-gains.csv](17--records--replacement-r05--prefetch-gains.csv) |
| `records/replacement-r05/prefetch.pdf` | [prefetch.pdf](17--records--replacement-r05--prefetch.pdf) |
| `records/replacement-r05/prefetch.py` | [prefetch.py](17--records--replacement-r05--prefetch.py) |

