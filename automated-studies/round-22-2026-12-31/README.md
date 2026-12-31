# MOSAIC Round 22 · Blockwise eviction credit

The blockwise credit controller replaces the action after each eight demand labels in a context. At least six votes must favor the challenger. The pair observer, demand labels, ticket survival and two challenger choices are inherited. Full ChampSim instructions and cycles are the basis of IPC. Event counters include warmup.

Completed simulations by cohort: {'training': {'complete': 96}, 'fresh': {'complete': 96}}. Held-out windows are streamcluster, raytrace. Three execution seeds per workload share the same trace window. Screening uses independent windows of the same inputs and cannot change nominations or exclude results. See acquisition.json for offsets, hashes and missing inputs.

| Controller | 1901 | 1902 | 1903 |
|---|---|---|---|
| MOSAIC | native | native | native |
| Performance-only | native | native | native |
| Nearest | native | native | native |
| Uniform | native | native | native |

Paired geometric mean changes in IPC. See aggregate.csv for per-workload breakdown and coverage.

| Nomination | vs LRU | vs SHiP++ | vs Hawkeye | vs Round 20 | vs Round 21 | vs performance-only |
|---|---:|---:|---:|---:|---:|---:|
| MOSAIC | +0.7089% | +0.3723% | +0.3892% | +0.0000% | +0.0244% | +0.0000% |
| Performance-only | +0.7089% | +0.3723% | +0.3892% | +0.0000% | +0.0244% | +0.0000% |
| Nearest | +0.7089% | +0.3723% | +0.3892% | +0.0000% | +0.0244% | +0.0000% |
| Uniform | +0.7089% | +0.3723% | +0.3892% | +0.0000% | +0.0244% | +0.0000% |

The existing race state and signed counters use 12,296 native bytes. The test adds 24 bytes for eight block contexts. Each context conservatively needs four bits each for labels and wins plus one action bit, or nine bytes total if tightly packed. No new per-line data is stored. Hardware timing, area and power are unmeasured.

The mechanism plot shows the binary-descriptor cosine to the nearest prior-art reference at every measured proposal. It is a qualitative check of the v1 Figure 2 hypothesis. It uses a different representation and cannot reproduce its scale. Overlaps and gaps are retained. No local or remote LLM was called, so there are no prompts, responses or model checkpoints for this round.

See [the verification and ablation tables](ablation.csv), [the IPC figure](ipc.svg), [the similarity figure](similarity.svg), and [the proposal history](proposals.csv).

## Per-workload confirmation

| Workload | MOSAIC vs LRU | vs SHiP++ | vs Hawkeye | vs Round 21 | vs performance-only |
|---|---:|---:|---:|---:|---:|
| raytrace | +1.1176% | +0.4585% | +0.6108% | +0.0052% | +0.0000% |
| streamcluster | +0.3018% | +0.2862% | +0.1681% | +0.0436% | +0.0000% |

## Eligibility screen and passive holdout

The screen uses a passive runner-up observer before any confirmation measurements. The held-out counts sum three passive executions on the reserved window. This can count similar events multiple times across seeds.

| Workload | Screen full checks per million | Screen labels per million | Active | Holdout full checks | Holdout labels |
|---|---:|---:|---|---:|---:|
| streamcluster | 7705.80 | 12.50 | True | 88527 | 96 |
| raytrace | 3.33 | 0.00 | False | 10730 | 7 |

## Block-credit ablation

| Workload | Controller | Label updates | Completed blocks | Challenger permissions | IPC vs its probe | vs signed feedback | vs victim only |
|---|---|---:|---:|---:|---:|---:|---:|
| cactu_s3477 (training) | runnerblock | 389 | 44 | 4 | -0.0096% | -0.0199% | +0.0697% |
| canneal (training) | runnerblock | 136 | 13 | 4 | -0.1530% | +0.0017% | -0.0835% |
| mcf (training) | runnerblock | 41 | 3 | 1 | -0.2806% | +0.2986% | +0.3318% |
| cactu_s3477 (training) | coldblock | 386 | 43 | 5 | +0.0024% | +0.0211% | +0.1889% |
| canneal (training) | coldblock | 120 | 12 | 4 | -0.1424% | -0.1558% | +0.0209% |
| mcf (training) | coldblock | 36 | 2 | 0 | +0.0000% | +0.7537% | +0.6119% |
| raytrace (fresh) | runnerblock | 14 | 0 | 0 | +0.0000% | +0.0000% | -0.0192% |
| streamcluster (fresh) | runnerblock | 79 | 7 | 1 | -0.0014% | +0.0364% | +0.0087% |
| raytrace (fresh) | coldblock | 12 | 0 | 0 | +0.0000% | +0.0000% | -0.0192% |
| streamcluster (fresh) | coldblock | 78 | 7 | 1 | -0.0014% | +0.0368% | +0.0019% |

## Proposal trajectory coverage

| Controller | Measured | Missing | Mean cosine | Range |
|---|---:|---:|---:|---:|
| MOSAIC | 24 | 0 | 0.439 | 0.381 to 0.612 |
| Performance-only | 24 | 0 | 0.437 | 0.381 to 0.612 |
| Nearest | 24 | 0 | 0.439 | 0.381 to 0.612 |
| Uniform | 24 | 0 | 0.432 | 0.381 to 0.612 |

Missing source input for wrf. It contributed no screening or IPC data. See the acquisition record.

The block decision is supplied. Attributing a gain to learning requires an advantage over its matched probe arm and the inherited credit controls. If passive labels remain sparse, next reserve a cache-active phase from an additional application family and track the survival of candidate pairs through demand, overwrite, and expiry events.
