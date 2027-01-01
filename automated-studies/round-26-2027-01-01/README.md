# MOSAIC continuation round 26 — disjoint outstanding feedback
**January 1, 2027.** Full ChampSim experiment; 8 parity, 114 development and 171 later-phase confirmation invocations, all complete. No LLM endpoint called. The search operated on a manually supplied catalogue of policies with matching budgets. All 12 nominations from four controllers and three search seeds selected the inherited native policy; none selected the new representation. See PLAN.md for the frozen decisions and REVIEW.md for the independent-of-performance mechanism assessment.

## Measured results
Geometric mean of instructions/cycles across three runtime seeds and three windows: WRF [170M,173M), Streamcluster [179M,182M), Ligra BC [49M,52M). These are new nonoverlapping phases of previously used workloads, not previously unseen workload families. Each full simulation used 400k warmup and 2.5M measured instructions. Hit-rate columns are equal-weight arithmetic means of per-run LLC rates; demand = LOAD+RFO.

| Policy | IPC | IPC change vs LRU | Total hit rate | Demand hit rate |
|---|---:|---:|---:|---:|
| LRU | 0.762455 | 0.000% | 19.088% | 0.106% |
| SHiP++ | 0.765983 | +0.463% | 17.017% | 0.184% |
| Hawkeye | 0.767874 | +0.711% | 18.953% | 0.180% |
| R25 native / all selected controllers | 0.768069 | +0.736% | 18.968% | 0.136% |
| Fixed probe | 0.768599 | +0.806% | 19.050% | 0.132% |
| Runner head, one slot | 0.768599 | +0.806% | 19.050% | 0.132% |
| Runner head, two slots | 0.768599 | +0.806% | 19.050% | 0.132% |
| Cold head, two slots (post-hoc highest) | 0.768609 | +0.807% | 19.049% | 0.131% |

The highest confirmatory catalogue candidate is *not* a search-selected policy. It is +0.343% over SHiP++, +0.096% over Hawkeye, and +0.070% over the nominated native; its matched single-slot improvement is +0.00122%, and its margin over fixed probe is +0.00122%. No threshold is met. The new mechanism is supplied rather than LLM-invented; the review classifies it as incremental.

## Diagnostic mechanism evidence
A second identity-disjoint feedback ticket yielded 96 labels rather than 77 (+24.7%) in the runner/head comparison; 96,492 versus 89,551 opened tickets (+7.7%); exact equal 6,500 probes and 6,500 actual replacement changes. No permission block passed; IPC and all hit rates were identical. In WRF, openings increased from 8,876 to 12,250 with *zero* labels in both settings. BC offered no pairs. All usable comparison labels came from Streamcluster. The cold/head two-slot variant passed one block and had 102 vs 82 labels; actual intervention and opportunity counts can diverge after adaptation (6,501 vs 6,500 scheduled probes; 8,036 vs 6,500 total replacement changes). The logical extra storage of two-slot mode is 12 KiB; actual implementation reserves the two-slot array even in one-slot mode. The matched runner experiment gives no evidence that extra capacity improves performance. Longer horizon and wider score margin do not rescue IPC.

The nonzero IPC gain of runner/head over native also occurs with the fixed probe controller, so it cannot be credited to learning. All policies tie LRU on BC. The selected native achieves +1.598% WRF, +0.617% Streamcluster, 0% BC relative to LRU. The new cold/head variant achieves +1.598%, +0.829%, 0% respectively. All training and confirmation outcomes, including losses and overlaps, are retained. Mechanism-tag cosine traces in similarity.svg are measured descriptor evaluations of every realized proposal, not v1 curves, code embeddings, or independent reviewer scores. No selection used curve resemblance.

## Next experiment
The barrier is label eligibility rather than simply the number of outstanding records. Test a bounded, identity-deduplicated demand-only history that observes repeated demand references even after retained-line eviction, with separately attributable stale/censor labels and matched fixed-probe / no-learning controls. Preselect fresh workload families with appreciable demand LLC reuse and turnover using criteria measured only on development traces. Do not select the confirmation set for favorable performance. No paper edit from this incremental null/near-null outcome.

## Reproducibility
REPRODUCE.md describes the exact simulator, sources, settings and run commands. All per-invocation logs, hashes, seeds and counters are preserved, with no model endpoint calls; raw logs use lossless encoding. Detailed reproduction records: catalog.json, run-manifest.jsonl, full-logs/, counters/, selection.sha256, proposals.csv, menus.json, per-workload aggregate.csv, ablation.csv. The private continuation archive contains the complete previous archive and actual simulator binaries/windows. No restricted trace binaries or credentials in the public record.
