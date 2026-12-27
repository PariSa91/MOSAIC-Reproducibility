# Figure 3: Fixed omnetpp trace replay trajectory

![Figure 3 as shown in the manuscript](03-manuscript-figure.png)

Figure 3: Best total LLC hit rate so far at each evaluation of the V1 search variants on a fixed omnetpp request stream. (a) Mean running maximum over six runs per rule on a logarithmic iteration axis. (b) All six final maxima and their mean for each rule. Every run began with 4,742/33,662 hits (14.09%). Appendix C.1 gives the search rules and ChampSim results.

## Versions
V1

## Workloads
471.omnetpp-188B, frozen stream with 33,662 LLC requests.

## Configuration, measurement and selection
512 KiB LRU capture; 42 searches, six runs per rule, 275 evaluations including initial policy. Total hits include loads, RFOs and writebacks. Replay not IPC.

## Reproduction

Extract earlier experiment and run versions/trajectory/plot.py from its experiment directory with archived measurements.

[Repository reproduction instructions](../README.md).

## Available measurement records and source

The files below are unchanged copies of the available records. The original relative paths are listed to support restoring the original source tree before running scripts.

| Original relative path | View file on GitHub |
|---|---|
| `records/versions/trajectory/measurements.csv` | [measurements.csv](03--records--versions--trajectory--measurements.csv) |
| `records/versions/trajectory/plot.py` | [plot.py](03--records--versions--trajectory--plot.py) |
| `records/versions/trajectory/search.py` | [search.py](03--records--versions--trajectory--search.py) |
| `records/versions/trajectory/summary.csv` | [summary.csv](03--records--versions--trajectory--summary.csv) |

