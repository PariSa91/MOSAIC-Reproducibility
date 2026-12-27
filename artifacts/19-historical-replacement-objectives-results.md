# Figure 19: Historical reward-objective searches

![Figure 19 as shown in the manuscript](19-manuscript-figure.png)

Figure 19: Cache-replacement searches optimising, from left to right, total hit rate, load hit rate, RFO hit rate and IPC. Points show individual evaluations, solid lines track the best value observed so far and dashed lines mark the baselines. The total hit rate panel shows 270 of 275 evaluations. The five omitted values at iterations 8, 15, 205, 214 and 222 were 1.37%, 2.79%, 6.63%, 0.94% and 0.94%, respectively.*

## Versions
V0

## Workloads
Total-hit and IPC runs: astar, lbm, mcf, milc, omnetpp, one SimPoint each. Load and RFO exact workload lists not recovered.

## Configuration, measurement and selection
Four reward signals; archival run plots; total-hit partial provenance check only, five omitted low observations explicitly described in caption.

## Reproduction

Partial provenance table; other per-iteration logs not recovered.

[Repository reproduction instructions](../README.md).

## Available measurement records and source

The files below are unchanged copies of the available records. The original relative paths are listed to support restoring the original source tree before running scripts.

| Original relative path | View file on GitHub |
|---|---|
| `records/versions/provenance/hit-rate-check.csv` | [hit-rate-check.csv](19--records--versions--provenance--hit-rate-check.csv) |

