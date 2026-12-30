# Hermes-style off-chip load prediction specialist

Two measured proposal rounds retained per-PC, multi-feature and queue-adaptive predictors. Training used omnetpp, mcf and soplex with the same warmed, tuned L2 plus MOSAIC V1 replacement as the disabled control. Four seeds and four refinements produced 24 completed training runs.

| Training setting | IPC vs disabled | DRAM reads vs disabled |
|---|---:|---:|
| off | +0.000% | +0.000% |
| pc | +2.953% | +5.150% |
| multi | +4.377% | +7.250% |
| strict | +3.132% | +3.377% |
| safe4 | +3.958% | +4.936% |
| adapt | +4.484% | +7.176% |
| cal | +3.919% | +5.753% |
| calwide | +4.376% | +7.827% |

The frozen throughput candidate was **adapt**. The independent low-traffic comparator was **strict**.
The declared training budget allowed at most 10% higher geometric-mean DRAM reads.

## Evaluation with tuned L2

| Workload | Mode | IPC | IPC change | DRAM change | Demand merges | Ready-buffer hits |
|---|---|---:|---:|---:|---:|---:|
| fluidanimate | adapt | 0.73390 | +0.000% | +0.000% | 0 | 0 |
| gemsfdtd | adapt | 0.59528 | +0.012% | +0.395% | 12 | 0 |
| lbm-W2 | adapt | 0.68101 | +5.105% | +0.720% | 3049 | 725 |
| ligra-CF | adapt | 0.93150 | +0.000% | +0.000% | 0 | 0 |
| milc-W2 | adapt | 0.62176 | +6.927% | +0.627% | 15775 | 0 |
| streamcluster | adapt | 0.79693 | +7.240% | +0.418% | 9249 | 1 |
| fluidanimate | off | 0.73390 | +0.000% | +0.000% | 0 | 0 |
| gemsfdtd | off | 0.59522 | +0.000% | +0.000% | 0 | 0 |
| lbm-W2 | off | 0.64793 | +0.000% | +0.000% | 0 | 0 |
| ligra-CF | off | 0.93150 | +0.000% | +0.000% | 0 | 0 |
| milc-W2 | off | 0.58148 | +0.000% | +0.000% | 0 | 0 |
| streamcluster | off | 0.74313 | +0.000% | +0.000% | 0 | 0 |
| fluidanimate | strict | 0.73390 | +0.000% | +0.000% | 0 | 0 |
| gemsfdtd | strict | 0.59522 | +0.000% | +0.144% | 0 | 0 |
| lbm-W2 | strict | 0.67742 | +4.550% | +0.518% | 2804 | 671 |
| ligra-CF | strict | 0.93150 | +0.000% | +0.000% | 0 | 0 |
| milc-W2 | strict | 0.61497 | +5.759% | +0.377% | 10786 | 0 |
| streamcluster | strict | 0.79154 | +6.514% | +0.282% | 7569 | 0 |

| Mode | Windows | Geometric-mean IPC change | Geometric-mean DRAM change |
|---|---:|---:|---:|
| adapt | 6 | +3.162% | +0.360% |
| off | 6 | +0.000% | +0.000% |
| strict | 6 | +2.764% | +0.220% |

## Prefetch-disabled ablation

| Workload | Mode | IPC | IPC change | DRAM change | Demand merges | Ready-buffer hits |
|---|---|---:|---:|---:|---:|---:|
| ligra-CF | adapt | 0.40117 | +0.151% | +0.738% | 464 | 0 |
| mcf | adapt | 0.38431 | +6.958% | +7.328% | 20199 | 638 |
| ligra-CF | off | 0.40056 | +0.000% | +0.000% | 0 | 0 |
| mcf | off | 0.35931 | +0.000% | +0.000% | 0 | 0 |

| Mode | Windows | Geometric-mean IPC change | Geometric-mean DRAM change |
|---|---:|---:|---:|
| adapt | 2 | +3.499% | +3.981% |
| off | 2 | +0.000% | +0.000% |

The six evaluation windows were used in earlier MOSAIC work and were excluded from this specialist's selection. Each run measures 1.55 million instructions after 0.4 million warmup instructions. The original implementation selects early requests with a small signed-table classifier, uses actual shared DRAM timing, and stores completed speculative reads temporarily outside the caches. The 32-entry side buffer represents cache lines. The pending-prediction array is simulation bookkeeping rather than SRAM area. Hardware access delay and power are unmodeled.

All numbers here are measured in the pinned ChampSim prototype. The Hermes paper's original POPET feature set and platform were different. See SOURCES.md for provenance.
