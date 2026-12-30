# MOSAIC Round 18 — Correcting credit after an apparent win

A demand hit to the retained line earns the inherited reward and can open a ghost for the evicted line. If the actual victim is requested again within the horizon, the charge arm deducts one unit of pooled credit. This is a delayed penalty, even after intervening updates or saturation, and does not exactly roll back the original update. Audit arms record the same kind of event without changing credit.

Full ChampSim ROIs completed: 78/78 development and 120/120 confirmation. CF and fluidanimate use new nonoverlapping phases of familiar trace families. Three seeds per phase share the input window. IPC is native ROI instructions divided by cycles, with equal-weight paired geometric means.

| Search | Seed 1801 | Seed 1802 | Seed 1803 |
|---|---|---|---|
| MOSAIC | 11021123_raw | 11021123_raw | 11021123_raw |
| Performance-only | 11021123_raw | 11021123_raw | 11021123_raw |
| Nearest | 11021123_raw | 11021123_raw | 11021123_raw |
| Uniform | 11021123_raw | 11021123_raw | 11021123_raw |

| Cohort | Nominee | Cases | vs LRU | vs SHiP++ | vs Hawkeye | vs previous MOSAIC | vs matched performance-only |
|---|---|---:|---:|---:|---:|---:|---:|
| all | MOSAIC | 6/6 | +5.743% | -0.981% | -0.965% | +0.036% | +0.000% |
| all | Performance-only | 6/6 | +5.743% | -0.981% | -0.965% | +0.036% | +0.000% |
| all | Nearest | 6/6 | +5.743% | -0.981% | -0.965% | +0.036% | +0.000% |
| all | Uniform | 6/6 | +5.743% | -0.981% | -0.965% | +0.036% | +0.000% |
| all | R17 | 6/6 | +5.705% | -1.017% | -1.000% | +0.000% | -0.036% |
| cf | MOSAIC | 3/3 | +11.816% | -1.953% | -1.920% | +0.072% | +0.000% |
| cf | Performance-only | 3/3 | +11.816% | -1.953% | -1.920% | +0.072% | +0.000% |
| cf | Nearest | 3/3 | +11.816% | -1.953% | -1.920% | +0.072% | +0.000% |
| cf | Uniform | 3/3 | +11.816% | -1.953% | -1.920% | +0.072% | +0.000% |
| cf | R17 | 3/3 | +11.736% | -2.023% | -1.991% | +0.000% | -0.072% |
| fluidanimate | MOSAIC | 3/3 | +0.000% | +0.000% | +0.000% | +0.000% | +0.000% |
| fluidanimate | Performance-only | 3/3 | +0.000% | +0.000% | +0.000% | +0.000% | +0.000% |
| fluidanimate | Nearest | 3/3 | +0.000% | +0.000% | +0.000% | +0.000% | +0.000% |
| fluidanimate | Uniform | 3/3 | +0.000% | +0.000% | +0.000% | +0.000% | +0.000% |
| fluidanimate | R17 | 3/3 | +0.000% | +0.000% | +0.000% | +0.000% | +0.000% |

## Mechanism activation and matched audit

Counters include warm-up. Multiple parents, horizons and seeds can observe the same underlying access.

| Workload | Horizon | Audit opportunities | Audit late returns | Charge updates | Exact measured counter pairs |
|---|---:|---:|---:|---:|---:|
| cf | 4 | 0 | 0 | 0 | 6/6 |
| cf | 16 | 0 | 0 | 0 | 6/6 |
| cf | 64 | 0 | 0 | 0 | 6/6 |
| fluidanimate | 4 | 0 | 0 | 0 | 6/6 |
| fluidanimate | 16 | 0 | 0 | 0 | 6/6 |
| fluidanimate | 64 | 0 | 0 | 0 | 6/6 |

Charge-minus-audit paired IPC ranged from +0.0000% to +0.0000%.
The full tag and lifetime array is 8,192 native bytes over a design without ghost state. Round 18 reuses the same allocation as Round 17. Enabled lookup checks one slot on callbacks, with decrement/cancel logic and a bounded update on a charged return. No synthesized cost or integrated timing estimate is claimed.

## Proposal trajectories

| Arm | Measured points | Missing | Mean mechanism cosine | Range |
|---|---:|---:|---:|---:|
| MOSAIC | 24 | 0 | 0.511 | 0.474–0.612 |
| Performance-only | 24 | 0 | 0.505 | 0.474–0.612 |
| Nearest | 24 | 0 | 0.494 | 0.474–0.612 |
| Uniform | 24 | 0 | 0.511 | 0.474–0.612 |

See [similarity trajectories](similarity.svg), [IPC plot](ipc.svg), [proposal ledger](proposals.csv), and [paired audit results](ablation.csv). The overlap and losses are retained. The comparison to Figure 2 of v1 is qualitative because this binary mechanism vocabulary and reference bank differ from the original representation. No model was invoked.

## Interpretation

The supplied correction combines familiar ghost history with a different enrollment trigger. It does not establish a substantially distinct replacement family. Search selected from the supplied candidates. The next discriminating test should record whether observed second returns alter actual victim decisions near the admission threshold, and compare against a lightweight regret mechanism under the same storage budget on another workload family.
