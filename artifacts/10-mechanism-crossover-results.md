# Figure 10: Replay crossover comparison

![Figure 10 as shown in the manuscript](10-manuscript-figure.png)

Figure 10: Distribution of child-minus-parent replay fitness and mechanism distance to the parent across legal recombinations. Both donor-selection rules use the same archived prefixes and recombination masks.

## Versions
V1

## Workloads
omnetpp and soplex replay streams.

## Configuration, measurement and selection
Three seeds; 24 proposals per seed after the initial policy; 16 candidates per proposal; eight-field grammar; replay fitness = equal-weight mean and minimum of demand-hit ratios to the initial policy on omnetpp and soplex. Freeze earliest maximum-fitness nomination. Three chains × 17 prefixes × four masks (204 attempted combinations per strategy); 179 and 193 legal children respectively; illegal combos not scored.

## Reproduction

Use replacement-r05/cross-counts.csv and cross-summary.csv; replay_followup.py preserves procedure.

[Repository reproduction instructions](../README.md).

## Available measurement records and source

The files below are unchanged copies of the available records. The original relative paths are listed to support restoring the original source tree before running scripts.

| Original relative path | View file on GitHub |
|---|---|
| `records/replacement-r05/cross-counts.csv` | [cross-counts.csv](10--records--replacement-r05--cross-counts.csv) |
| `records/replacement-r05/cross-summary.csv` | [cross-summary.csv](10--records--replacement-r05--cross-summary.csv) |
| `records/replacement-r05/crossover.pdf` | [crossover.pdf](10--records--replacement-r05--crossover.pdf) |
| `records/replacement-r05/replay_followup.py` | [replay_followup.py](10--records--replacement-r05--replay_followup.py) |

