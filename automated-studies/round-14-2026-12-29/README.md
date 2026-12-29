# MOSAIC Round 14 — Final-victim admission (2026-12-29)

Full single-core ChampSim, 512 KiB 16-way LLC, no prefetch. Fresh workloads and the reused bwaves window have 500k warmup and 4.4M ROI instructions. The reused mcf_s window and training use 200k and 2.2M. IPC is retired instructions divided by cycles. The aggregate uses a geometric mean of paired IPC ratios over the measured workload and seed cases.

Under fixed queue settings, two non-mutating projections compute the feedback-off and feedback-on final victims in the current resident state. A final gate can reject a change based on its baseline score gap and optionally require positive evidence for the feedback-off victim. The original scores are restored after rejection.

## Nominations

| Seed | MOSAIC | Performance only | Nearest neighbor | Uniform |
|---:|---|---|---|---|
| 1401 | 11021123_off | 11021123_off | 11021123_raw | 11021123_off |
| 1402 | 11021123_off | 11021123_off | 11021123_raw | 11021123_off |
| 1403 | 11021123_off | 11021123_off | 11021123_raw | 11021123_raw |

## IPC comparisons

| Windows | Arm | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs R13 | vs performance-only | vs matched off |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| fresh | MOSAIC | 6 | +3.962% | +0.408% | +3.197% | -0.050% | +0.000% | +0.000% |
| fresh | Control | 6 | +3.962% | +0.408% | +3.197% | -0.050% | +0.000% | +0.000% |
| fresh | Nearest | 6 | +4.100% | +0.541% | +3.334% | +0.082% | +0.133% | +0.133% |
| fresh | Random | 6 | +4.014% | +0.458% | +3.249% | -0.000% | +0.050% | +0.050% |
| fresh | off | 6 | +3.962% | +0.408% | +3.197% | -0.050% | +0.000% | +0.000% |
| fresh | raw | 6 | +4.100% | +0.541% | +3.334% | +0.082% | +0.133% | +0.133% |
| fresh | gate | 6 | +4.036% | +0.480% | +3.271% | +0.021% | +0.072% | +0.072% |
| fresh | prequalified | 6 | +4.014% | +0.459% | +3.249% | +0.000% | +0.050% | +0.050% |
| fresh | final | 6 | +4.103% | +0.545% | +3.338% | +0.086% | +0.136% | +0.136% |
| fresh | qualified | 6 | +4.009% | +0.453% | +3.244% | -0.005% | +0.045% | +0.045% |
| development | MOSAIC | 6 | +12.486% | +3.913% | +2.527% | -0.021% | +0.000% | +0.000% |
| development | Control | 6 | +12.486% | +3.913% | +2.527% | -0.021% | +0.000% | +0.000% |
| development | Nearest | 6 | +8.195% | -0.052% | -1.384% | -3.835% | -3.815% | -3.815% |
| development | Random | 6 | +10.299% | +1.892% | +0.534% | -1.965% | -1.944% | -1.944% |
| development | off | 6 | +12.486% | +3.913% | +2.527% | -0.021% | +0.000% | +0.000% |
| development | raw | 6 | +8.195% | -0.052% | -1.384% | -3.835% | -3.815% | -3.815% |
| development | gate | 6 | +12.480% | +3.907% | +2.522% | -0.026% | -0.006% | -0.006% |
| development | prequalified | 6 | +12.510% | +3.934% | +2.549% | +0.000% | +0.021% | +0.021% |
| development | final | 6 | +8.213% | -0.035% | -1.368% | -3.819% | -3.799% | -3.799% |
| development | qualified | 6 | +12.501% | +3.927% | +2.541% | -0.008% | +0.013% | +0.013% |

Fresh traces are the prespecified SPEC astar and gobmk from Athena. They were absent from the recovered local simulation inventories. The development panel reuses mcf_s and bwaves_s. Only completed matched cases enter geometric means, and missing cases remain in paired.csv. For per-workload and per-seed timing, hit rates and DRAM measurements see [paired.csv](paired.csv), [by-workload.csv](by-workload.csv), and [by-seed.csv](by-seed.csv).

## Matched credit ablations by workload

| Windows | Workload | Raw joint | Permanent gate | Preliminary qualified | Final margin | Final qualified |
|---|---|---:|---:|---:|---:|---:|
| development | bwaves | +0.543% | +0.000% | +0.000% | +0.527% | +0.000% |
| development | mcf_s | -7.984% | -0.011% | +0.042% | -7.939% | +0.027% |
| fresh | astar | +0.274% | +0.143% | +0.101% | +0.285% | +0.091% |
| fresh | gobmk | -0.008% | +0.000% | +0.000% | -0.012% | +0.000% |

