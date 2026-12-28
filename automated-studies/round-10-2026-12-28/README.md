# MOSAIC Round 10 — Evidence-gated reuse credit (2026-12-28)

Full single-core ChampSim, 512 KiB 16-way LLC, no prefetch, 200k warmup and 2.2M ROI instructions. IPC is retired instructions divided by cycles. Each row below is a geometric mean of paired IPC ratios over the measured workload and seed cases.

Evidence gating requires 32 sampled exposures and 4 positive demand-hit observations before a learned score can affect eviction. The centered variant subtracts the pooled age estimate. All arms retain the same dirty-victim rule, and ablations share the nominated parent policy.

## Nominations

| Seed | MOSAIC | Performance only | Nearest neighbor | Uniform |
|---:|---|---|---|---|
| 1001 | 11021123_rawj16 | 11021123_rawj16 | 11021123_rawj16 | 11021123_off |
| 1002 | 11021123_rawj16 | 11021123_rawj16 | 11021123_rawj16 | 11021123_rawj16 |
| 1003 | 11021123_rawj16 | 11021123_rawj16 | 11021123_rawj16 | 11021123_rawj16 |

## IPC comparisons

| Windows | Arm | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs R09 | vs performance-only | vs matched off |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| fresh | MOSAIC | 9 | +1.960% | +1.117% | +1.210% | +0.000% | +0.000% | -0.000% |
| fresh | Control | 9 | +1.960% | +1.117% | +1.210% | +0.000% | +0.000% | -0.000% |
| fresh | Nearest | 9 | +1.960% | +1.117% | +1.210% | +0.000% | +0.000% | -0.000% |
| fresh | Random | 9 | +1.977% | +1.133% | +1.226% | +0.016% | +0.016% | +0.016% |
| fresh | off | 9 | +1.960% | +1.117% | +1.210% | +0.000% | +0.000% | +0.000% |
| fresh | rawj16 | 9 | +1.960% | +1.117% | +1.210% | +0.000% | +0.000% | -0.000% |
| fresh | gatej16 | 9 | +1.953% | +1.110% | +1.203% | -0.007% | -0.007% | -0.007% |
| fresh | gatej64 | 9 | +1.907% | +1.064% | +1.157% | -0.052% | -0.052% | -0.052% |
| fresh | center16 | 9 | +1.959% | +1.116% | +1.209% | -0.001% | -0.001% | -0.001% |
| fresh | center64 | 9 | +1.931% | +1.088% | +1.181% | -0.029% | -0.029% | -0.029% |
| fresh | rawa16 | 9 | +1.855% | +1.013% | +1.106% | -0.103% | -0.103% | -0.103% |
| fresh | gatea16 | 9 | +1.948% | +1.105% | +1.198% | -0.012% | -0.012% | -0.012% |
| fresh | gatea64 | 9 | +1.930% | +1.087% | +1.180% | -0.030% | -0.030% | -0.030% |
| reused | MOSAIC | 9 | +1.779% | +0.935% | +0.986% | +0.000% | +0.000% | -0.051% |
| reused | Control | 9 | +1.779% | +0.935% | +0.986% | +0.000% | +0.000% | -0.051% |
| reused | Nearest | 9 | +1.779% | +0.935% | +0.986% | +0.000% | +0.000% | -0.051% |
| reused | Random | 9 | +1.773% | +0.930% | +0.980% | -0.006% | -0.006% | -0.056% |
| reused | off | 9 | +1.830% | +0.986% | +1.037% | +0.051% | +0.051% | +0.000% |
| reused | rawj16 | 9 | +1.779% | +0.935% | +0.986% | +0.000% | +0.000% | -0.051% |
| reused | gatej16 | 9 | +1.815% | +0.971% | +1.022% | +0.036% | +0.036% | -0.015% |
| reused | gatej64 | 9 | +1.729% | +0.887% | +0.937% | -0.048% | -0.048% | -0.099% |
| reused | center16 | 9 | +1.820% | +0.977% | +1.027% | +0.041% | +0.041% | -0.010% |
| reused | center64 | 9 | +1.815% | +0.972% | +1.022% | +0.036% | +0.036% | -0.015% |
| reused | rawa16 | 9 | +1.823% | +0.979% | +1.030% | +0.044% | +0.044% | -0.007% |
| reused | gatea16 | 9 | +1.795% | +0.951% | +1.002% | +0.016% | +0.016% | -0.035% |
| reused | gatea64 | 9 | +1.800% | +0.956% | +1.007% | +0.021% | +0.021% | -0.030% |
| development | MOSAIC | 9 | +3.569% | -0.155% | -1.342% | +0.000% | +0.000% | -4.143% |
| development | Control | 9 | +3.569% | -0.155% | -1.342% | +0.000% | +0.000% | -4.143% |
| development | Nearest | 9 | +3.569% | -0.155% | -1.342% | +0.000% | +0.000% | -4.143% |
| development | Random | 9 | +5.007% | +1.231% | +0.028% | +1.389% | +1.389% | -2.812% |
| development | off | 9 | +8.045% | +4.160% | +2.922% | +4.322% | +4.322% | +0.000% |
| development | rawj16 | 9 | +3.569% | -0.155% | -1.342% | +0.000% | +0.000% | -4.143% |
| development | gatej16 | 9 | +8.035% | +4.151% | +2.913% | +4.313% | +4.313% | -0.009% |
| development | gatej64 | 9 | +8.020% | +4.136% | +2.898% | +4.298% | +4.298% | -0.023% |
| development | center16 | 9 | +8.058% | +4.173% | +2.935% | +4.335% | +4.335% | +0.012% |
| development | center64 | 9 | +8.067% | +4.182% | +2.943% | +4.344% | +4.344% | +0.021% |
| development | rawa16 | 9 | +8.077% | +4.191% | +2.952% | +4.353% | +4.353% | +0.029% |
| development | gatea16 | 9 | +8.066% | +4.181% | +2.942% | +4.343% | +4.343% | +0.020% |
| development | gatea64 | 9 | +7.898% | +4.019% | +2.782% | +4.181% | +4.181% | -0.136% |

