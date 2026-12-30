# MOSAIC Round 17 — Reuse after comparison censoring

A one-entry per-set ghost remembers the evicted tag after the retained comparison line is itself replaced. A later demand return of that tag is evidence of reuse, with the discarded pairwise contrast still unresolved. The study tests 16-, 32- and 64-fill ghost horizons. Horizon-matched audit runs record these events and leave the existing paired history update rule intact. Charge runs additionally subtract one unit from pooled admission credit for each late return.

## Selections and full ChampSim IPC

| Search seed | MOSAIC | Performance-only | Nearest | Uniform |
|---:|---|---|---|---|
| 1701 | 11021123_raw | 11021123_raw | 11021123_raw | 11021123_raw |
| 1702 | 11021123_g64 | 11021123_raw | 11021123_raw | 11021123_raw |
| 1703 | 11021123_raw | 11021123_raw | 11021123_raw | 11021123_raw |

Held-out windows use records [30M,35M) of Ligra CF and PARSEC fluidanimate, with 500k warmup and 4.4M measured instructions. Both workload families appeared in earlier work. The PageRankDelta and raytrace phases are reused diagnostics. All comparisons use single-core ChampSim with the same 512 KiB, 16-way configuration. Sampling seeds share trace windows. IPC is measured from instructions and cycles. The aggregation gives equal weight to matched cases.

| Cohort | Arm | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs R16 | vs performance-only | vs h4 | vs 64-fill audit |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| development | Control | 6 | +7.087% | +0.229% | +0.352% | +0.003% | +0.000% | -0.047% | -0.047% |
| development | LRU | 6 | +0.000% | -6.404% | -6.289% | -6.615% | -6.618% | -6.662% | -6.662% |
| development | MOSAIC | 6 | +7.126% | +0.265% | +0.389% | +0.040% | +0.037% | -0.011% | -0.011% |
| development | Nearest | 6 | +7.087% | +0.229% | +0.352% | +0.003% | +0.000% | -0.047% | -0.047% |
| development | R16 | 6 | +7.083% | +0.225% | +0.349% | +0.000% | -0.003% | -0.051% | -0.051% |
| development | Random | 6 | +7.087% | +0.229% | +0.352% | +0.003% | +0.000% | -0.047% | -0.047% |
| development | g16 | 6 | +7.138% | +0.276% | +0.400% | +0.051% | +0.047% | +0.000% | +0.000% |
| development | g16-audit | 6 | +7.138% | +0.276% | +0.400% | +0.051% | +0.047% | +0.000% | +0.000% |
| development | g32 | 6 | +7.138% | +0.276% | +0.400% | +0.051% | +0.047% | +0.000% | +0.000% |
| development | g32-audit | 6 | +7.138% | +0.276% | +0.400% | +0.051% | +0.047% | +0.000% | +0.000% |
| development | g64 | 6 | +7.138% | +0.276% | +0.400% | +0.051% | +0.047% | +0.000% | +0.000% |
| development | g64-audit | 6 | +7.138% | +0.276% | +0.400% | +0.051% | +0.047% | +0.000% | +0.000% |
| development | h4 | 6 | +7.138% | +0.276% | +0.400% | +0.051% | +0.047% | +0.000% | +0.000% |
| development | hawkeye | 6 | +6.711% | -0.123% | +0.000% | -0.348% | -0.351% | -0.398% | -0.398% |
| development | off | 6 | +7.083% | +0.225% | +0.349% | +0.000% | -0.003% | -0.051% | -0.051% |
| development | raw | 6 | +7.087% | +0.229% | +0.352% | +0.003% | +0.000% | -0.047% | -0.047% |
| development | shippp | 6 | +6.842% | +0.000% | +0.123% | -0.225% | -0.228% | -0.276% | -0.276% |
| fresh | Control | 6 | +6.677% | -1.408% | -1.397% | -0.029% | +0.000% | -0.165% | -0.165% |
| fresh | LRU | 6 | +0.000% | -7.579% | -7.568% | -6.286% | -6.259% | -6.414% | -6.414% |
| fresh | MOSAIC | 6 | +6.677% | -1.408% | -1.397% | -0.029% | +0.000% | -0.165% | -0.165% |
| fresh | Nearest | 6 | +6.677% | -1.408% | -1.397% | -0.029% | +0.000% | -0.165% | -0.165% |
| fresh | R16 | 6 | +6.707% | -1.380% | -1.368% | +0.000% | +0.029% | -0.137% | -0.137% |
| fresh | Random | 6 | +6.677% | -1.408% | -1.397% | -0.029% | +0.000% | -0.165% | -0.165% |
| fresh | g16 | 6 | +6.853% | -1.245% | -1.234% | +0.137% | +0.166% | +0.000% | +0.000% |
| fresh | g16-audit | 6 | +6.853% | -1.245% | -1.234% | +0.137% | +0.166% | +0.000% | +0.000% |
| fresh | g32 | 6 | +6.853% | -1.245% | -1.234% | +0.137% | +0.166% | +0.000% | +0.000% |
| fresh | g32-audit | 6 | +6.853% | -1.245% | -1.234% | +0.137% | +0.166% | +0.000% | +0.000% |
| fresh | g64 | 6 | +6.853% | -1.245% | -1.234% | +0.137% | +0.166% | +0.000% | +0.000% |
| fresh | g64-audit | 6 | +6.853% | -1.245% | -1.234% | +0.137% | +0.166% | +0.000% | +0.000% |
| fresh | h4 | 6 | +6.853% | -1.245% | -1.234% | +0.137% | +0.166% | +0.000% | +0.000% |
| fresh | hawkeye | 6 | +8.188% | -0.012% | +0.000% | +1.387% | +1.417% | +1.249% | +1.249% |
| fresh | off | 6 | +6.707% | -1.380% | -1.368% | +0.000% | +0.029% | -0.137% | -0.137% |
| fresh | raw | 6 | +6.677% | -1.408% | -1.397% | -0.029% | +0.000% | -0.165% | -0.165% |
| fresh | shippp | 6 | +8.200% | +0.000% | +0.012% | +1.399% | +1.429% | +1.261% | +1.261% |

