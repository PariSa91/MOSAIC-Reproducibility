# MOSAIC Round 11 — Expiring reuse evidence (2026-12-28)

Full single-core ChampSim, 512 KiB 16-way LLC, no prefetch, 200k warmup and 2.2M ROI instructions. IPC is retired instructions divided by cycles. Each row below is a geometric mean of paired IPC ratios over the measured workload and seed cases.

Evidence gating requires 32 sampled exposures and 4 positive demand-hit observations before a learned score can affect eviction. The centered variant subtracts the pooled age estimate. The expiration variants halve the gate evidence at elapsed fill epochs, with the reuse forecast unchanged. All arms retain the same dirty-victim rule, and ablations share the nominated parent policy.

## Nominations

| Seed | MOSAIC | Performance only | Nearest neighbor | Uniform |
|---:|---|---|---|---|
| 1101 | 11021123_centerexpire | 11021123_centerexpire | 11021123_centerexpire | 11021123_centerexpire |
| 1102 | 11021123_centerexpire | 11021123_centerexpire | 11021123_centerexpire | 11021123_centerexpire |
| 1103 | 11021123_centerexpire | 11021123_centerexpire | 11021123_centerexpire | 11021123_centerexpire |

## IPC comparisons

| Windows | Arm | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs R10 | vs performance-only | vs matched off |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| fresh | MOSAIC | 9 | +0.520% | -0.095% | -0.092% | -0.003% | +0.000% | +0.000% |
| fresh | Control | 9 | +0.520% | -0.095% | -0.092% | -0.003% | +0.000% | +0.000% |
| fresh | Nearest | 9 | +0.520% | -0.095% | -0.092% | -0.003% | +0.000% | +0.000% |
| fresh | Random | 9 | +0.520% | -0.095% | -0.092% | -0.003% | +0.000% | +0.000% |
| fresh | off | 9 | +0.520% | -0.095% | -0.092% | -0.003% | +0.000% | +0.000% |
| fresh | raw | 9 | +0.523% | -0.093% | -0.089% | +0.000% | +0.003% | +0.003% |
| fresh | gate | 9 | +0.520% | -0.095% | -0.092% | -0.003% | +0.000% | +0.000% |
| fresh | expire4 | 9 | +0.520% | -0.095% | -0.092% | -0.003% | +0.000% | +0.000% |
| fresh | expire16 | 9 | +0.520% | -0.095% | -0.092% | -0.003% | +0.000% | +0.000% |
| fresh | centerexpire | 9 | +0.520% | -0.095% | -0.092% | -0.003% | +0.000% | +0.000% |
| fresh | center | 9 | +0.520% | -0.095% | -0.092% | -0.003% | +0.000% | +0.000% |
| development | MOSAIC | 3 | +18.350% | +10.275% | +7.082% | +8.722% | +0.000% | +0.048% |
| development | Control | 3 | +18.350% | +10.275% | +7.082% | +8.722% | +0.000% | +0.048% |
| development | Nearest | 3 | +18.350% | +10.275% | +7.082% | +8.722% | +0.000% | +0.048% |
| development | Random | 3 | +18.350% | +10.275% | +7.082% | +8.722% | +0.000% | +0.048% |
| development | off | 3 | +18.293% | +10.222% | +7.031% | +8.670% | -0.048% | +0.000% |
| development | raw | 3 | +8.856% | +1.428% | -1.508% | +0.000% | -8.022% | -7.978% |
| development | gate | 3 | +18.252% | +10.183% | +6.993% | +8.632% | -0.083% | -0.035% |
| development | expire4 | 3 | +18.262% | +10.193% | +7.003% | +8.641% | -0.074% | -0.026% |
| development | expire16 | 3 | +18.274% | +10.204% | +7.013% | +8.652% | -0.064% | -0.016% |
| development | centerexpire | 3 | +18.350% | +10.275% | +7.082% | +8.722% | +0.000% | +0.048% |
| development | center | 3 | +18.336% | +10.262% | +7.069% | +8.709% | -0.012% | +0.036% |

