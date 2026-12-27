# Figure 7: Seven controller configurations

![Figure 7 as shown in the manuscript](07-manuscript-figure.png)

Figure 7: Search progress under seven controller configurations. At each proposal, the ordinate is the mean across the three seeds of the highest replay fitness observed up to that proposal. This objective is computed from recorded demand-hit counts, not estimated IPC.

## Versions
V1

## Workloads
Search: omnetpp and soplex. Full-simulator checks: lbm, mcf, milc.

## Configuration, measurement and selection
Three seeds; 24 proposals per seed after the initial policy; 16 candidates per proposal; eight-field grammar; replay fitness = equal-weight mean and minimum of demand-hit ratios to the initial policy on omnetpp and soplex. Freeze earliest maximum-fitness nomination. Full checks: 66 distinct runs, 512 KiB, 16-way LLC, single core, prefetcher disabled, 200k warmup and 2.2M measured.

## Reproduction

Use recorded trajectories.csv and proposals.csv; replacement-r04/analyze.py is original analysis.

[Repository reproduction instructions](../README.md).

## Available measurement records and source

The files below are unchanged copies of the available records. The original relative paths are listed to support restoring the original source tree before running scripts.

| Original relative path | View file on GitHub |
|---|---|
| `records/replacement-r04/all-counters.csv` | [all-counters.csv](07--records--replacement-r04--all-counters.csv) |
| `records/replacement-r04/analyze.py` | [analyze.py](07--records--replacement-r04--analyze.py) |
| `records/replacement-r04/proposals.csv` | [proposals.csv](07--records--replacement-r04--proposals.csv) |
| `records/replacement-r04/replacement-trajectories.pdf` | [replacement-trajectories.pdf](07--records--replacement-r04--replacement-trajectories.pdf) |
| `records/replacement-r04/trajectories.csv` | [trajectories.csv](07--records--replacement-r04--trajectories.csv) |

