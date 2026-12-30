# MOSAIC Round 19 · Symmetric reuse feedback

The inherited policy competes with a margin-bounded oldest-line challenger. One timed race per set observes the first demand reuse of the evicted or retained line. It can train after either eviction choice. Full ChampSim instructions and cycles are the performance evidence. Policy event counters include warmup.

Completed simulations by cohort: {'training': {'complete': 102}, 'fresh': {'complete': 102}}. Zenodo returned HTTP 429 for BC and facesim. Confirmation uses [40M,45M) slices of CF and fluidanimate, both familiar workload families. Earlier Round 17 and Round 18 windows end at 40M. Shared windows across execution seeds are repeated policy-seed trials, not independent workload samples.

| Controller | 1901 | 1902 | 1903 |
|---|---|---|---|
| MOSAIC | regret3072 | probe3072 | probe3072 |
| Performance-only | probe3072 | probe3072 | probe3072 |
| Nearest | probe3072 | probe3072 | probe3072 |
| Uniform | probe3072 | probe3072 | regret3072 |

Paired geometric mean changes in IPC. See aggregate.csv for per-workload breakdown and coverage.

| Nomination | vs LRU | vs SHiP++ | vs Hawkeye | vs Round 18 | vs performance-only |
|---|---:|---:|---:|---:|---:|
| MOSAIC | +5.3930% | -1.0489% | -0.9443% | -0.4478% | +0.0000% |
| Performance-only | +5.3930% | -1.0489% | -0.9443% | -0.4478% | +0.0000% |
| Nearest | +5.3930% | -1.0489% | -0.9443% | -0.4478% | +0.0000% |
| Uniform | +5.3930% | -1.0489% | -0.9443% | -0.4478% | +0.0000% |

The engine allocates 12,296 native bytes for 512 race slots and eight signed counters. The event path checks one slot and, at a settled eligible label, updates at most one counter. The candidate path adds one 16-way oldest search. Counters and simulator bookkeeping are excluded from this state estimate. Area, latency and power have not been synthesized.

The mechanism plot shows the binary-descriptor cosine to the nearest prior-art reference at every measured proposal. It is a qualitative check of the v1 Figure 2 hypothesis. It uses a different representation and cannot reproduce its scale. Overlaps and gaps are retained. No local or remote LLM was called, so there are no prompts, responses or model checkpoints for this round.

See [the verification and ablation tables](ablation.csv), [the IPC figure](ipc.svg), [the similarity figure](similarity.svg), and [the proposal history](proposals.csv).

## Interpretation

| Workload | MOSAIC vs LRU | vs Round 18 | vs performance-only |
|---|---:|---:|---:|
| cf | +11.0768% | -0.8935% | +0.0000% |
| fluidanimate | +0.0000% | +0.0000% | +0.0000% |

The following ablation sums each run's counters. Multiple seeds and configurations can observe the same underlying cache accesses.

| Cohort | Paired update cases | Labels | Updates |
|---|---:|---:|---:|
| training | 24 | 890 | 890 |
| fresh | 24 | 0 | 0 |

The post-selection diagnostic checked whether ticket censoring came from a writeback reinserting the evicted line or a fill overwriting the retained line. Cases can satisfy both.

| Workload | Arm | Matched seeds | Opens | Labels | Censors | Writeback reinsertion among censors |
|---|---|---:|---:|---:|---:|---:|
| cf | audit3072 | 3 | 76362 | 0 | 75153 | 95.1% |
| fluidanimate | audit3072 | 3 | 0 | 0 | 0 | n/a |
| cf | probe3072 | 3 | 81844 | 0 | 76875 | 85.5% |
| fluidanimate | probe3072 | 3 | 0 | 0 | 0 | n/a |

The search did not select the supplied two-sided mechanism. Its activation under development does not establish transfer. A next test can keep observing demand reuse after nondemand reinsertion, with identity safeguards and a storage-matched control. Use held-out workload families with adequate counter-observable demand reuse and reserve their outcomes for confirmation. The provisional joint novelty and IPC milestone remains unmet.

## Proposal trajectory coverage

| Controller | Measured proposals | Missing | Mean cosine | Range |
|---|---:|---:|---:|---:|
| MOSAIC | 24 | 0 | 0.471 | 0.433 to 0.612 |
| Performance-only | 24 | 0 | 0.470 | 0.433 to 0.612 |
| Nearest | 24 | 0 | 0.465 | 0.433 to 0.612 |
| Uniform | 24 | 0 | 0.468 | 0.433 to 0.612 |
