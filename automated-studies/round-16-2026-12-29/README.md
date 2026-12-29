# MOSAIC Round 16 — Eviction comparison horizon

The four-, eight-, sixteen-, and sixty-four-fill horizons change only the expiry of the Round 15 pooled comparator. The controller still uses one live ticket per set, the same censoring rules, the same signed updates and threshold, and the same blocked-choice probe probability. Online learning is compared with a frozen-score ablation at horizons 4, 16 and 64.

## Selection and measured IPC

| Seed | MOSAIC | Performance only | Nearest neighbor | Uniform |
|---:|---|---|---|---|
| 1601 | 11021123_off | 11021123_off | 11021123_off | 11021123_off |
| 1602 | 11021123_off | 11021123_off | 11021123_off | 11021123_h16 |
| 1603 | 11021123_off | 11021123_off | 11021123_off | 11021123_h64 |

IPC is computed from retired instructions and cycles in full single-core ChampSim. Fresh trace windows are records [20M,25M) of PageRankDelta and raytrace. The first 500k simulated instructions warm the cache and 4.4M instructions are measured. The same source workload families appear in older experiments. The astar and mcf_s diagnostic windows reuse older inputs. Sampling seeds on a workload share the same trace window. Geometric means give equal weight to matched pairs.

| Cohort | Arm | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs R15 | vs performance-only | vs raw |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| development | Control | 6 | +12.980% | +5.330% | +6.674% | +6.376% | +0.000% | +6.421% |
| development | LRU | 6 | +0.000% | -6.771% | -5.582% | -5.845% | -11.489% | -5.806% |
| development | MOSAIC | 6 | +12.980% | +5.330% | +6.674% | +6.376% | +0.000% | +6.421% |
| development | Nearest | 6 | +12.980% | +5.330% | +6.674% | +6.376% | +0.000% | +6.421% |
| development | R15 | 6 | +6.208% | -0.983% | +0.280% | +0.000% | -5.994% | +0.042% |
| development | Random | 6 | +8.397% | +1.057% | +2.347% | +2.061% | -4.056% | +2.104% |
| development | h16 | 6 | +6.208% | -0.983% | +0.280% | +0.000% | -5.994% | +0.042% |
| development | h16-noupdate | 6 | +6.208% | -0.983% | +0.280% | +0.000% | -5.994% | +0.042% |
| development | h4 | 6 | +6.208% | -0.983% | +0.280% | +0.000% | -5.994% | +0.042% |
| development | h4-noupdate | 6 | +6.208% | -0.983% | +0.280% | +0.000% | -5.994% | +0.042% |
| development | h64 | 6 | +6.208% | -0.983% | +0.280% | +0.000% | -5.994% | +0.042% |
| development | h64-noupdate | 6 | +6.208% | -0.983% | +0.280% | +0.000% | -5.994% | +0.042% |
| development | h8 | 6 | +6.208% | -0.983% | +0.280% | +0.000% | -5.994% | +0.042% |
| development | hawkeye | 6 | +5.912% | -1.260% | +0.000% | -0.279% | -6.256% | -0.237% |
| development | off | 6 | +12.980% | +5.330% | +6.674% | +6.376% | +0.000% | +6.421% |
| development | raw | 6 | +6.163% | -1.025% | +0.238% | -0.042% | -6.034% | +0.000% |
| development | shippp | 6 | +7.263% | +0.000% | +1.276% | +0.993% | -5.060% | +1.036% |
| fresh | Control | 6 | +7.083% | +0.225% | +0.349% | -0.040% | +0.000% | -0.015% |
| fresh | LRU | 6 | +0.000% | -6.404% | -6.289% | -6.652% | -6.615% | -6.629% |
| fresh | MOSAIC | 6 | +7.083% | +0.225% | +0.349% | -0.040% | +0.000% | -0.015% |
| fresh | Nearest | 6 | +7.083% | +0.225% | +0.349% | -0.040% | +0.000% | -0.015% |
| fresh | R15 | 6 | +7.126% | +0.265% | +0.389% | +0.000% | +0.040% | +0.025% |
| fresh | Random | 6 | +7.112% | +0.252% | +0.376% | -0.013% | +0.027% | +0.011% |
| fresh | h16 | 6 | +7.126% | +0.265% | +0.389% | +0.000% | +0.040% | +0.025% |
| fresh | h16-noupdate | 6 | +7.126% | +0.265% | +0.389% | +0.000% | +0.040% | +0.025% |
| fresh | h4 | 6 | +7.126% | +0.265% | +0.389% | +0.000% | +0.040% | +0.025% |
| fresh | h4-noupdate | 6 | +7.126% | +0.265% | +0.389% | +0.000% | +0.040% | +0.025% |
| fresh | h64 | 6 | +7.126% | +0.265% | +0.389% | +0.000% | +0.040% | +0.025% |
| fresh | h64-noupdate | 6 | +7.126% | +0.265% | +0.389% | +0.000% | +0.040% | +0.025% |
| fresh | h8 | 6 | +7.126% | +0.265% | +0.389% | +0.000% | +0.040% | +0.025% |
| fresh | hawkeye | 6 | +6.711% | -0.123% | +0.000% | -0.388% | -0.348% | -0.363% |
| fresh | off | 6 | +7.083% | +0.225% | +0.349% | -0.040% | +0.000% | -0.015% |
| fresh | raw | 6 | +7.099% | +0.240% | +0.364% | -0.025% | +0.015% | +0.000% |
| fresh | shippp | 6 | +6.842% | +0.000% | +0.123% | -0.265% | -0.225% | -0.240% |

