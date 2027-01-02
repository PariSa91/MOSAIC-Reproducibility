# MOSAIC Round 30 — longer, censor-aware clean-sacrifice histories
2027-01-02. Full ChampSim, one core, 512 KiB LLC, 16 ways, no prefetchers. Prior R29 archive byte-exact. 12 exact parity invocations, 114 training, 342 diagnostic: all 468 completed, no failed simulations; six matched old/new parity pairs exactly agree on instructions, cycles, LLC total/load/RFO counts. All four controllers nominate after training and before diagnostic. Metrics use exact ROI instructions/cycles; counters emitted by policy include warmup and ROI. Training 3 workloads × 2 seeds; diagnostics 6 workloads × 3 seeds, including 4 reused windows and 2 additional phases in previously seen families. No new-family claim.
## Findings
| Policy / search | IPC vs LRU (geomean %) | Total LLC hit rate (%) | Demand hit rate (%) |
|---|---:|---:|---:|
| LRU | 0.0000 | 23.7314 | 0.3305 |
| SHiP++ | -0.1607 | 19.3115 | 0.3945 |
| Hawkeye | -0.1485 | 19.3824 | 0.4039 |
| Prior native R29 | 1.7516 | 19.9176 | 0.2997 |
| Prior R29 training winner | 1.6138 | 19.8883 | 0.2877 |
| 128-fill return-only | 1.7516 | 19.9176 | 0.2997 |
| 128-fill decaying early-return-only | 1.7516 | 19.9176 | 0.2997 |
| MOSAIC search finalists | 1.6441 | 19.9127 | 0.3021 |
| Performance-only finalists | 1.6441 | 19.9127 | 0.3021 |
| Nearest finalists | 1.6441 | 19.9127 | 0.3021 |
| Uniform finalists | 1.6455 | 19.9074 | 0.3034 |

No milestone. Against their horizon-matched observe-only controls, both 32/128-fill return-only and decaying early-return-only give exactly zero change in all 18 diagnostic pairs. On training, 128-fill return-only gives +0.0308% vs observe-only (4 wins, 1 tie, 1 loss); not independent confirmation. MOSAIC matches performance-only exactly, and uniform is marginally higher. Inherited native method, not new mechanism, supplies +2.6388% on four reused phases; six-window mean +1.7516%. Both additional phases tie all methods including LRU on timing, hits and zero ghost openings, so not discriminating. These are distinct phases [30,33M) Facesim and [12,15M) Ligra Components-Shortcut, previously seen workloads; 3 runtime seeds each, deterministic outcomes. No evidence of generalization to fresh workloads.
## Counter diagnosis
On the 18 diagnostic runs, the plain 8-fill observer opens 5,466 histories (4 returns, 3,992 expirations, 1,470 live); the 32-fill observer opens 3,163 (2 returns, 25 expirations, 3,136 live); the 128-fill observer opens 3,162 (2 returns, no expirations, 3,160 live). Zero late returns at both longer horizons. Skipped openings rise from 11,700 to 14,004; scarce turnover leaves the single ghost slot occupied rather than creating informative return observations. Return-only credit makes only two updates and decay never fires. Training's 128-fill observer records 81 late returns of 115 total, but diagnostic phases do not support transfer. Longer observation horizon alone is not an effective repair in these windows. These observations are conditional on policy, placement and workloads, not counterfactual evidence. Overhead 5.125 KiB logical ghost state, 5.5 KiB physical arrays; no RTL or power measurement. All labels and matched comparisons in credit-labels.csv and credit-contrasts.csv; all outcomes and per-workload means in aggregate.csv, per-run counter records and partition-aggregate.csv. Similarity.svg plots every measured proposal trajectory (tag cosine, not independent reviewer judgment). No LLM calls; mechanisms supplied by researcher, local numerical controllers selected catalogue candidates.
## Next test
Freeze a two-slot or bounded sampled rotating history allocation, with same total metadata budget and occupancy-matched control. Select high-turnover non-SPEC phases before seeing MOSAIC performance; report all excluded/no-op cases. Consider a distinct mechanism only if matched effect and fresh workload performance justify it. No manuscript change this round: no independent confirmation or meaningful new performance gain; the extended-horizon diagnostic reinforces the already reported sparse-feedback issue.
