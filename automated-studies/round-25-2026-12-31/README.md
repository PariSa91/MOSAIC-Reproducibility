# MOSAIC Round 25 · Head-of-ROB load feedback

Weight eviction feedback by cycles when an unresolved load at the ROB head has an outstanding request through the LLC. Compare this signal with service time, miss counts, and equal votes in the inherited eight-label block. The strict version counts cycles only when the head has a single outstanding memory operation. These observations do not measure all causal retirement delay.

Completed simulations by cohort: {'training': {'complete': 120}, 'fresh': {'complete': 180}}. Held-out windows are wrf, streamcluster, bc. Three execution seeds per workload share the same trace window. Previously observed families are fresh phases only. No confirmations inform nomination. See acquisition.json for offsets, hashes and missing inputs.

| Controller | 2501 | 2502 | 2503 |
|---|---|---|---|
| MOSAIC | native | native | native |
| Performance-only | native | native | native |
| Nearest | native | native | native |
| Uniform | native | native | native |

Paired geometric mean changes in IPC. See aggregate.csv for per-workload breakdown and coverage.

| Nomination | vs LRU | vs SHiP++ | vs Hawkeye | vs Round 24 | vs performance-only |
|---|---:|---:|---:|---:|---:|
| MOSAIC | +0.1122% | -0.0245% | -0.0479% | +0.0000% | +0.0000% |
| Performance-only | +0.1122% | -0.0245% | -0.0479% | +0.0000% | +0.0000% |
| Nearest | +0.1122% | -0.0245% | -0.0479% | +0.0000% | +0.0000% |
| Uniform | +0.1122% | -0.0245% | -0.0479% | +0.0000% | +0.0000% |

The replacement credit retains the 32-byte eight-context layout. Beyond Round 24, the instrument uses two 64-bit accumulators per LLC MSHR (512 bytes across 32 slots), a per-cycle bitmap, and statistics/ABI state. A hardware implementation would need a way to associate and communicate blocked loads across cache levels. No area, routing, timing or power was modeled.

The mechanism plot shows the binary-descriptor cosine to the nearest prior-art reference at every measured proposal. It is a qualitative check of the v1 Figure 2 hypothesis. It uses a different representation and cannot reproduce its scale. Overlaps and gaps are retained. No local or remote LLM was called, so there are no prompts, responses or model checkpoints for this round.

See [the verification and ablation tables](ablation.csv), [the IPC figure](ipc.svg), [the similarity figure](similarity.svg), and [the proposal history](proposals.csv).

## Confirmation by workload

| Workload | MOSAIC vs LRU | vs SHiP++ | vs Hawkeye | vs Round 24 | vs performance-only |
|---|---:|---:|---:|---:|---:|
| wrf | +0.3861% | +0.0122% | +0.0394% | +0.0000% | +0.0000% |
| streamcluster | -0.0489% | -0.0857% | -0.1828% | +0.0000% | +0.0000% |
| bc | +0.0000% | +0.0000% | +0.0000% | +0.0000% | +0.0000% |

## Feedback and matched ablations

Counts sum the three held-out seed executions and include warmup.
Native rows measure the opportunity before applying the learner. Head-labelled miss counts apply only to feedback consumed by an active weighted block.

| Workload | Policy | Demand fills | Head-associated fills | Nonzero head labels | Nonzero strict labels | IPC vs equal votes | IPC vs fixed probe |
|---|---|---:|---:|---:|---:|---:|---:|
| bc | native | 20268 | 17472 | 0 | 0 | +0.0000% | +0.0000% |
| streamcluster | native | 124092 | 61679 | 0 | 0 | +0.0000% | +0.0000% |
| wrf | native | 30156 | 24387 | 0 | 0 | +0.0000% | +0.0000% |
| bc | runnerblock | 20268 | 17472 | 0 | 0 | +0.0000% | +0.0000% |
| streamcluster | runnerblock | 124076 | 61773 | 23 | 23 | +0.0000% | +0.0000% |
| wrf | runnerblock | 30156 | 24387 | 0 | 0 | +0.0000% | +0.0000% |
| bc | runnerhead | 20268 | 17472 | 0 | 0 | +0.0000% | +0.0000% |
| streamcluster | runnerhead | 124076 | 61773 | 23 | 23 | +0.0000% | +0.0000% |
| wrf | runnerhead | 30156 | 24387 | 0 | 0 | +0.0000% | +0.0000% |
| bc | runnerstricthead | 20268 | 17472 | 0 | 0 | +0.0000% | +0.0000% |
| streamcluster | runnerstricthead | 124076 | 61773 | 23 | 23 | +0.0000% | +0.0000% |
| wrf | runnerstricthead | 30156 | 24387 | 0 | 0 | +0.0000% | +0.0000% |
| bc | coldhead | 20268 | 17472 | 0 | 0 | +0.0000% | +0.0000% |
| streamcluster | coldhead | 124080 | 61773 | 32 | 32 | +0.0042% | +0.0047% |
| wrf | coldhead | 30156 | 24387 | 0 | 0 | +0.0000% | +0.0000% |
| bc | coldstricthead | 20268 | 17472 | 0 | 0 | +0.0000% | +0.0000% |
| streamcluster | coldstricthead | 124080 | 61773 | 32 | 32 | +0.0042% | +0.0047% |
| wrf | coldstricthead | 30156 | 24387 | 0 | 0 | +0.0000% | +0.0000% |

See [per-run hit rates](hit-rates.csv) and the [mechanism review](REVIEW.md).
