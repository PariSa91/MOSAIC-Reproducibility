# Figure 12: V5/V6 full ChampSim IPC

![Figure 12 as shown in the manuscript](12-manuscript-figure.png)

Figure 12: Full ChampSim IPC comparisons for V5 (opponent-specific feedback) and V6 (the supplied streaming-eviction extension). Each point is the geometric-mean IPC ratio, expressed as a percentage change, relative to the named reference under the corresponding configuration. Both panels use a 512 KiB LLC, three search seeds and the trace windows described in the methodology above. V6 was evaluated after analysing V5; its positive gain over LRU does not establish an independent novelty or search advantage.

## Versions
V5, V6

## Workloads
Search: omnetpp and soplex. SPEC evaluation: lbm, mcf, milc, zeusmp, namd. Athena: Ligra CF, PageRankDelta, PARSEC fluidanimate.

## Configuration, measurement and selection
Three fixed seeds 5021–5023; 47 proposals per arm, 16 shared candidates per step, 564 total proposals. 512 KiB 16-way LLC, no prefetcher, one core; SPEC offset 18M, warmup 200k / measure 2.2M; Athena offset 10M, warmup 100k / measure 1.1M. 184 primary + 40 streaming + 32 isolation runs. V6 is exploratory (32 consecutive fills without a hit triggers evict-most-recently-inserted).

## Reproduction

Use round04/counters.csv, follow/counters.csv, isolate/counters.csv; archived ratio and summary tables. Run python reproduce.py from this folder to re-render both panels; original round04 analysis.py and follow/isolate stats.py give the full log-processing procedure.

[Repository reproduction instructions](../README.md).

## Available measurement records and source

The files below are unchanged copies of the available records. The original relative paths are listed to support restoring the original source tree before running scripts.

| Original relative path | View file on GitHub |
|---|---|
| `data.csv` | [data.csv](12--data.csv) |
| `figure.pdf` | [figure.pdf](12--figure.pdf) |
| `records/round04/PLAN.md` | [PLAN.md](12--records--round04--PLAN.md) |
| `records/round04/RESULTS.md` | [RESULTS.md](12--records--round04--RESULTS.md) |
| `records/round04/analysis.py` | [analysis.py](12--records--round04--analysis.py) |
| `records/round04/by-seed.csv` | [by-seed.csv](12--records--round04--by-seed.csv) |
| `records/round04/by-workload.csv` | [by-workload.csv](12--records--round04--by-workload.csv) |
| `records/round04/counters.csv` | [counters.csv](12--records--round04--counters.csv) |
| `records/round04/follow/counters.csv` | [counters.csv](12--records--round04--follow--counters.csv) |
| `records/round04/follow/ratios.csv` | [ratios.csv](12--records--round04--follow--ratios.csv) |
| `records/round04/follow/stats.py` | [stats.py](12--records--round04--follow--stats.py) |
| `records/round04/follow/summary.csv` | [summary.csv](12--records--round04--follow--summary.csv) |
| `records/round04/isolate/counters.csv` | [counters.csv](12--records--round04--isolate--counters.csv) |
| `records/round04/isolate/ratios.csv` | [ratios.csv](12--records--round04--isolate--ratios.csv) |
| `records/round04/isolate/stats.py` | [stats.py](12--records--round04--isolate--stats.py) |
| `records/round04/isolate/summary.csv` | [summary.csv](12--records--round04--isolate--summary.csv) |
| `records/round04/job-plan.json` | [job-plan.json](12--records--round04--job-plan.json) |
| `records/round04/ratios.csv` | [ratios.csv](12--records--round04--ratios.csv) |
| `records/round04/selected.csv` | [selected.csv](12--records--round04--selected.csv) |
| `records/round04/summary.csv` | [summary.csv](12--records--round04--summary.csv) |
| `reproduce.py` | [reproduce.py](12--reproduce.py) |