### Selected policy by workload

| Cohort | Workload | vs LRU | vs SHiP++ | vs Hawkeye | vs R15 | vs performance-only |
|---|---|---:|---:|---:|---:|---:|
| development | astar | +7.906% | +0.655% | +6.319% | -0.075% | +0.000% |
| development | mcf_s | +18.293% | +10.222% | +7.031% | +13.244% | +0.000% |
| fresh | pagerank | +10.381% | -0.556% | -0.288% | +0.002% | +0.000% |
| fresh | raytrace | +3.884% | +1.012% | +0.990% | -0.082% | +0.000% |

## Horizon and attribution

| Cohort | Workload | Variant | Proposed | Opened | Resolved | Labels per 1,000 proposals | Suppressed | Expired | Censored | Vetoes |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| development | astar | h16 | 15032 | 9913 | 5204 | 346.19 | 5119 | 69 | 4458 | 0 |
| development | astar | h16-noupdate | 15032 | 9913 | 5204 | 346.19 | 5119 | 69 | 4458 | 0 |
| development | astar | h4 | 15032 | 10788 | 4572 | 304.15 | 4244 | 2100 | 3967 | 0 |
| development | astar | h4-noupdate | 15032 | 10788 | 4572 | 304.15 | 4244 | 2100 | 3967 | 0 |
| development | astar | h64 | 15032 | 9870 | 5228 | 347.79 | 5162 | 1 | 4457 | 0 |
| development | astar | h64-noupdate | 15032 | 9870 | 5228 | 347.79 | 5162 | 1 | 4457 | 0 |
| development | astar | h8 | 15032 | 10107 | 5043 | 335.48 | 4925 | 561 | 4329 | 0 |
| development | mcf_s | h16 | 344 | 300 | 99 | 287.79 | 44 | 52 | 148 | 0 |
| development | mcf_s | h16-noupdate | 344 | 300 | 99 | 287.79 | 44 | 52 | 148 | 0 |
| development | mcf_s | h4 | 344 | 310 | 61 | 177.33 | 34 | 139 | 110 | 0 |
| development | mcf_s | h4-noupdate | 344 | 310 | 61 | 177.33 | 34 | 139 | 110 | 0 |
| development | mcf_s | h64 | 344 | 298 | 104 | 302.33 | 46 | 38 | 155 | 0 |
| development | mcf_s | h64-noupdate | 344 | 298 | 104 | 302.33 | 46 | 38 | 155 | 0 |
| development | mcf_s | h8 | 344 | 300 | 92 | 267.44 | 44 | 67 | 140 | 0 |
| fresh | pagerank | h16 | 516 | 510 | 0 | 0.00 | 6 | 0 | 510 | 0 |
| fresh | pagerank | h16-noupdate | 516 | 510 | 0 | 0.00 | 6 | 0 | 510 | 0 |
| fresh | pagerank | h4 | 516 | 510 | 0 | 0.00 | 6 | 0 | 510 | 0 |
| fresh | pagerank | h4-noupdate | 516 | 510 | 0 | 0.00 | 6 | 0 | 510 | 0 |
| fresh | pagerank | h64 | 516 | 510 | 0 | 0.00 | 6 | 0 | 510 | 0 |
| fresh | pagerank | h64-noupdate | 516 | 510 | 0 | 0.00 | 6 | 0 | 510 | 0 |
| fresh | pagerank | h8 | 516 | 510 | 0 | 0.00 | 6 | 0 | 510 | 0 |
| fresh | raytrace | h16 | 173 | 139 | 0 | 0.00 | 34 | 3 | 136 | 0 |
| fresh | raytrace | h16-noupdate | 173 | 139 | 0 | 0.00 | 34 | 3 | 136 | 0 |
| fresh | raytrace | h4 | 173 | 151 | 0 | 0.00 | 22 | 26 | 125 | 0 |
| fresh | raytrace | h4-noupdate | 173 | 151 | 0 | 0.00 | 22 | 26 | 125 | 0 |
| fresh | raytrace | h64 | 173 | 139 | 0 | 0.00 | 34 | 3 | 136 | 0 |
| fresh | raytrace | h64-noupdate | 173 | 139 | 0 | 0.00 | 34 | 3 | 136 | 0 |
| fresh | raytrace | h8 | 173 | 139 | 0 | 0.00 | 34 | 6 | 133 | 0 |

