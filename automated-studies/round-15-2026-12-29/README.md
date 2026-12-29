# MOSAIC Round 15 · Committed-victim feedback

The policy learns whether to admit a reuse-feedback eviction when it changes the committed victim after the duel and writeback rule. It observes the first demand outcome for the retained shadow nominee or the actually evicted line. It censors invalidated or expired tickets. Pooled, queue/gap and signature-indexed admission were supplied to search.

## Selection and held-out performance

| Seed | MOSAIC | Performance only | Nearest | Uniform |
|---:|---|---|---|---|
| 1501 | 11021123_pooled | 11021123_pooled | 11021123_pooled | 11021123_pooled |
| 1502 | 11021123_pooled | 11021123_pooled | 11021123_pooled | 11021123_pooled |
| 1503 | 11021123_pooled | 11021123_pooled | 11021123_pooled | 11021123_pooled |

Fresh windows are Athena SPEC WRF records [30M,40M), disjoint from the archived [140M,142.5M) phase, and PARSEC streamcluster from a different source trace. The 9.8M-instruction simulation combines 1M warmup and 8.8M ROI. The development panel reuses astar and mcf_s. Sampling seeds share the same trace windows. IPC is ROI instructions divided by cycles. Per-workload, per-seed, total and demand hit data and per-comparison sample sizes are released as CSV.

### Development cohort

| Arm | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs Round 14 | vs performance-only | vs raw feedback | vs pooled no-update |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| MOSAIC | 6 | +8.571% | +1.219% | +2.511% | -3.903% | +0.000% | +0.009% | +0.006% |
| Control | 6 | +8.571% | +1.219% | +2.511% | -3.903% | +0.000% | +0.009% | +0.006% |
| Nearest | 6 | +8.571% | +1.219% | +2.511% | -3.903% | +0.000% | +0.009% | +0.006% |
| Random | 6 | +8.571% | +1.219% | +2.511% | -3.903% | +0.000% | +0.009% | +0.006% |
| LRU | 6 | +0.000% | -6.771% | -5.582% | -11.489% | -7.894% | -7.886% | -7.889% |
| shippp | 6 | +7.263% | +0.000% | +1.276% | -5.060% | -1.205% | -1.195% | -1.199% |
| hawkeye | 6 | +5.912% | -1.260% | +0.000% | -6.256% | -2.449% | -2.440% | -2.444% |
| R14 | 6 | +12.980% | +5.330% | +6.674% | +0.000% | +4.061% | +4.071% | +4.067% |
| off | 6 | +12.980% | +5.330% | +6.674% | +0.000% | +4.061% | +4.071% | +4.067% |
| raw | 6 | +8.561% | +1.210% | +2.501% | -3.912% | -0.009% | +0.000% | -0.003% |
| qualified | 6 | +13.178% | +5.515% | +6.861% | +0.175% | +4.244% | +4.253% | +4.250% |
| pooled | 6 | +8.571% | +1.219% | +2.511% | -3.903% | +0.000% | +0.009% | +0.006% |
| queue_gap | 6 | +8.655% | +1.297% | +2.590% | -3.829% | +0.077% | +0.086% | +0.083% |
| signature | 6 | +8.519% | +1.171% | +2.462% | -3.948% | -0.047% | -0.038% | -0.041% |
| pooled-noprobe | 6 | +8.548% | +1.198% | +2.490% | -3.923% | -0.021% | -0.011% | -0.015% |
| pooled-noupdate | 6 | +8.564% | +1.213% | +2.505% | -3.908% | -0.006% | +0.003% | +0.000% |

### Fresh cohort

| Arm | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs Round 14 | vs performance-only | vs raw feedback | vs pooled no-update |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| MOSAIC | 6 | +0.718% | +0.796% | +0.749% | +0.021% | +0.000% | +0.027% | +0.000% |
| Control | 6 | +0.718% | +0.796% | +0.749% | +0.021% | +0.000% | +0.027% | +0.000% |
| Nearest | 6 | +0.718% | +0.796% | +0.749% | +0.021% | +0.000% | +0.027% | +0.000% |
| Random | 6 | +0.718% | +0.796% | +0.749% | +0.021% | +0.000% | +0.027% | +0.000% |
| LRU | 6 | +0.000% | +0.077% | +0.030% | -0.692% | -0.713% | -0.687% | -0.713% |
| shippp | 6 | -0.077% | +0.000% | -0.047% | -0.768% | -0.789% | -0.763% | -0.789% |
| hawkeye | 6 | -0.030% | +0.047% | +0.000% | -0.722% | -0.743% | -0.717% | -0.743% |
| R14 | 6 | +0.697% | +0.774% | +0.727% | +0.000% | -0.021% | +0.005% | -0.021% |
| off | 6 | +0.697% | +0.774% | +0.727% | +0.000% | -0.021% | +0.005% | -0.021% |
| raw | 6 | +0.691% | +0.769% | +0.722% | -0.005% | -0.027% | +0.000% | -0.027% |
| qualified | 6 | +0.691% | +0.768% | +0.721% | -0.006% | -0.027% | -0.001% | -0.027% |
| pooled | 6 | +0.718% | +0.796% | +0.749% | +0.021% | +0.000% | +0.027% | +0.000% |
| queue_gap | 6 | +0.718% | +0.796% | +0.749% | +0.021% | +0.000% | +0.027% | +0.000% |
| signature | 6 | +0.718% | +0.796% | +0.749% | +0.021% | +0.000% | +0.027% | +0.000% |
| pooled-noprobe | 6 | +0.718% | +0.796% | +0.749% | +0.021% | +0.000% | +0.027% | +0.000% |
| pooled-noupdate | 6 | +0.718% | +0.796% | +0.749% | +0.021% | +0.000% | +0.027% | +0.000% |