Fresh traces are the prespecified BC, BFSCC and leslie3d from Athena. They were absent from the recovered local simulation inventories. The development panel reuses mcf_s. Only completed matched cases enter geometric means, and missing cases remain in paired.csv. For per-workload and per-seed timing, hit rates and DRAM measurements see [paired.csv](paired.csv), [by-workload.csv](by-workload.csv), and [by-seed.csv](by-seed.csv).

## Matched credit ablations by workload

| Windows | Workload | Raw joint | Permanent gate | Expire 4,096 | Expire 16,384 | Centered expire |
|---|---|---:|---:|---:|---:|---:|
| development | mcf_s | -7.978% | -0.035% | -0.026% | -0.016% | +0.048% |
| fresh | bc | +0.000% | +0.000% | +0.000% | +0.000% | +0.000% |
| fresh | bfscc | +0.000% | +0.000% | +0.000% | +0.000% | +0.000% |
| fresh | leslie | +0.008% | +0.000% | +0.000% | +0.000% | +0.000% |

IPC changes in this table are relative to the matched no-feedback parent at weight 16 for active policies.

## Mechanism overlap

| Controller | Proposals including common initial states | Mean closest mechanism cosine | Minimum |
|---|---:|---:|---:|
| MOSAIC | 30 | 0.6502 | 0.5572 |
| Control | 30 | 0.6482 | 0.5572 |
| Nearest | 30 | 0.6496 | 0.5572 |
| Random | 30 | 0.6457 | 0.5572 |

The categorical mechanism cosine is defined in [search.py](search.py). It differs from the v1 figure’s code-embedding measure. No value was calibrated to that figure. The searches traversed supplied policy components and no language model was invoked.

## Overhead and reproducibility

Round 11 adds a 32-bit epoch tag to each of 2,048 evidence entries (8 KiB over Round 10), plus the existing counters and instrumentation. The active expiration path performs an epoch difference, bounded bit shifts, and the inherited threshold checks. The centered variants also read the pooled age estimate. This is an implementation state count without synthesized hardware latency or power. Teardown instrumentation includes warmup.

Unique simulation logs in the completed training matrix: 48. Unique test measurements: 132. Logical paired cells missing: 0. Initial download and development issues are retained in [ATTEMPTS.md](ATTEMPTS.md) and the attempts directory.

See [REPRODUCE.md](REPRODUCE.md), [workloads.csv](workloads.csv), [config.json](config.json), [review](REVIEW.md), and the SHA-256 inventory.

## Sampling-seed diagnostic on reused mcf_s

All nine raw instruction/cycle and demand-hit comparisons for the original seeds reproduced the corresponding archived Round 10 counters, covering three arms per seed. Across the three original-seed reruns, three primary Round 11 seeds and six additional probes, raw feedback lost more than 10% IPC in 11 of 12 cases; seed 110021 changed IPC by +0.007%. The worst raw loss was 11.747%. The same parent with permanent evidence gating limited the worst loss to 0.114%. These are the observed outcomes for one reused window and a small seed grid, rather than a prevalence estimate. See [seed records](seed-diagnostic-pairs.csv) and [seed plot](seed-diagnostic.pdf).

The primary nominated age-centered expiration and permanent age-centered control had identical IPC in all nine held-out comparisons. The expiration policy changed IPC by +0.012% versus the permanent age-centered control on the reused mcf_s window. The shared selected policy did not reach the milestone. Two held-out windows came from Ligra and one from SPEC, which limits workload breadth. Expiration requires 8 KiB in the tested implementation. No hardware synthesis or physical timing was performed.

The next test will separate seed robustness from phase adaptation by testing a bounded protection adjustment across prespecified search seeds and a broader fresh panel.

The selected gate admitted zero committed victims and recorded zero evidence-aging updates on all nine held-out comparisons. Thus the ties indicate that these windows did not exercise the new mechanism. They do not establish equivalence under sustained LLC turnover.