New windows are three disjoint instruction phases in previously used benchmark traces. Reused and development panels contain older windows. For per-workload and per-seed timing, hit rates and DRAM measurements see [paired.csv](paired.csv), [by-workload.csv](by-workload.csv), and [by-seed.csv](by-seed.csv).

## Matched credit ablations by workload

| Windows | Workload | Raw joint | Gated joint | Centered joint | Age only | Gated age |
|---|---|---:|---:|---:|---:|---:|
| development | lbm | -0.249% | +0.000% | +0.000% | +0.000% | +0.000% |
| development | mcf_s | -11.715% | -0.027% | +0.036% | +0.088% | +0.059% |
| development | milc | +0.015% | +0.000% | +0.000% | +0.000% | +0.000% |
| fresh | cactu4004 | -0.000% | -0.021% | -0.004% | -0.309% | -0.036% |
| fresh | libquantum | +0.000% | +0.000% | +0.000% | +0.000% | +0.000% |
| fresh | wrf | +0.000% | +0.000% | +0.000% | +0.000% | +0.000% |
| reused | cactu4004 | -0.152% | -0.045% | -0.029% | -0.020% | -0.104% |
| reused | libquantum | +0.000% | +0.000% | +0.000% | +0.000% | +0.000% |
| reused | wrf | +0.000% | +0.000% | +0.000% | +0.000% | +0.000% |

IPC changes in this table are relative to the matched no-feedback parent at weight 16 for active policies.

## Mechanism overlap

| Controller | Proposals including common initial states | Mean closest mechanism cosine | Minimum |
|---|---:|---:|---:|
| MOSAIC | 45 | 0.6556 | 0.5854 |
| Control | 45 | 0.6544 | 0.5854 |
| Nearest | 45 | 0.6476 | 0.5854 |
| Random | 45 | 0.6470 | 0.5854 |

The categorical mechanism cosine is defined in [search.py](search.py). It differs from the v1 figure’s code-embedding measure. No value was calibrated to that figure. The searches traversed supplied policy components and no language model was invoked.

## Overhead and reproducibility

The implementation allocates two 2,048-entry byte counter tables and four pooled age bytes (4,100 bytes over Round 09 feedback state, plus simulator counters). Conditional feedback requires threshold checks and, for centering, an age lookup. This is an implementation state count without synthesized hardware latency or power. Teardown instrumentation includes warmup.

Unique simulation logs in the completed training matrix: 69. Unique test measurements: 378. Logical paired cells missing: 0. Initial download and path failures are retained in [ATTEMPTS.md](ATTEMPTS.md) and the attempts directory.

See [REPRODUCE.md](REPRODUCE.md), [workloads.csv](workloads.csv), [config.json](config.json), [review](REVIEW.md), and the SHA-256 inventory.
