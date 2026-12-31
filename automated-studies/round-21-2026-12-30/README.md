# MOSAIC Round 21 · Generating comparisons within the incumbent score

This round supplies two challengers derived from the incumbent eviction score. A runner-up is the highest-scoring other way. A cold challenger restricts the same ranking to ways without a demand hit since insertion, falling back to the runner-up. The credit loop and writeback handling are inherited. Full ChampSim instructions and cycles are the basis of IPC. Policy event counters include warmup.

Completed simulations by cohort: {'training': {'complete': 108}, 'fresh': {'complete': 162}}. Source and trace digests verified. The held-out workloads are triangle, shortcut, cf. Each execution seed on a workload shares one window. See acquisition.json for exact offsets and source identifiers. Familiar workloads and missing or retried inputs are documented in ATTEMPTS.md.

| Controller | 1901 | 1902 | 1903 |
|---|---|---|---|
| MOSAIC | coldprobe | coldprobe | oldprobe |
| Performance-only | coldprobe | coldprobe | coldprobe |
| Nearest | coldprobe | coldprobe | coldprobe |
| Uniform | coldprobe | coldprobe | coldprobe |

Paired geometric mean changes in IPC. See aggregate.csv for per-workload breakdown and coverage.

| Nomination | vs LRU | vs SHiP++ | vs Hawkeye | vs Round 20 | vs Round 19 | vs performance-only |
|---|---:|---:|---:|---:|---:|---:|
| MOSAIC | +2.8415% | -1.0475% | -1.0527% | -0.1699% | -0.0276% | -0.0074% |
| Performance-only | +2.8491% | -1.0401% | -1.0453% | -0.1624% | -0.0202% | +0.0000% |
| Nearest | +2.8491% | -1.0401% | -1.0453% | -0.1624% | -0.0202% | +0.0000% |
| Uniform | +2.8491% | -1.0401% | -1.0453% | -0.1624% | -0.0202% | +0.0000% |

The race and credit state remains 12,296 native bytes. The cold challenger reads an existing per-line demand-hit flag. The experimental telemetry is software-only. A second-best reduction over the already computed 16 scores is required on full-set victim selection. Timing, power and area were not synthesized.

The mechanism plot shows the binary-descriptor cosine to the nearest prior-art reference at every measured proposal. It is a qualitative check of the v1 Figure 2 hypothesis. It uses a different representation and cannot reproduce its scale. Overlaps and gaps are retained. No local or remote LLM was called, so there are no prompts, responses or model checkpoints for this round.

See [the verification and ablation tables](ablation.csv), [the IPC figure](ipc.svg), [the similarity figure](similarity.svg), and [the proposal history](proposals.csv).

## Per-workload confirmation

| Workload | MOSAIC vs LRU | vs SHiP++ | vs Hawkeye | vs Round 20 | vs matched performance-only |
|---|---:|---:|---:|---:|---:|
| cf | +8.7689% | -3.1097% | -3.1250% | -0.5087% | -0.0223% |
| shortcut | +0.0000% | +0.0000% | +0.0000% | +0.0000% | +0.0000% |
| triangle | +0.0000% | +0.0000% | +0.0000% | +0.0000% | +0.0000% |

## Comparison funnel

In the passive arms the baseline chooser stays fixed. Counts are sums over three executions per held-out trace window. Each seed observes the same source window.

| Workload | Challenger arm | Full-set checks | Oldest agrees | Gap rejects | Offers | Opens | Demand labels |
|---|---|---:|---:|---:|---:|---:|---:|
| cf | oldprobe | 195649 | 14107 | 114639 | 66903 | 15466 | 0 |
| cf | runneraudit | 198094 | 14460 | 69399 | 128695 | 30996 | 0 |
| cf | coldaudit | 198094 | 14460 | 69399 | 128695 | 30996 | 0 |
| cf | runnerprobe | 195921 | 13796 | 71588 | 124333 | 28281 | 0 |
| cf | coldprobe | 195921 | 13796 | 71588 | 124333 | 28281 | 0 |
| cf | wideprobe | 195036 | 13997 | 52606 | 142430 | 29844 | 0 |
| shortcut | oldprobe | 0 | 0 | 0 | 0 | 0 | 0 |
| shortcut | runneraudit | 0 | 0 | 0 | 0 | 0 | 0 |
| shortcut | coldaudit | 0 | 0 | 0 | 0 | 0 | 0 |
| shortcut | runnerprobe | 0 | 0 | 0 | 0 | 0 | 0 |
| shortcut | coldprobe | 0 | 0 | 0 | 0 | 0 | 0 |
| shortcut | wideprobe | 0 | 0 | 0 | 0 | 0 | 0 |
| triangle | oldprobe | 0 | 0 | 0 | 0 | 0 | 0 |
| triangle | runneraudit | 0 | 0 | 0 | 0 | 0 | 0 |
| triangle | coldaudit | 0 | 0 | 0 | 0 | 0 | 0 |
| triangle | runnerprobe | 0 | 0 | 0 | 0 | 0 | 0 |
| triangle | coldprobe | 0 | 0 | 0 | 0 | 0 | 0 |
| triangle | wideprobe | 0 | 0 | 0 | 0 | 0 | 0 |

## Learning ablation

| Workload | Learner | Updates | Changes | IPC vs its probe | IPC vs victim-only |
|---|---|---:|---:|---:|---:|
| cf | oldcontext | 0 | 4119 | +0.0000% | n/a |
| cf | runnercontext | 0 | 7729 | +0.0000% | +0.0000% |
| cf | coldcontext | 0 | 7729 | +0.0000% | +0.0000% |
| cf | widecontext | 0 | 8827 | +0.0000% | n/a |
| shortcut | oldcontext | 0 | 0 | +0.0000% | n/a |
| shortcut | runnercontext | 0 | 0 | +0.0000% | +0.0000% |
| shortcut | coldcontext | 0 | 0 | +0.0000% | +0.0000% |
| shortcut | widecontext | 0 | 0 | +0.0000% | n/a |
| triangle | oldcontext | 0 | 0 | +0.0000% | n/a |
| triangle | runnercontext | 0 | 0 | +0.0000% | +0.0000% |
| triangle | coldcontext | 0 | 0 | +0.0000% | +0.0000% |
| triangle | widecontext | 0 | 0 | +0.0000% | n/a |

## Proposal trajectory coverage

| Controller | Measured proposals | Missing | Mean nearest-reference cosine | Range |
|---|---:|---:|---:|---:|
| MOSAIC | 24 | 0 | 0.444 | 0.400 to 0.612 |
| Performance-only | 24 | 0 | 0.443 | 0.400 to 0.612 |
| Nearest | 24 | 0 | 0.443 | 0.400 to 0.612 |
| Uniform | 24 | 0 | 0.444 | 0.400 to 0.612 |

The source code and the exact parameterization of each candidate are in the policy source, run manifests and proposal history. The funnel establishes how often a comparison was made and resolved. Credit updates and fixed-probe controls separately test whether those observations affected the chooser and IPC.

For the next experiment, predeclare a cache-activity screen on separate workload windows. Record full-set replacements per million retired instructions and early demand reuse before choosing development inputs. Freeze a different holdout panel and preserve low-activity cases. Distinguish lack of replacement opportunities from a shortage of labels conditional on opening a ticket.