### Per-workload ablations

| Workload | Cohort | Selected vs LRU | Pooled vs prior (R14) | Pooled vs raw | Pooled vs no update | Pooled vs no probe |
|---|---|---:|---:|---:|---:|---:|
| astar | development | +8.257% | +0.325% | +0.028% | +0.012% | +0.041% |
| mcf_s | development | +8.886% | -7.952% | -0.010% | +0.000% | +0.000% |
| streamcluster | fresh | -0.094% | +0.004% | +0.000% | +0.000% | +0.000% |
| wrf | fresh | +1.537% | +0.039% | +0.053% | +0.000% | +0.000% |

## How often did the credit mechanism act?

| Workload | Cohort | Arm | Proposed changes | Vetoed | Blocking probes | Tickets | Good/bad outcomes | Censored/expired/live |
|---|---|---|---:|---:|---:|---:|---:|---:|
| astar | development | pooled | 14808 | 983 | 59 | 10031 | 3283/934 | 3866/1825/123 |
| astar | development | pooled-noprobe | 14764 | 1140 | 0 | 9874 | 3241/924 | 3800/1796/113 |
| astar | development | pooled-noupdate | 14835 | 0 | 0 | 10750 | 3491/1015 | 4140/1964/140 |
| astar | development | queue_gap | 14494 | 30 | 2 | 10420 | 3234/947 | 4089/2003/147 |
| astar | development | signature | 15231 | 2486 | 157 | 9265 | 3054/861 | 3431/1832/87 |
| mcf_s | development | pooled | 1129 | 0 | 0 | 1026 | 103/0 | 455/468/0 |
| mcf_s | development | pooled-noprobe | 1129 | 0 | 0 | 1026 | 103/0 | 455/468/0 |
| mcf_s | development | pooled-noupdate | 1129 | 0 | 0 | 1026 | 103/0 | 455/468/0 |
| mcf_s | development | queue_gap | 1129 | 0 | 0 | 1026 | 103/0 | 455/468/0 |
| mcf_s | development | signature | 1129 | 0 | 0 | 1026 | 103/0 | 455/468/0 |
| streamcluster | fresh | pooled | 1323 | 0 | 0 | 1202 | 5/0 | 1070/122/5 |
| streamcluster | fresh | pooled-noprobe | 1323 | 0 | 0 | 1202 | 5/0 | 1070/122/5 |
| streamcluster | fresh | pooled-noupdate | 1323 | 0 | 0 | 1202 | 5/0 | 1070/122/5 |
| streamcluster | fresh | queue_gap | 1323 | 0 | 0 | 1202 | 5/0 | 1070/122/5 |
| streamcluster | fresh | signature | 1323 | 0 | 0 | 1202 | 5/0 | 1070/122/5 |
| wrf | fresh | pooled | 606 | 0 | 0 | 474 | 19/0 | 430/22/3 |
| wrf | fresh | pooled-noprobe | 606 | 0 | 0 | 474 | 19/0 | 430/22/3 |
| wrf | fresh | pooled-noupdate | 606 | 0 | 0 | 474 | 19/0 | 430/22/3 |
| wrf | fresh | queue_gap | 606 | 0 | 0 | 474 | 19/0 | 430/22/3 |
| wrf | fresh | signature | 606 | 0 | 0 | 474 | 19/0 | 430/22/3 |

In the development cohort, the pooled rule resolved 4,320 of 11,057 tickets and vetoed 983 proposed changes. It matched retired instructions and cycles for 5 of 6 comparisons against the no-update ablation.
In the fresh cohort, the pooled rule resolved 24 of 1,676 tickets and vetoed 0 proposed changes. It matched retired instructions and cycles for 6 of 6 comparisons against the no-update ablation.

These counters include warmup. Opened and suppressed tickets exhaust the allowed changes. Censored, expired and unresolved tickets convey no credit. The no-update ablation preserves the same observation and score-restoration path with counters frozen. The no-probe arm retains online learning. An online outcome describes observed behavior under the simulated policy. It does not identify the discarded policy’s unobserved IPC.

The native simulator stores 16,416 bytes in the 512 tickets and history table. The history comprises 32 signed counters in the largest configuration. On a commit, the controller performs a context lookup, one ticket check and an optional counter update in addition to the prior shadow projection. The native struct includes full-width tags and generation numbers, instrumentation and alignment. No synthesis, cycle cost, or silicon area claim is made.

## Iteration-by-iteration mechanism similarity

| Search | Mean cosine | Min–max | Missing scores |
|---|---:|---:|---:|
| MOSAIC | 0.644 | 0.520–0.837 | 0 |
| Control | 0.647 | 0.520–0.837 | 0 |
| Nearest | 0.630 | 0.520–0.837 | 0 |
| Random | 0.636 | 0.520–0.837 | 0 |

Measured proposal scores and categorical mechanism similarities are available in [proposals.csv](proposals.csv). The [mechanism-similarity](trajectories-cosine.svg) and [training-objective](trajectories-ipc.svg) plots show all 12 chains, including overlaps. The [IPC plot](ipc.svg) separates fresh from reused windows. v1 Figure 2 used a code-embedding quantity. This comparison tests qualitative separation on the new mechanism representation and was never fit to the earlier curves.

Logical evaluation cells missing: 0. See individual job plans, statuses and full logs for all attempts. Check REVIEW.md for the mechanism assessment. No LLM was called.
