# Figure 11: Operation-count and replay-fitness limits

![Figure 11 as shown in the manuscript](11-manuscript-figure.png)

Figure 11: Paired operation-count and replay-fitness measurements for limits on feedback records and alternative victims. Each capped setting is compared with unconstrained selection on exactly the same eligible menus.

## Versions
V1

## Workloads
omnetpp and soplex replay streams.

## Configuration, measurement and selection
72 frozen menus (three chains × 24); caps (32,4), (16,3), (4,1), (0,0) for records, representatives; compare only matched eligible menus. Replay results and operation counts, not hardware power/area.

## Reproduction

Use replacement-r05/budget-paired.csv and budget-summary.csv; replay_followup.py preserves procedure.

[Repository reproduction instructions](../README.md).

## Available measurement records and source

The files below are unchanged copies of the available records. The original relative paths are listed to support restoring the original source tree before running scripts.

| Original relative path | View file on GitHub |
|---|---|
| `records/replacement-r05/budget-paired.csv` | [budget-paired.csv](11--records--replacement-r05--budget-paired.csv) |
| `records/replacement-r05/budget-summary.csv` | [budget-summary.csv](11--records--replacement-r05--budget-summary.csv) |
| `records/replacement-r05/cost-constraints.pdf` | [cost-constraints.pdf](11--records--replacement-r05--cost-constraints.pdf) |

