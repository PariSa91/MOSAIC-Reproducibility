# MOSAIC Round 24 · Measured LLC service and overlap

Measure LLC MSHR allocation-to-fill time and how much of that interval has exactly one LLC MSHR outstanding. The experimental controllers weight an eight-label vote block by service or isolated cycles. Exact IPC and counter parity against the preceding binaries is recorded separately. This timing captures LLC residence and overlapping slots. Retirement-critical delay remains unmeasured.

Completed simulations by cohort: {'training': {'complete': 96}, 'fresh': {'complete': 96}}. Held-out windows are wrf, streamcluster. Three execution seeds per workload share the same trace window. Screening uses independent windows of the same inputs and cannot change nominations or exclude results. See acquisition.json for offsets, hashes and missing inputs.

| Controller | 1901 | 1902 | 1903 |
|---|---|---|---|
| MOSAIC | native | native | native |
| Performance-only | native | native | native |
| Nearest | native | native | native |
| Uniform | native | native | native |

Paired geometric mean changes in IPC. See aggregate.csv for per-workload breakdown and coverage.

| Nomination | vs LRU | vs SHiP++ | vs Hawkeye | vs Round 23 | vs performance-only |
|---|---:|---:|---:|---:|---:|
| MOSAIC | +0.3136% | +0.3622% | -0.0004% | +0.0000% | +0.0000% |
| Performance-only | +0.3136% | +0.3622% | -0.0004% | +0.0000% | +0.0000% |
| Nearest | +0.3136% | +0.3622% | -0.0004% | +0.0000% | +0.0000% |
| Uniform | +0.3136% | +0.3622% | -0.0004% | +0.0000% | +0.0000% |

The replacement credit retains the 32-byte eight-context layout from Round 23. The instrument stores two 64-bit snapshots per LLC MSHR (512 bytes across 32 slots), plus global accumulators and callback values. These are native simulator allocations. Packed hardware overhead, timing, area and IPC impact of added hardware operations were not modeled.

The mechanism plot shows the binary-descriptor cosine to the nearest prior-art reference at every measured proposal. It is a qualitative check of the v1 Figure 2 hypothesis. It uses a different representation and cannot reproduce its scale. Overlaps and gaps are retained. No local or remote LLM was called, so there are no prompts, responses or model checkpoints for this round.

See [the verification and ablation tables](ablation.csv), [the IPC figure](ipc.svg), [the similarity figure](similarity.svg), and [the proposal history](proposals.csv).

## Per-workload confirmation

| Workload | MOSAIC vs LRU | vs SHiP++ | vs Hawkeye | vs Round 23 | vs performance-only |
|---|---:|---:|---:|---:|---:|
| streamcluster | +0.3662% | +0.2196% | -0.1122% | +0.0000% | +0.0000% |
| wrf | +0.2611% | +0.5050% | +0.1115% | +0.0000% | +0.0000% |

## Eligibility screen and passive holdout

The screen uses a passive runner-up observer before any confirmation measurements. The held-out counts sum three passive executions on the reserved window. This can count similar events multiple times across seeds.

| Workload | Screen full checks per million | Screen labels per million | Active | Holdout full checks | Holdout labels |
|---|---:|---:|---|---:|---:|
| wrf | 0.00 | 0.00 | False | 8403 | 0 |
| streamcluster | 7430.80 | 6.67 | False | 89515 | 44 |

## Service-time and overlap ablation

