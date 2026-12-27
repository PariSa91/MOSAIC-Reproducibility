# MOSAIC Search Round 07 — 2026-12-27
**Continue: milestone not achieved.** Full ChampSim timing (retired instructions / cycles), no cache-only replay. Implemented bounded delayed regret (four concurrent tickets/set, 8/32-fill window, sampled one in four eligible commits), explicit retained-way/address/generation checks, and demand-probation clean-victim choice. Non-demand reinsertion, retained replacement and expiry censor learning. Two UBSan synthetic tests verify repeated uncommitted probes, concurrent delayed resolution, both credit directions, capacity, expiry, generation checks, probation filtering, retained replacement, writeback reinsertion and sampling. They validate code semantics, not hardware performance.
Verified entire nested Round06 history and separately retrieved continuation kit. 504 full simulator attempts: 504 complete, 0 missing/failed. All complete log hashes, instructions/cycles, IPC, and hit/access/miss counts verified. 56/56 exact parity comparisons (typed/native LRU, R6 static typed controls and prior R5 stream). 420/420 ticket accounting checks and 420/420 offer checks passed. Architecture remains 512 KiB single-core/no prefetcher; archived native reference ports, not independently validated ideal implementations.
30 configurations, three seeds (8021–8023), four matched controllers, 20 sequential proposals plus a fixed initial observation per seed/arm. 240 proposal actions plus 12 identical initial observations, physical simulations shared for duplicate policies. Search objective fixed before outcomes: half mean and half minimum IPC/LRU across mcf, facesim, Components development windows. All three MOSAIC, performance-only and nearest-neighbor runs select the same 11021123_6100 policy (one-fill best-clean queue-price feedback, no long-horizon ticket), training score 1.016472. Random selected same in two seeds, 11021123_6121 in one. No new LLM inference; all primitives supplied, controller selects parameters. New delayed variants were not selected. Comparison with R6 matches the earlier seed-index selection (clean, stream, clean), not a newly optimized R6.
## IPC geometric-mean uplift
Equal weights across workloads and matched seed choices; shared policies are not independent simulation replications. Training separate, reused test panels are development data. CPU17 is a new-to-local trace panel nominated after training selection and before test results were inspected. No filtering on results.
| Panel | vs LRU | vs SHiP++ | vs Hawkeye | vs matched zero-novelty | vs Round06 | vs fixed same rule |
|---|---:|---:|---:|---:|---:|---:|
| W2_dev (6/6 seed-app pairs) | +2.969% | +0.971% | +0.644% | +0.000% | -0.860% | -0.058% |
| Athena_dev (6/6 seed-app pairs) | +6.378% | -0.681% | -0.361% | +0.000% | -2.420% | +0.000% |
| NewLater (9/9 seed-app pairs) | +0.000% | +0.000% | +0.000% | +0.000% | +0.000% | +0.000% |
| NewCanneal (3/3 seed-app pairs) | +0.601% | +0.009% | +0.309% | +0.000% | -0.253% | -0.019% |
| CPU17 (9/9 seed-app pairs) | +6.462% | +3.559% | +2.582% | +0.000% | +3.240% | +0.003% |

### Per-workload results
| Panel / app | vs LRU | vs SHiP++ | vs Hawkeye | vs R6 | total hit Δ (pp) | demand hit Δ (pp) |
|---|---:|---:|---:|---:|---:|---:|
| Athena_dev / ligra_CF | +3.519% | +1.497% | +2.161% | -0.007% | -0.184 | 0.181 |
| Athena_dev / ligra_PageRankDelta | +9.315% | -2.811% | -2.821% | -4.774% | -32.540 | 0.000 |
| CPU17 / cam4_s | +0.000% | +0.000% | +0.000% | +0.000% | 0.000 | 0.000 |
| CPU17 / mcf_s | +18.028% | +9.974% | +6.790% | +8.835% | 12.064 | 13.455 |
| CPU17 / xalancbmk_s | +2.235% | +0.987% | +1.085% | +1.104% | 3.235 | 3.784 |
| NewCanneal / canneal | +0.601% | +0.009% | +0.309% | -0.253% | -15.042 | -0.561 |
| NewLater / BFS | +0.000% | +0.000% | +0.000% | +0.000% | 0.000 | 0.000 |
| NewLater / PageRankDelta | +0.000% | +0.000% | +0.000% | +0.000% | 0.000 | 0.000 |
| NewLater / facesim | +0.000% | +0.000% | +0.000% | +0.000% | 0.000 | 0.000 |
| W2_dev / lbm | +3.008% | +1.078% | +1.190% | -0.203% | -30.632 | 0.000 |
| W2_dev / milc | +2.930% | +0.865% | +0.100% | -1.512% | -8.788 | 0.000 |

