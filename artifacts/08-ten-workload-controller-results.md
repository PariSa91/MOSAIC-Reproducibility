# Figure 8: Ten-program full ChampSim comparison

![Figure 8 as shown in the manuscript](08-manuscript-figure.png)

Figure 8: Full ChampSim IPC change and total LLC hit-rate change relative to LRU across ten programs. Each controller point uses all three frozen nominations. The SHiP++ and Hawkeye ports run under the same cache configuration.

## Versions
V1

## Workloads
omnetpp, soplex, bzip2, gobmk, hmmer, lbm, mcf, milc, namd, zeusmp

## Configuration, measurement and selection
Three seeds; 24 proposals per seed after the initial policy; 16 candidates per proposal; eight-field grammar; replay fitness = equal-weight mean and minimum of demand-hit ratios to the initial policy on omnetpp and soplex. Freeze earliest maximum-fitness nomination. Single core, 512 KiB 16-way LLC, no prefetching; 100k warmup / 850k measured instructions. All 19 distinct fixed nominees and three references on ten programs (220 simulations); matched LRU, SHiP++, Hawkeye and controller arms.

## Reproduction

Use replacement-r05/paired.csv and replacement-counters.csv with original analyze.py.

[Repository reproduction instructions](../README.md).

## Available measurement records and source

The files below are unchanged copies of the available records. The original relative paths are listed to support restoring the original source tree before running scripts.

| Original relative path | View file on GitHub |
|---|---|
| `records/replacement-r05/analyze.py` | [analyze.py](08--records--replacement-r05--analyze.py) |
| `records/replacement-r05/paired.csv` | [paired.csv](08--records--replacement-r05--paired.csv) |
| `records/replacement-r05/replacement-counters.csv` | [replacement-counters.csv](08--records--replacement-r05--replacement-counters.csv) |
| `records/replacement-r05/summary.csv` | [summary.csv](08--records--replacement-r05--summary.csv) |
| `records/replacement-r05/ten-workloads.pdf` | [ten-workloads.pdf](08--records--replacement-r05--ten-workloads.pdf) |

