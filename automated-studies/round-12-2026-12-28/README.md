# MOSAIC Round 12 — Bounded reuse adjustments (2026-12-28)

Full single-core ChampSim, 512 KiB 16-way LLC, no prefetch, 500k warmup and 4.4M ROI instructions for fresh workloads, 200k and 2.2M for development. IPC is retired instructions divided by cycles. Each row below is a geometric mean of paired IPC ratios over the measured workload and seed cases.

The signed adjustment is clipped symmetrically. The practical bounds are 256 and 1,024. The 4,096 bound exceeds the maximum adjustment and is the placebo. Forecast learning and the parent queue rule are unchanged.

## Nominations

| Seed | MOSAIC | Performance only | Nearest neighbor | Uniform |
|---:|---|---|---|---|
| 1201 | 11021123_raw | 11021123_raw | 11021123_raw | 11021123_cap4096 |
| 1202 | 11021123_raw | 11021123_cap4096 | 11021123_cap4096 | 11021123_raw |
| 1203 | 11021123_raw | 11021123_raw | 11021123_raw | 11021123_raw |

## IPC comparisons

| Windows | Arm | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs R11 | vs performance-only | vs matched off |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| fresh | MOSAIC | 9 | +4.981% | -0.094% | -1.110% | +0.059% | +0.000% | +0.059% |
| fresh | Control | 9 | +4.981% | -0.094% | -1.110% | +0.059% | +0.000% | +0.059% |
| fresh | Nearest | 9 | +4.981% | -0.094% | -1.110% | +0.059% | +0.000% | +0.059% |
| fresh | Random | 9 | +4.981% | -0.094% | -1.110% | +0.059% | +0.000% | +0.059% |
| fresh | off | 9 | +4.920% | -0.153% | -1.168% | +0.000% | -0.059% | +0.000% |
| fresh | raw | 9 | +4.981% | -0.094% | -1.110% | +0.059% | +0.000% | +0.059% |
| fresh | gate | 9 | +4.920% | -0.153% | -1.168% | +0.000% | -0.059% | +0.000% |
| fresh | cap256 | 9 | +5.028% | -0.050% | -1.067% | +0.103% | +0.044% | +0.103% |
| fresh | cap1024 | 9 | +4.878% | -0.192% | -1.207% | -0.040% | -0.098% | -0.040% |
| fresh | cap4096 | 9 | +4.981% | -0.094% | -1.110% | +0.059% | +0.000% | +0.059% |
| development | MOSAIC | 3 | +4.431% | -2.694% | -5.511% | -11.755% | +0.000% | -11.718% |
| development | Control | 3 | +4.431% | -2.694% | -5.511% | -11.755% | +0.000% | -11.718% |
| development | Nearest | 3 | +4.431% | -2.694% | -5.511% | -11.755% | +0.000% | -11.718% |
| development | Random | 3 | +4.431% | -2.694% | -5.511% | -11.755% | +0.000% | -11.718% |
| development | off | 3 | +18.293% | +10.222% | +7.031% | -0.042% | +13.273% | +0.000% |
| development | raw | 3 | +4.431% | -2.694% | -5.511% | -11.755% | +0.000% | -11.718% |
| development | gate | 3 | +18.248% | +10.180% | +6.990% | -0.080% | +13.231% | -0.038% |
| development | cap256 | 3 | +8.934% | +1.502% | -1.437% | -7.950% | +4.312% | -7.911% |
| development | cap1024 | 3 | +8.848% | +1.421% | -1.515% | -8.024% | +4.229% | -7.985% |
| development | cap4096 | 3 | +4.431% | -2.694% | -5.511% | -11.755% | +0.000% | -11.718% |