## Delayed feedback ablation
On development mcf, Round07 best-clean one-fill used 29 updates / 47,365 tickets (0.061%); its sampled 32-fill counterpart used 48 / 11,293 (0.425%); 340 overflow, 34,918 skipped. Thus delayed/sampled configuration increases feedback yield but lowers mcf IPC compared with short horizon (0.212623 vs 0.212767). This comparison changes both sampling and horizon. For a cleaner horizon-only comparison see 8 vs 32 sampled pairs in diagnostic.csv; fixed price/short and long-vs-fixed, probation, and sampling comparisons all included. Unsampled probation 32-fill yielded 100 / 19,849 on mcf but 29,060 capacity drops and lower IPC. No proof of meaningful positive adaptive contribution. Counters include warmup, whereas IPC/hit rates are ROI.
| Panel | Newest sampled 32 vs sampled 8 (R5 parent) | Probation sampled 32 vs sampled 8 (R5 parent) | Best 32 sampled vs short (R5 parent) |
|---|---:|---:|---:|
| training | -0.020% | +0.039% | -0.022% |
| W2_dev | +0.008% | +0.008% | -0.099% |
| Athena_dev | +0.000% | +0.000% | +0.000% |
| NewLater | +0.000% | +0.000% | +0.000% |
| NewCanneal | -0.146% | +0.022% | -0.003% |
| CPU17 | -0.003% | +0.005% | -0.010% |

## Figure 2 hypothesis
Measured descriptive six-block mechanism-feature cosine (not original source embedding nor independent review). Expanded descriptors for new mechanisms were fixed before search outcomes. Per-arm proposal means (excluding initial fixed observation):
- Control: 0.67882; 3/60 below .55, 8/60 at or above .78; 0 missing rewards.
- MOSAIC: 0.66690; 3/60 below .55, 4/60 at or above .78; 0 missing rewards.
- Nearest: 0.66744; 4/60 below .55, 8/60 at or above .78; 0 missing rewards.
- Random: 0.66173; 8/60 below .55, 9/60 at or above .78; 0 missing rewards.
All arms enter the <.55 descriptor region at least once. Random mean is lower than MOSAIC; overlap and reversals retained. There is no evidence of uniquely periodic novelty from MOSAIC. Every measured trajectory in trajectories.pdf and proposals.csv; no smoothing, fitting or artificial measurements. Similarity thresholds are descriptive, not calibrated across metrics. Mechanism assessment made before outcomes: delayed contextual regret is a testable recombination, not substantial independently verified novelty; clean probation incremental. Claims of priority not made.

## Overhead and next experiment
Four tickets per set in full adaptive design, each two line tags, retained generation, way, countdown, context and direction. Conservative 42-bit full-line tags + 32-bit generation + 4-bit way + 6-bit lifetime + 3-bit context + 1-bit sign = 130 bits × 2048 ≈32.5 KiB, plus 1 KiB demand-seen state, 128 B sample phase and 4 B context table; generation encoding could be reduced with bounded lifetime but has not been implemented or validated. A one-ticket horizon-1 implementation may need less, but actual binary allocates four slots. Host object 1,341,064 B includes large inherited structures and is not circuit overhead. No timing/area/power synthesis. Maximum 4 ticket checks per set event, victim comparator scans 16 ways. No demand reuse proof from the writeback traffic reduction.
Next: pursue a distinct credit mechanism measuring actual writeback interference/cost rather than relying only on rare re-reference, with independent utility counter for dirty evictions and a demand-miss safety signal. Pre-register a longer or more active fresh CPU2017/other-suite split, preferably demand-reuse and dirty-eviction-active windows chosen on separate baseline data only. Keep LRU with identical cost rule, fixed controller, previous MOSAIC, and stronger baselines. Reused windows remain development. No edits, publication or submission.

## Key finding: new-local held-out performance is from the inherited parent, not novelty scoring
Across all seven additional local windows (21 seed-app choices), descriptive equal-weight geometric mean MOSAIC uplift was +2.808% over LRU, +1.511% over SHiP++, +1.143% over Hawkeye, +0.000% over identical performance-only, +1.339% over Round06, -0.113% over ungated inherited parent. This combines distinct new-local windows only and does not imply an untouched suite: the canneal phase lies within prior Perplexity evaluation interval; CPU17 is new to archived local experiments, with mcf a revised version of the development benchmark. Across CPU17, the inherited ungated parent itself achieves +6.778% vs LRU, exceeding the selected R7's +6.462%; R7 is -0.296% against that parent and +0.003% compared with fixed price. Thus the 6.46% result cannot be credited to the new delayed mechanism or novelty guidance. mcf_s has 46,768 load hits for selected R7 vs zero LRU, but ungated inherited parent has 53,176, SHiP++ 56,173 and Hawkeye 64,504; despite more hits than LRU, the IPC advantage cannot be explained by hit count alone. Full counters retained. CPU17 is an encouraging held-out performance observation and a strong new baseline, not success on the novelty milestone. Prior art analysis supports at most incremental/recombination novelty. No independent human panel, no claim of SOTA on other configs.
