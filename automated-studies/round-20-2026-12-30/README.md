# MOSAIC Round 20 · Preserving demand feedback across writebacks

The incumbent and oldest-line challenger come from Round 19. The supplied change allows one timed comparison per set to survive writeback reinsertion of the evicted address. It does not change the decision merely because a writeback arrived. Full ChampSim instructions and cycles are the performance evidence. Policy event counters include warmup.

Completed simulations by cohort: {'training': {'complete': 102}, 'fresh': {'complete': 153}}. Source digests verified. Confirmation uses records [45M,48M) from facesim, bc, cf. Each execution seed on a workload shares the same held-out window. These workload families appeared in earlier research and the windows are held out from this study's selection.

| Controller | 1901 | 1902 | 1903 |
|---|---|---|---|
| MOSAIC | native | native | native |
| Performance-only | native | native | native |
| Nearest | native | native | native |
| Uniform | native | native | native |

Paired geometric mean changes in IPC. See aggregate.csv for per-workload breakdown and coverage.

| Nomination | vs LRU | vs SHiP++ | vs Hawkeye | vs Round 18 | vs Round 19 | vs performance-only |
|---|---:|---:|---:|---:|---:|---:|
| MOSAIC | +3.6698% | -0.2248% | -0.2043% | +0.0000% | +0.1735% | +0.0000% |
| Performance-only | +3.6698% | -0.2248% | -0.2043% | +0.0000% | +0.1735% | +0.0000% |
| Nearest | +3.6698% | -0.2248% | -0.2043% | +0.0000% | +0.1735% | +0.0000% |
| Uniform | +3.6698% | -0.2248% | -0.2043% | +0.0000% | +0.1735% | +0.0000% |

The policy keeps 12,296 native bytes for 512 comparison slots and eight counters. The new marker fits existing C++ slot padding. A packed hardware design needs one bit per set for this marker, or 64 bytes before layout overhead. The update path adds a writeback type check on a matching live ticket. Area, power and additional critical path delay were not synthesized.

The mechanism plot shows the binary-descriptor cosine to the nearest prior-art reference at every measured proposal. It is a qualitative check of the v1 Figure 2 hypothesis. It uses a different representation and cannot reproduce its scale. Overlaps and gaps are retained. No local or remote LLM was called, so there are no prompts, responses or model checkpoints for this round.

See [the verification and ablation tables](ablation.csv), [the IPC figure](ipc.svg), [the similarity figure](similarity.svg), and [the proposal history](proposals.csv).

## Per-workload confirmation

| Workload | MOSAIC vs LRU | vs SHiP++ | vs Hawkeye | vs Round 19 | vs performance-only |
|---|---:|---:|---:|---:|---:|
| bc | +0.0000% | +0.0000% | +0.0000% | +0.0000% | +0.0000% |
| cf | +11.4182% | -0.6728% | -0.6116% | +0.5215% | +0.0000% |
| facesim | +0.0000% | +0.0000% | +0.0000% | +0.0000% | +0.0000% |

## Matched observation test

The 16-fill fixed-probe pair fixes the eviction chooser. Native timing and LLC counters match. Totals below sum counters across three execution seeds on each workload; one access can be observed in multiple runs.

| Workload | Previous openings | Carry openings | Tickets kept across writeback | Previous labels | Carry labels | Labels after writeback |
|---|---:|---:|---:|---:|---:|---:|
| bc | 0 | 0 | 0 | 0 | 0 | 0 |
| cf | 58818 | 17773 | 11191 | 0 | 0 | 0 |
| facesim | 0 | 0 | 0 | 0 | 0 | 0 |

## Learning ablation

| Workload | Horizon | Labels with writeback tracking | Updates after writeback | IPC delta vs matched probe | vs original censor | vs victim-only credit |
|---|---:|---:|---:|---:|---:|---:|
| bc | 16 | 0 | 0 | +0.0000% | +0.0000% | +0.0000% |
| bc | 64 | 0 | 0 | +0.0000% | +0.0000% | +0.0000% |
| cf | 16 | 0 | 0 | +0.0000% | +0.0000% | +0.0000% |
| cf | 64 | 0 | 0 | +0.0000% | +0.0000% | +0.0000% |
| facesim | 16 | 0 | 0 | +0.0000% | +0.0000% | +0.0000% |
| facesim | 64 | 0 | 0 | +0.0000% | +0.0000% | +0.0000% |

## Proposal trajectory coverage

| Controller | Measured | Missing | Mean nearest-reference cosine | Range |
|---|---:|---:|---:|---:|
| MOSAIC | 24 | 0 | 0.465 | 0.422 to 0.612 |
| Performance-only | 24 | 0 | 0.465 | 0.422 to 0.612 |
| Nearest | 24 | 0 | 0.465 | 0.422 to 0.612 |
| Uniform | 24 | 0 | 0.464 | 0.422 to 0.612 |

MOSAIC nominated the inherited policy on every seed. Consequently, any uplift of those nominations over a baseline does not validate the new writeback-tracking mechanism.

The next controlled test should report the fraction of eviction decisions that offer any comparison, then measure whether recovered reuse corresponds to a demand miss or merely a demand hit after writeback. Freeze a low-overhead challenger that creates opportunities in high-pressure sets and test it on an unseen workload family. The current run does not establish the joint IPC and novelty milestone.