Fresh traces are the prespecified bwaves_s, GemsFDTD and fotonik3d_s from Athena. They were absent from the recovered local simulation inventories. The development panel reuses mcf_s. Only completed matched cases enter geometric means, and missing cases remain in paired.csv. For per-workload and per-seed timing, hit rates and DRAM measurements see [paired.csv](paired.csv), [by-workload.csv](by-workload.csv), and [by-seed.csv](by-seed.csv).

## Matched credit ablations by workload

| Windows | Workload | Raw joint | Permanent gate | Cap 256 | Cap 1,024 | Cap 4,096 |
|---|---|---:|---:|---:|---:|---:|
| development | mcf_s | -11.718% | -0.038% | -7.911% | -7.985% | -11.718% |
| fresh | bwaves | +0.515% | +0.000% | +0.298% | +0.300% | +0.515% |
| fresh | fotonik | -0.087% | +0.000% | +0.000% | -0.226% | -0.087% |
| fresh | gems | -0.250% | +0.000% | +0.010% | -0.192% | -0.250% |

IPC changes in this table are relative to the matched no-feedback parent at weight 16 for active policies.

## Mechanism overlap

| Controller | Proposals including common initial states | Mean closest mechanism cosine | Minimum |
|---|---:|---:|---:|
| MOSAIC | 30 | 0.6722 | 0.5887 |
| Control | 30 | 0.6722 | 0.5887 |
| Nearest | 30 | 0.6648 | 0.5887 |
| Random | 30 | 0.6614 | 0.5887 |

The categorical mechanism cosine is defined in [search.py](search.py). It differs from the v1 figure’s code-embedding measure. No value was calibrated to that figure. The searches traversed supplied policy components and no language model was invoked.

## Overhead and reproducibility

Clipping adds two signed comparisons and a configurable 32-bit cap in the simulation implementation. The forecast and its learning state are inherited. Counters distinguish candidate evaluations from the clipped score of an actual committed victim. These are teardown counts including warmup. No synthesized timing or power estimate was made.

Unique simulation logs in the completed training matrix: 48. Unique test measurements: 120. Logical paired cells missing: 0. Initial download and development issues are retained in [ATTEMPTS.md](ATTEMPTS.md) and the attempts directory.

See [REPRODUCE.md](REPRODUCE.md), [workloads.csv](workloads.csv), [config.json](config.json), [review](REVIEW.md), and the SHA-256 inventory.

## Matched interpretation

The 4,096-unit placebo reproduced all 12 primary raw-feedback counter pairs and all five reused-diagnostic IPC pairs. The performance-only controller selected that placebo in one seed and raw feedback in the other two. Thus its nominations and MOSAIC's raw-feedback nominations are behaviorally equivalent in these runs. Both controllers had mean mechanism cosine 0.6722 across recorded iterations. The scores address categorical mechanism overlap and do not replicate the v1 embedding plot.

On the three held-out workloads the tight cap of 256 changed IPC by +0.044% versus raw feedback, with per-workload changes of -0.216% (bwaves_s), +0.261% (GemsFDTD) and +0.087% (fotonik3d_s). It clipped more than 82,000 committed victim scores in every held-out run. The 1,024 cap changed geometric-mean IPC by -0.098% versus raw. The clipped score count alone does not establish how many actual victim identities changed. IPC is measured on the ROI, and the clipping counters include warmup.

In the five-seed reused mcf_s diagnostic, raw and placebo lost over 10% IPC in 4/5 cases. Both active caps lost over 10% in 3/5 cases. Worst observed losses were 11.746% for raw, 11.622% for the tight cap, 11.738% for the wider cap and 0.061% for the evidence gate. The bounds therefore did not provide the workload-specific protection of the evidence gate under this protocol. The reused cohort contains two prespecified seeds with known prior outcomes and three new seeds; it does not estimate a population failure rate.

The novelty and stronger-baseline milestone remains unmet. The next experiment should constrain when the learned adjustment can change a victim identity, using a matched decision gate and multi-seed scoring before nomination. Use a prespecified held-out workload panel with long enough windows to observe interventions.