| Workload | Learner | Timed feedback labels | Service cycles in labels | Isolated cycles in labels | Permissions | IPC vs equal block | vs fixed probe |
|---|---|---:|---:|---:|---:|---:|---:|
| cactu_s3477 (training) | runnerblock | 175 | 33855 | 15924 | 5 | +0.0000% | -0.0198% |
| canneal (training) | runnerblock | 84 | 16240 | 6763 | 6 | +0.0000% | -0.1445% |
| mcf (training) | runnerblock | 14 | 2230 | 1037 | 1 | +0.0000% | -0.2545% |
| cactu_s3477 (training) | runnercost | 185 | 34193 | 16349 | 15 | +0.0401% | +0.0203% |
| canneal (training) | runnercost | 82 | 15623 | 6326 | 6 | +0.1389% | -0.0057% |
| mcf (training) | runnercost | 14 | 2230 | 1037 | 1 | +0.0000% | -0.2545% |
| cactu_s3477 (training) | runnerservice | 185 | 34148 | 16276 | 13 | +0.0469% | +0.0271% |
| canneal (training) | runnerservice | 82 | 15623 | 6326 | 6 | +0.1389% | -0.0057% |
| mcf (training) | runnerservice | 11 | 1950 | 790 | 1 | -0.1077% | -0.3620% |
| cactu_s3477 (training) | runnerisolated | 182 | 34372 | 15975 | 10 | +0.0552% | +0.0353% |
| canneal (training) | runnerisolated | 84 | 15918 | 7289 | 5 | +0.0821% | -0.0624% |
| mcf (training) | runnerisolated | 14 | 2230 | 1037 | 1 | +0.0000% | -0.2545% |
| cactu_s3477 (training) | coldblock | 175 | 33855 | 15869 | 5 | +0.0000% | -0.0197% |
| canneal (training) | coldblock | 79 | 15162 | 6393 | 6 | +0.0000% | -0.2438% |
| mcf (training) | coldblock | 16 | 2435 | 1061 | 2 | +0.0000% | -0.6681% |
| cactu_s3477 (training) | coldcost | 183 | 33823 | 16228 | 15 | +0.0586% | +0.0388% |
| canneal (training) | coldcost | 83 | 16445 | 6349 | 8 | +0.0232% | -0.2206% |
| mcf (training) | coldcost | 16 | 2435 | 1061 | 2 | +0.0000% | -0.6681% |
| cactu_s3477 (training) | coldisolated | 182 | 33593 | 16115 | 9 | +0.0709% | +0.0512% |
| canneal (training) | coldisolated | 86 | 16696 | 6884 | 7 | +0.0904% | -0.1536% |
| mcf (training) | coldisolated | 16 | 2435 | 1061 | 2 | +0.0000% | -0.6681% |
| streamcluster (fresh) | runnerblock | 25 | 3451 | 252 | 0 | +0.0000% | +0.0000% |
| wrf (fresh) | runnerblock | 0 | 0 | 0 | 0 | +0.0000% | +0.0000% |
| streamcluster (fresh) | runnercost | 25 | 3375 | 216 | 3 | -0.0113% | -0.0113% |
| wrf (fresh) | runnercost | 0 | 0 | 0 | 0 | +0.0000% | +0.0000% |
| streamcluster (fresh) | runnerservice | 25 | 3375 | 215 | 2 | -0.0049% | -0.0049% |
| wrf (fresh) | runnerservice | 0 | 0 | 0 | 0 | +0.0000% | +0.0000% |
| streamcluster (fresh) | runnerisolated | 25 | 3451 | 252 | 0 | +0.0000% | +0.0000% |
| wrf (fresh) | runnerisolated | 0 | 0 | 0 | 0 | +0.0000% | +0.0000% |
| streamcluster (fresh) | coldblock | 25 | 3451 | 252 | 0 | +0.0000% | +0.0000% |
| wrf (fresh) | coldblock | 0 | 0 | 0 | 0 | +0.0000% | +0.0000% |
| streamcluster (fresh) | coldcost | 26 | 3560 | 216 | 3 | -0.0114% | -0.0114% |
| wrf (fresh) | coldcost | 0 | 0 | 0 | 0 | +0.0000% | +0.0000% |
| streamcluster (fresh) | coldisolated | 25 | 3451 | 252 | 0 | +0.0000% | +0.0000% |
| wrf (fresh) | coldisolated | 0 | 0 | 0 | 0 | +0.0000% | +0.0000% |

## Native timing for the unchanged Round 23 comparator

| Workload | LLC demand fills | Mean allocation-to-fill cycles | Mean isolated cycles | Fraction of fills with overlap |
|---|---:|---:|---:|---:|
| streamcluster | 114013 | 133.08 | 37.74 | 70.66% |
| wrf | 32895 | 62.32 | 27.18 | 47.25% |

## Proposal trajectory coverage

| Controller | Measured | Missing | Mean cosine | Range |
|---|---:|---:|---:|---:|
| MOSAIC | 24 | 0 | 0.423 | 0.373 to 0.612 |
| Performance-only | 24 | 0 | 0.423 | 0.365 to 0.612 |
| Nearest | 24 | 0 | 0.421 | 0.373 to 0.612 |
| Uniform | 24 | 0 | 0.416 | 0.365 to 0.612 |

The service and isolation signals are measured at the LLC. Their relative weights are supplied along with the inherited candidates. A policy influenced by these weights must improve against the matched equal-weight and fixed-probe arms before an IPC gain can be attributed to the mechanism. Next measure how much of the outstanding time coincides with retirement blocking, and isolate that feedback on an additional workload family.
