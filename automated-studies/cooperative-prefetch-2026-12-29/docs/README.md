# Replacement-aware and cooperative MOSAIC prefetching

Completed 192 of 192 full ChampSim simulations. The fixed L2 control was the previous data-only, congestion-aware stride policy. All variants used the same LLC victim selector. The tools preserved the complete training feedback for both LLM proposal rounds.

## Six evaluation windows

| Bundle | Replacement feedback | Shared history | IPC vs. tuned L2 | DRAM reads vs. tuned L2 |
|---|---|---|---:|---:|
| off | off | off | -23.472% | -3.273% |
| l2-inherited | off | off | -0.083% | -0.028% |
| l2-tuned | off | off | +0.000% | +0.000% |
| l2-tuned | on | off | -7.138% | -0.083% |
| l2-tuned | off | line | +0.000% | +0.000% |
| four-engine | off | off | -0.441% | +22.776% |
| l1d-l2 | off | off | -0.692% | +22.744% |
| l1d-l2 | on | off | -4.978% | +22.116% |
| l1d-l2 | off | line | -0.513% | +22.711% |
| l1d-l2 | on | line | -4.524% | +22.288% |
| all-five | off | off | -0.447% | +22.516% |
| all-five | on | off | -2.911% | +22.340% |
| all-five | off | line | -0.501% | +22.544% |
| all-five | on | line | -3.071% | +22.289% |
| i-only | off | off | -23.466% | -3.273% |
| d-only | off | off | -3.800% | +22.091% |
| llc-only | off | off | -4.161% | +10.694% |
| stlb-only | off | off | -23.472% | -3.273% |
| four-engine | soft | pc | -3.341% | +22.396% |
| four-engine | off | pc | -0.540% | +22.774% |
| four-engine | soft | off | -3.648% | +22.290% |

## Factorial contrasts

| Bundle | Replacement alone | History alone | Both vs. independent | Interaction |
|---|---:|---:|---:|---:|
| l1d-l2 / on / line | -4.316% | +0.180% | -3.859% | +0.298% |
| all-five / on / line | -2.476% | -0.054% | -2.636% | -0.111% |
| four-engine / soft / pc | -3.221% | -0.100% | -2.913% | +0.419% |

Each contrast is the geometric mean of per-workload ratios. The interaction is joint × independent ÷ (replacement-only × history-only).

The six evaluation windows appeared in prior MOSAIC work. This experiment uses them as evaluation windows with training restricted to omnetpp, mcf and soplex. Runtime metadata is a bounded simulator prototype and the evaluations exclude hardware cost. Shared tags are approximate, with collisions handled as misses. TLB walks use the predecessor's timing model.

Configuration selection and complete results are in frozen-selection.csv, per-workload.csv, factorial-per-workload.csv and the raw simulator logs.
