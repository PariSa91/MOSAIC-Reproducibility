# MOSAIC Round 13 — Victim-change admission (2026-12-28)

Full single-core ChampSim, 512 KiB 16-way LLC, no prefetch, 500k warmup and 4.4M ROI instructions for fresh workloads, 200k and 2.2M for development. IPC is retired instructions divided by cycles. Each row below is a geometric mean of paired IPC ratios over the measured workload and seed cases.

For each full set, a no-feedback ranking and a feedback ranking nominate pre-duel leaders. A leader change is allowed only within the specified unadjusted score gap. The qualified variant also checks the incumbent’s evidence, and a rejection restores the whole baseline score vector.

## Nominations

| Seed | MOSAIC | Performance only | Nearest neighbor | Uniform |
|---:|---|---|---|---|
| 1301 | 11021123_qualified | 11021123_qualified | 11021123_qualified | 11021123_qualified |
| 1302 | 11021123_qualified | 11021123_qualified | 11021123_qualified | 11021123_qualified |
| 1303 | 11021123_qualified | 11021123_qualified | 11021123_qualified | 11021123_qualified |

## IPC comparisons

| Windows | Arm | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs R12 | vs performance-only | vs matched off |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| fresh | MOSAIC | 9 | +2.698% | +0.916% | +0.962% | -0.159% | +0.000% | +0.000% |
| fresh | Control | 9 | +2.698% | +0.916% | +0.962% | -0.159% | +0.000% | +0.000% |
| fresh | Nearest | 9 | +2.698% | +0.916% | +0.962% | -0.159% | +0.000% | +0.000% |
| fresh | Random | 9 | +2.698% | +0.916% | +0.962% | -0.159% | +0.000% | +0.000% |
| fresh | off | 9 | +2.698% | +0.916% | +0.962% | -0.159% | +0.000% | +0.000% |
| fresh | raw | 9 | +2.861% | +1.077% | +1.122% | +0.000% | +0.159% | +0.159% |
| fresh | gate | 9 | +2.698% | +0.917% | +0.962% | -0.158% | +0.001% | +0.001% |
| fresh | margin768 | 9 | +2.656% | +0.876% | +0.921% | -0.199% | -0.040% | -0.040% |
| fresh | margin3072 | 9 | +2.661% | +0.880% | +0.925% | -0.195% | -0.036% | -0.036% |
| fresh | qualified | 9 | +2.698% | +0.916% | +0.962% | -0.159% | +0.000% | +0.000% |
| development | MOSAIC | 3 | +18.391% | +10.313% | +7.119% | +8.737% | +0.000% | +0.083% |
| development | Control | 3 | +18.391% | +10.313% | +7.119% | +8.737% | +0.000% | +0.083% |
| development | Nearest | 3 | +18.391% | +10.313% | +7.119% | +8.737% | +0.000% | +0.083% |
| development | Random | 3 | +18.391% | +10.313% | +7.119% | +8.737% | +0.000% | +0.083% |
| development | off | 3 | +18.293% | +10.222% | +7.031% | +8.648% | -0.083% | +0.000% |
| development | raw | 3 | +8.878% | +1.449% | -1.488% | +0.000% | -8.035% | -7.959% |
| development | gate | 3 | +18.289% | +10.218% | +7.027% | +8.644% | -0.086% | -0.003% |
| development | margin768 | 3 | +8.891% | +1.461% | -1.476% | +0.012% | -8.024% | -7.948% |
| development | margin3072 | 3 | +8.872% | +1.443% | -1.494% | -0.005% | -8.040% | -7.964% |
| development | qualified | 3 | +18.391% | +10.313% | +7.119% | +8.737% | +0.000% | +0.083% |

Fresh traces are the prespecified Ligra Radii, Ligra Components-Shortcut and SPEC sphinx3 from Athena. They were absent from the recovered local simulation inventories. The development panel reuses mcf_s. Only completed matched cases enter geometric means, and missing cases remain in paired.csv. For per-workload and per-seed timing, hit rates and DRAM measurements see [paired.csv](paired.csv), [by-workload.csv](by-workload.csv), and [by-seed.csv](by-seed.csv).

## Matched credit ablations by workload

| Windows | Workload | Raw joint | Permanent gate | Margin 768 | Margin 3,072 | Margin + evidence |
|---|---|---:|---:|---:|---:|---:|
| development | mcf_s | -7.959% | -0.003% | -7.948% | -7.964% | +0.083% |
| fresh | radii | +0.000% | +0.000% | +0.000% | +0.000% | +0.000% |
| fresh | shortcut | +0.000% | +0.000% | +0.000% | +0.000% | +0.000% |
| fresh | sphinx | +0.478% | +0.002% | -0.121% | -0.108% | +0.000% |

IPC changes in this table are relative to the matched no-feedback parent at weight 16 for active policies.

## Mechanism overlap

| Controller | Proposals including common initial states | Mean closest mechanism cosine | Minimum |
|---|---:|---:|---:|
| MOSAIC | 30 | 0.6689 | 0.5887 |
| Control | 30 | 0.6686 | 0.5887 |
| Nearest | 30 | 0.6572 | 0.5887 |
| Random | 30 | 0.6678 | 0.5887 |

The categorical mechanism cosine is defined in [search.py](search.py). It differs from the v1 figure’s code-embedding measure. No value was calibrated to that figure. The searches traversed supplied policy components and no language model was invoked.

## Overhead and reproducibility

The implementation adds two 32-bit configuration fields, a temporary 16-integer score vector, an additional leader selection, a distance check, and an optional lookup in the existing evidence table. Deployment timing and area were not synthesized. Teardown counters record pre-duel proposals and admissions including warmup, rather than final victim identity changes.

Unique simulation logs in the completed training matrix: 96. Unique test measurements: 120. Logical paired cells missing: 0. Initial download and development issues are retained in [ATTEMPTS.md](ATTEMPTS.md) and the attempts directory.

See [REPRODUCE.md](REPRODUCE.md), [workloads.csv](workloads.csv), [config.json](config.json), [review](REVIEW.md), and the SHA-256 inventory.

## Matched interpretation

On reused mcf_s, both margin-only gates and raw feedback lost more than 10% IPC in three of five seeds. The 3,072-unit margin with positive evidence on the incumbent improved IPC by 0.066% to 0.121% across the same five seeds relative to feedback disabled (geometric mean +0.093%). The permanent per-entry evidence gate ranged from -0.061% to +0.012%. These small gains and the severe-loss contrast are specific to a reused workload. The two historical seeds were selected before new runs because they represent a known regression and exception. The grid does not estimate a population failure rate.

On the nine held-out workload/seed pairs, the nominated gate proposed pre-duel leader changes but admitted zero. It matched feedback-off and the matched performance-only control in IPC. Its gains against LRU, SHiP++ and Hawkeye were +2.698%, +0.916% and +0.962%, which were inherited from the parent. It trailed unrestricted Round 12 by 0.159%. The two distinct Ligra traces use the same graph dataset; the panel is narrow. The original Round 12 plugin and current unrestricted plugin matched all 12 primary pairs on instructions, cycles and compared hit counters. The novelty and stronger-control milestone remains unmet.

The next experiment should measure downstream final-victim identity against a shadow feedback-off decision and use an independent held-out panel with a predeclared minimum count of admitted changes for mechanism interpretation. All eligible panels and low-activity outcomes should remain in the report.
