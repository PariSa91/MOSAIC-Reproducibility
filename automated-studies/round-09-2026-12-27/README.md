# MOSAIC Search Round 09 — 2026-12-27

## Setup and outcome
Full ChampSim simulation, not replay. 512 KiB, 16-way, 64-byte lines, one core, no prefetch. 200k warmup, 2.2M ROI instructions; ratios computed from exact instructions/cycles. ChampSim c411b88755a341f4795993c194b76071e4fbdc55 with archived reporting repair and native reference ports. R8 predecessor and nested continuation history verified. All mechanisms supplied by experimenter; no LLM inference, no model prompts or responses exist for this round. Reviewer-style pre-outcome grade 2/3, not a claim of priority or strong independent novelty.
294 planned simulator jobs; status: {'complete': 294}. 3/3 typed vs native LRU parity checks. UBSan unit test passed. Counter accounting and log/input binary hashes checked. Three frozen fresh-to-local-study windows (wrf, libquantum, another cactu phase), three reused development windows; training on mcf, canneal, cactu_s3477. Three search seeds, shared 18-candidate catalog, 14 proposals + common initial observation per search arm. Runtime three fixed test seeds; deterministic reference repeats are not independent physical trials.

## Training nominations
| Search seed | MOSAIC | Performance-only | Nearest | Random | MOSAIC training score |
|---:|---|---|---|---|---:|
| 9101 | 11021123_g316 | 11021123_g316 | 11021123_g316 | 11021123_g364 | 1.01440007 |
| 9102 | 11021123_g316 | 11021123_g316 | 11021123_g316 | 11021123_g316 | 1.01440007 |
| 9103 | 11021123_g316 | 11021123_g316 | 11021123_g316 | 11021123_g316 | 1.01440007 |

## Matched IPC changes
Each aggregate is equal-weight geometric mean of paired ratios on defined workload/seed rows. Reference ports are the archived implementations; all methods use matched simulator configuration. Off, Signature, Age, Joint and Ungated are selected-parent ablations.
| Panel | Arm | Complete | vs LRU | vs SHiP++ | vs Hawkeye | vs R8 | vs Control | vs Off |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| development | Age | 9/9 | +8.066% | +4.181% | +2.942% | +0.020% | +4.383% | +0.020% |
| development | Control | 9/9 | +3.529% | -0.194% | -1.380% | -4.180% | +0.000% | -4.180% |
| development | Joint | 9/9 | +3.529% | -0.194% | -1.380% | -4.180% | +0.000% | -4.180% |
| development | MOSAIC | 9/9 | +3.529% | -0.194% | -1.380% | -4.180% | +0.000% | -4.180% |
| development | MatchedLRU | 9/9 | +0.289% | -3.317% | -4.466% | -7.179% | -3.129% | -7.179% |
| development | Nearest | 9/9 | +3.529% | -0.194% | -1.380% | -4.180% | +0.000% | -4.180% |
| development | Off | 9/9 | +8.045% | +4.160% | +2.922% | +0.000% | +4.362% | +0.000% |
| development | Random | 9/9 | +3.586% | -0.138% | -1.325% | -4.127% | +0.055% | -4.127% |
| development | Signature | 9/9 | +3.559% | -0.164% | -1.351% | -4.152% | +0.030% | -4.152% |
| development | Ungated | 9/9 | +2.909% | -0.791% | -1.970% | -4.754% | -0.599% | -4.754% |
| fresh | Age | 9/9 | +1.819% | +0.975% | +1.026% | -0.011% | +0.049% | -0.011% |
| fresh | Control | 9/9 | +1.769% | +0.926% | +0.977% | -0.060% | +0.000% | -0.060% |
| fresh | Joint | 9/9 | +1.769% | +0.926% | +0.977% | -0.060% | +0.000% | -0.060% |
| fresh | MOSAIC | 9/9 | +1.769% | +0.926% | +0.977% | -0.060% | +0.000% | -0.060% |
| fresh | MatchedLRU | 9/9 | +0.264% | -0.567% | -0.517% | -1.538% | -1.479% | -1.538% |
| fresh | Nearest | 9/9 | +1.769% | +0.926% | +0.977% | -0.060% | +0.000% | -0.060% |
| fresh | Off | 9/9 | +1.830% | +0.986% | +1.037% | +0.000% | +0.060% | +0.000% |
| fresh | Random | 9/9 | +1.790% | +0.947% | +0.997% | -0.039% | +0.021% | -0.039% |
| fresh | Signature | 9/9 | +1.776% | +0.933% | +0.983% | -0.053% | +0.007% | -0.053% |
| fresh | Ungated | 9/9 | +1.222% | +0.383% | +0.434% | -0.597% | -0.538% | -0.597% |

