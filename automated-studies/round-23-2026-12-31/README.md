# MOSAIC Round 23 · Demand-miss-weighted eviction credit

The supplied cost controller requires three quarters of vote weight to favor the challenger in each eight-label block. A demand miss casts weight three. A demand hit casts weight one. This is a proxy derived from LLC callbacks. Per-request latency and counterfactual stalls are unavailable. Candidate choice, probing and ticket survival are inherited. Full ChampSim instructions and cycles are the basis of IPC. Event counters include warmup.

Completed simulations by cohort: {'training': {'complete': 108}, 'fresh': {'complete': 108}}. Held-out windows are streamcluster, raytrace. Three execution seeds per workload share the same trace window. Screening uses independent windows of the same inputs and cannot change nominations or exclude results. See acquisition.json for offsets, hashes and missing inputs.

| Controller | 1901 | 1902 | 1903 |
|---|---|---|---|
| MOSAIC | native | native | native |
| Performance-only | native | native | native |
| Nearest | native | native | native |
| Uniform | native | native | native |

Paired geometric mean changes in IPC. See aggregate.csv for per-workload breakdown and coverage.

| Nomination | vs LRU | vs SHiP++ | vs Hawkeye | vs Round 22 | vs Round 21 | vs performance-only |
|---|---:|---:|---:|---:|---:|---:|
| MOSAIC | +0.4046% | +0.3021% | +0.1628% | +0.0000% | +0.0448% | +0.0000% |
| Performance-only | +0.4046% | +0.3021% | +0.1628% | +0.0000% | +0.0448% | +0.0000% |
| Nearest | +0.4046% | +0.3021% | +0.1628% | +0.0000% | +0.0448% | +0.0000% |
| Uniform | +0.4046% | +0.3021% | +0.1628% | +0.0000% | +0.0448% | +0.0000% |

The existing race state and signed counters use 12,296 native bytes. The weighted representation occupies 32 bytes across eight contexts in the native simulator, eight bytes more than the equal-weight implementation. A packed weighted implementation needs 15 bytes for eight contexts (four bits for label count, five each for accumulated and supporting weight, and one permission bit per context). No new per-line data is stored. Hardware timing, area and power are unmeasured.

The mechanism plot shows the binary-descriptor cosine to the nearest prior-art reference at every measured proposal. It is a qualitative check of the v1 Figure 2 hypothesis. It uses a different representation and cannot reproduce its scale. Overlaps and gaps are retained. No local or remote LLM was called, so there are no prompts, responses or model checkpoints for this round.

See [the verification and ablation tables](ablation.csv), [the IPC figure](ipc.svg), [the similarity figure](similarity.svg), and [the proposal history](proposals.csv).

## Per-workload confirmation

| Workload | MOSAIC vs LRU | vs SHiP++ | vs Hawkeye | vs Round 21 | vs performance-only |
|---|---:|---:|---:|---:|---:|
| raytrace | +0.6479% | +0.4024% | +0.2695% | +0.0030% | +0.0000% |
| streamcluster | +0.1620% | +0.2019% | +0.0561% | +0.0866% | +0.0000% |

## Eligibility screen and passive holdout

The screen uses a passive runner-up observer before any confirmation measurements. The held-out counts sum three passive executions on the reserved window. This can count similar events multiple times across seeds.

| Workload | Screen full checks per million | Screen labels per million | Active | Holdout full checks | Holdout labels |
|---|---:|---:|---|---:|---:|
| streamcluster | 7709.96 | 4.17 | False | 94958 | 62 |
| raytrace | 0.00 | 0.00 | False | 9309 | 0 |

## Demand-miss weighting ablation

| Workload | Controller | Label updates | Demand misses | Completed blocks | Permissions | IPC vs equal weight | vs fixed probe | vs signed feedback |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| cactu_s3477 (training) | runnerblock | 395 | 200 | 45 | 12 | +0.0000% | +0.0244% | -0.0330% |
| canneal (training) | runnerblock | 126 | 69 | 13 | 5 | +0.0000% | -0.1993% | +0.1113% |
| mcf (training) | runnerblock | 39 | 20 | 3 | 2 | +0.0000% | -0.8600% | -0.4346% |
| cactu_s3477 (training) | runnercost | 387 | 202 | 44 | 19 | -0.0143% | +0.0101% | -0.0473% |
| canneal (training) | runnercost | 160 | 83 | 16 | 8 | +0.0720% | -0.1274% | +0.1834% |
| mcf (training) | runnercost | 38 | 16 | 2 | 2 | -0.1245% | -0.9834% | -0.5585% |
| cactu_s3477 (training) | coldblock | 393 | 195 | 44 | 9 | +0.0000% | -0.0279% | -0.0909% |
| canneal (training) | coldblock | 121 | 76 | 11 | 3 | +0.0000% | -0.1387% | +0.0560% |
| mcf (training) | coldblock | 45 | 16 | 4 | 3 | +0.0000% | -0.6254% | +0.1746% |
| cactu_s3477 (training) | coldcost | 389 | 203 | 43 | 19 | +0.0460% | +0.0181% | -0.0449% |
| canneal (training) | coldcost | 132 | 79 | 14 | 7 | -0.1548% | -0.2933% | -0.0989% |
| mcf (training) | coldcost | 43 | 14 | 3 | 3 | -0.0349% | -0.6601% | +0.1396% |
| raytrace (fresh) | runnerblock | 1 | 1 | 0 | 0 | +0.0000% | +0.0000% | +0.0000% |
| streamcluster (fresh) | runnerblock | 68 | 40 | 7 | 1 | +0.0000% | +0.0029% | -0.0024% |
| raytrace (fresh) | runnercost | 1 | 1 | 0 | 0 | +0.0000% | +0.0000% | +0.0000% |
| streamcluster (fresh) | runnercost | 63 | 36 | 6 | 3 | +0.0012% | +0.0041% | -0.0013% |
| raytrace (fresh) | coldblock | 1 | 1 | 0 | 0 | +0.0000% | +0.0000% | +0.0000% |
| streamcluster (fresh) | coldblock | 70 | 41 | 7 | 1 | +0.0000% | +0.0028% | -0.0019% |
| raytrace (fresh) | coldcost | 1 | 1 | 0 | 0 | +0.0000% | +0.0000% | +0.0000% |
| streamcluster (fresh) | coldcost | 67 | 39 | 7 | 3 | -0.0005% | +0.0023% | -0.0024% |

## Proposal trajectory coverage

| Controller | Measured | Missing | Mean cosine | Range |
|---|---:|---:|---:|---:|
| MOSAIC | 24 | 0 | 0.432 | 0.373 to 0.612 |
| Performance-only | 24 | 0 | 0.440 | 0.381 to 0.612 |
| Nearest | 24 | 0 | 0.440 | 0.381 to 0.612 |
| Uniform | 24 | 0 | 0.439 | 0.381 to 0.612 |

Missing source input for wrf. It contributed no screening or IPC data. See the acquisition record.

Missing source input for libquantum. It contributed no screening or IPC data. See the acquisition record.

The vote weighting is supplied. Attributing a gain to weighting requires an advantage over its matched equal-weight block and fixed-probe arm. When miss counts and IPC diverge, next instrument miss service cycles and overlap in a separate cache-active workload family. The data here support conclusions about these windows and callbacks.
