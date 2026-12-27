# Figure 14: Controller sampling and compiler recovery

![Figure 14 as shown in the manuscript](14-manuscript-figure.png)

Figure 14: Controller sampling and compiler recovery. Left: ranked replay fitness of the 72 proposal observations per arm (three seeds, 24 proposals), with temperature applied to controller candidate selection rather than language-model generation. Right: 17 paired archived initial and saved first-retry source files rebuilt using the same strict compiler harness.

## Versions
V1, V2

## Workloads
Left: omnetpp and soplex replay; right: source compilation, no workload needed.

## Configuration, measurement and selection
Three seeds; 24 proposals per seed after the initial policy; 16 candidates per proposal; eight-field grammar; replay fitness = equal-weight mean and minimum of demand-hit ratios to the initial policy on omnetpp and soplex. Freeze earliest maximum-fitness nomination. Left: greedy and softmax 0.025/0.10. Right: 17 initial and 17 first-retry sources, CRC2 harness g++ -O2 -std=c++11; paired conditional sample.

## Reproduction

Rank proposals from replacement-r04/proposals.csv and count status in compile/results.csv.

[Repository reproduction instructions](../README.md).

## Available measurement records and source

The files below are unchanged copies of the available records. The original relative paths are listed to support restoring the original source tree before running scripts.

| Original relative path | View file on GitHub |
|---|---|
| `records/replacement-r04/compile/results.csv` | [results.csv](14--records--replacement-r04--compile--results.csv) |
| `records/replacement-r04/proposals.csv` | [proposals.csv](14--records--replacement-r04--proposals.csv) |
| `records/replacement-r05/sensitivity-compile.pdf` | [sensitivity-compile.pdf](14--records--replacement-r05--sensitivity-compile.pdf) |