| Cohort | Workload | Horizon | IPC vs no-update | Exact pairs | Vetoes |
|---|---|---:|---:|---:|---:|
| development | astar | 4 | +0.000% | 3/3 | 0 |
| development | astar | 16 | +0.000% | 3/3 | 0 |
| development | astar | 64 | +0.000% | 3/3 | 0 |
| development | mcf_s | 4 | +0.000% | 3/3 | 0 |
| development | mcf_s | 16 | +0.000% | 3/3 | 0 |
| development | mcf_s | 64 | +0.000% | 3/3 | 0 |
| fresh | pagerank | 4 | +0.000% | 3/3 | 0 |
| fresh | pagerank | 16 | +0.000% | 3/3 | 0 |
| fresh | pagerank | 64 | +0.000% | 3/3 | 0 |
| fresh | raytrace | 4 | +0.000% | 3/3 | 0 |
| fresh | raytrace | 16 | +0.000% | 3/3 | 0 |
| fresh | raytrace | 64 | +0.000% | 3/3 | 0 |

The [horizon plot](horizon-evidence.svg) shows signed outcomes and ticket occupancy by workload. Counter totals include warmup. Some outcomes are censored because the retained line is replaced or the evicted line returns on a non-demand callback. The signed outcomes are conditional on admitted choices and are not an estimate of the unobserved alternate stream. A label count and an IPC change answer different questions.

The previous 16,416-byte ticket and signed-history implementation is retained. Round 16 changes one global horizon parameter and adds simulator counters for three censoring paths. In the native build the policy struct grows by 32 bytes relative to Round 15. No synthesized area or timing is reported.

## Proposal trajectories

| Controller | Scored points | Mean mechanism cosine | Min–max | Missing |
|---|---:|---:|---:|---:|
| MOSAIC | 30 | 0.645 | 0.536–0.837 | 0 |
| Control | 30 | 0.642 | 0.536–0.837 | 0 |
| Nearest | 30 | 0.645 | 0.536–0.837 | 0 |
| Random | 30 | 0.623 | 0.536–0.837 | 0 |

[All four mechanism trajectories](trajectories-cosine.svg), [training-objective trajectories](trajectories-ipc.svg) and [per-workload IPC](ipc.svg) come from captured proposal and simulator records. The comparison to v1 Figure 2 is qualitative. The reference-bank mechanism cosine is different from that figure’s code-embedding quantity. No values were fit to v1. See [REVIEW.md](REVIEW.md) for the independent mechanism assessment.

Missing logical evaluation cells: 0. Initial reference path failures and the recovered attempts are both retained. No language model was invoked.