### Nominated arm by workload

| Cohort | Workload | vs LRU | vs SHiP++ | vs Hawkeye | vs R16 | vs performance-only |
|---|---|---:|---:|---:|---:|---:|
| development | pagerank | +10.379% | -0.558% | -0.291% | -0.002% | +0.000% |
| development | raytrace | +3.969% | +1.096% | +1.074% | +0.083% | +0.073% |
| fresh | cf | +13.799% | -2.797% | -2.774% | -0.057% | +0.000% |
| fresh | fluidanimate | +0.000% | +0.000% | +0.000% | +0.000% | +0.000% |

## Diagnostic evidence and ablations

| Cohort | Workload | Ghost lifetime | Eligible audit events | Opened | Late returns | Charges | IPC vs audit | Exact pairs |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| development | pagerank | 16 | 510 | 510 | 0 | 0 | +0.000% | 3/3 |
| development | pagerank | 32 | 510 | 510 | 0 | 0 | +0.000% | 3/3 |
| development | pagerank | 64 | 510 | 510 | 0 | 0 | +0.000% | 3/3 |
| development | raytrace | 16 | 94 | 93 | 1 | 1 | +0.000% | 3/3 |
| development | raytrace | 32 | 94 | 93 | 1 | 1 | +0.000% | 3/3 |
| development | raytrace | 64 | 94 | 93 | 1 | 1 | +0.000% | 3/3 |
| fresh | cf | 16 | 568 | 566 | 0 | 0 | +0.000% | 3/3 |
| fresh | cf | 32 | 568 | 556 | 0 | 0 | +0.000% | 3/3 |
| fresh | cf | 64 | 568 | 537 | 0 | 0 | +0.000% | 3/3 |
| fresh | fluidanimate | 16 | 0 | 0 | 0 | 0 | +0.000% | 3/3 |
| fresh | fluidanimate | 32 | 0 | 0 | 0 | 0 | +0.000% | 3/3 |
| fresh | fluidanimate | 64 | 0 | 0 | 0 | 0 | +0.000% | 3/3 |

Counts include warmup. Audit counts reflect behavior with unchanged early credit, while charge counts can follow a different later trajectory. Retained replacement, slot capacity, expiry, live tickets, nondemand reinsertion, and vetoes are available in [credit-events.csv](credit-events.csv). Per-pair instruction/cycle and hit counts are in [paired.csv](paired.csv).

The [training activation counters](training-ghost-by-workload.csv) document the contexts that supplied late events during search. There is no matched training audit panel for estimating the IPC effect of charging those events.

The per-set ghost array adds 8,192 native bytes for complete tags and expiry counters in the 512-set cache. The policy struct grew by 8,256 native bytes including instrumentation and alignment. The added operations are a slot lookup per callback when enabled, a bounded decrement or cancellation, and a counter update on a charged return. These are simulator representation costs. Hardware timing and area were not synthesized.

## Similarity across proposal histories

| Controller | Measured points | Mean mechanism cosine | Range | Missing |
|---|---:|---:|---:|---:|
| MOSAIC | 27 | 0.629 | 0.507–0.837 | 0 |
| Control | 27 | 0.636 | 0.507–0.837 | 0 |
| Nearest | 27 | 0.632 | 0.507–0.837 | 0 |
| Random | 27 | 0.635 | 0.507–0.837 | 0 |

See [ghost outcomes](ghost-evidence.svg), [IPC](ipc.svg), [proposal similarities](trajectories-cosine.svg), and [training scores](trajectories-ipc.svg). The v1 Figure 2 comparison is qualitative. The current nearest-prior mechanism cosine uses a different representation from that figure. Every proposal, including losing, overlapping and missing outcomes, is preserved in the experimental record.

Missing logical evaluation cells: 0. No LLM was called. See [METHOD.md](METHOD.md), [REVIEW.md](REVIEW.md), and [REPRODUCE.md](REPRODUCE.md).