IPC changes in this table are relative to the matched no-feedback parent at weight 16 for active policies.

## Mechanism overlap

| Controller | Proposals including common initial states | Mean closest mechanism cosine | Minimum |
|---|---:|---:|---:|
| MOSAIC | 30 | 0.6700 | 0.5887 |
| Control | 30 | 0.6680 | 0.5887 |
| Nearest | 30 | 0.6565 | 0.5887 |
| Random | 30 | 0.6625 | 0.5887 |

The categorical mechanism cosine is defined in [search.py](search.py). It differs from the v1 figure’s code-embedding measure. No value was calibrated to that figure. The searches traversed supplied policy components and no language model was invoked.

## Overhead and reproducibility

The final-victim gate evaluates the inherited duel and fixed writeback rule on both score vectors for a full-set nomination. Each evaluation scans at most 16 ways for a signature rival and 16 for a clean alternative. The instrumented build runs the existing commit path for an assertion, including when the gate is disabled. The native lab policy struct is 1,364,216 bytes, 48 bytes more than Round 13, inclusive of counters and alignment. This is simulator storage. Timing, area and energy have not been synthesized.

Unique simulation logs in the completed training matrix: 96. Unique test measurements: 120. Logical paired cells missing: 0. Individual outcomes, including failures and retries where applicable, are indexed in [ATTEMPTS.md](ATTEMPTS.md).

See [REPRODUCE.md](REPRODUCE.md), [workloads.csv](workloads.csv), [config.json](config.json), [review](REVIEW.md), and the SHA-256 inventory.

## Final-victim attribution

| Cohort | Workload | Feedback | Full fills | Leader changes | Final changes | Same leader, different victim | Different leader, same victim |
|---|---|---|---:|---:|---:|---:|---:|
| fresh | astar | raw | 145,853 | 17,129 | 15,653 | 1,593 | 3,069 |
| fresh | astar | gate | 146,492 | 16,064 | 14,814 | 1,963 | 3,213 |
| fresh | astar | prequalified | 147,275 | 15,578 | 12,375 | 0 | 3,203 |
| fresh | astar | final | 146,128 | 16,346 | 14,907 | 1,400 | 2,839 |
| fresh | astar | qualified | 147,555 | 16,347 | 14,299 | 1,244 | 3,292 |
| fresh | gobmk | raw | 3,595 | 914 | 925 | 53 | 42 |
| fresh | gobmk | gate | 3,576 | 38 | 18 | 4 | 24 |
| fresh | gobmk | prequalified | 3,576 | 1,017 | 0 | 0 | 1,017 |
| fresh | gobmk | final | 3,601 | 932 | 882 | 74 | 124 |
| fresh | gobmk | qualified | 3,576 | 1,017 | 0 | 0 | 1,017 |
| development | mcf_s | raw | 995,956 | 5,432 | 2,153 | 442 | 3,721 |
| development | mcf_s | gate | 967,005 | 15,040 | 1,375 | 505 | 14,170 |
| development | mcf_s | prequalified | 965,478 | 8,271 | 2,117 | 0 | 6,154 |
| development | mcf_s | final | 996,480 | 3,396 | 1,504 | 358 | 2,250 |
| development | mcf_s | qualified | 965,729 | 7,945 | 2,604 | 572 | 5,913 |
| development | bwaves | raw | 505,299 | 236 | 196 | 38 | 78 |
| development | bwaves | gate | 511,641 | 3 | 0 | 0 | 3 |
| development | bwaves | prequalified | 511,641 | 762 | 0 | 0 | 762 |
| development | bwaves | final | 505,144 | 217 | 186 | 19 | 50 |
| development | bwaves | qualified | 511,641 | 762 | 0 | 0 | 762 |

Raw feedback can change the final victim despite an unchanged preliminary leader, and the downstream rules can also undo a leader change. The same-state shadow isolates the immediate operator choice at a fill. Independently evolving runs provide the separate IPC comparison. The counts include warmup.

The final gate with evidence changed a victim on 3 of 6 completed fresh workload/seed cases. The preregistered activity condition was at least two. This activity condition does not establish improved IPC.

The milestone requires a gain over the matched performance-only search. Both controllers nominated the identical policy at all three seeds. The next experiment should use raw-feedback-relevant disagreement cases to design a new credit assignment on development windows, then freeze it before longer, prespecified confirmation windows.