## Selected MOSAIC per workload
| Panel | Workload | Mean IPC | vs LRU | vs R8 | Demand hit | Total hit |
|---|---|---:|---:|---:|---:|---:|
| development | lbm | 0.606988 | +3.092% | -0.351% | 0.040% | 14.936% |
| development | mcf_s | 0.152796 | +4.438% | -11.712% | 8.975% | 9.430% |
| development | milc | 0.463052 | +3.062% | -0.002% | 0.000% | 16.906% |
| fresh | cactu4004 | 0.864288 | +3.368% | -0.179% | 53.317% | 55.678% |
| fresh | libquantum | 0.562473 | +1.754% | +0.000% | 0.000% | 5.496% |
| fresh | wrf | 1.120862 | +0.210% | +0.000% | 0.000% | 16.599% |

## Resident-interval observations (includes warmup)
Each sampled full-fill interval observes 16 resident-line outcomes; repeated exposures and shared state are correlated. Positive is at least one demand hit since the preceding full fill (or insertion). This is not a counterfactual eviction label. R8 ticket return counts and these observations have different denominators.
| Panel | Workload | Sampled intervals | Observations | Positive exposures | Nonneutral committed choices |
|---|---|---:|---:|---:|---:|
| development | lbm | 69179 | 1106864 | 20 | 276639 |
| development | mcf_s | 252910 | 4046560 | 23525 | 1012328 |
| development | milc | 40726 | 651616 | 0 | 164578 |
| fresh | cactu4004 | 3777 | 60432 | 5680 | 15153 |
| fresh | libquantum | 35329 | 565264 | 0 | 142460 |
| fresh | wrf | 259 | 4144 | 0 | 1197 |

## Mechanism similarities (not v1 code cosine)
| Controller | Mean cosine | <0.55 | >=0.78 | Missing training measurement |
|---|---:|---:|---:|---:|
| Control | 0.68162 | 0/42 | 1/42 | 0 |
| MOSAIC | 0.68141 | 0/42 | 1/42 | 0 |
| Nearest | 0.67164 | 0/42 | 1/42 | 0 |
| Random | 0.68517 | 0/42 | 3/42 | 0 |

All methods and trajectories shown, no interpolation, smoothing or fitting to the prior paper. This is a categorical mechanism cosine only; local controllers are not reproductions of full AlphaEvolve, FunSearch or GoT.

## Hardware cost estimate
Joint table 2048 x 8 bits = 2 KiB; signature only 512 B; age only 4 B. Per-line interval bit 512 x 16 = 1 KiB; 64-bit seed and fill index needed (fill index already inherited); joint incremental storage approx. 3 KiB plus sampler logic, not including prior metadata. Candidate selection reads one table entry per way; sampled fill makes 16 read-modify-writes (mean ~4 updates/full fill under uniform 1/4 sampling), with possible same-key collisions. An actual hardware design may serialize or bank these. No latency, area or power synthesis. Host counters and object size are separate.

## Conclusion
Selected MOSAIC fresh panel: +1.769% vs LRU, +0.926% vs SHiP++, +0.977% vs Hawkeye, -0.060% vs R8, +0.000% vs matched performance-only and -0.060% vs no resident-feedback. No claim of independent originality or novelty-guided performance advantage if selectors converge. Inspect per-workload outcomes and ablations before interpreting pooled means.
Milestone criteria require >=2% vs LRU, >=0.5% vs both stronger baselines and matched performance-only, and identifiable distinct mechanism contribution on fresh workloads. Any apparent wins outside the frozen primary contrast are exploratory. All outcomes retained.
Next: use progress-aware, clock-normalized event credit rather than equal hit flags: e.g. demand miss latency/stall-weighted reuse signals with identical fixed-price and feature controls. Freeze new workloads and compare matched controls; inherited gains are not credit-assignment gains.

## Diagnostic insight and disposition
**Milestone not met; continue.** All three MOSAIC, control and nearest controllers chose exactly the same joint-signature/age policy with weight 16. On fresh windows the selected policy is -0.060% against both R8 and its identical no-feedback counterpart; the two baseline improvements are inherited. On reused mcf_s the joint estimator loses 11.712% IPC against that same no-feedback policy, and signature-only loses 11.735%; age-only gains 0.059%. Demand hit rate changes from 13.519% (off) to 8.975% (joint), whereas age-only retains 13.661%. This is a matched diagnostic, not proof of the cause of the signature loss. Lower DRAM writes do not salvage IPC. The two new-to-local-study wrf and libquantum windows produce zero positive sampled resident demand-hit exposures, despite 4,144 and 565,264 total exposures across the three seeds respectively; the new cactu phase gives 5,680 positive among 60,432. More observation opportunities do not ensure informative labels. A sensible follow-up is exposure-count-gated or zero-positive fallback, plus a two-rate (hit benefit versus writeback cost) controller measured against an identical fallback control. No new positive novelty separation: mean cosine 0.68141 MOSAIC vs 0.68162 control, 0/42 below .55 for each, not the old code cosine.
