# Figure 2: Six V1 runs; reviewer ratings and novelty-qualified selection

![Figure 2 as shown in the manuscript](02-manuscript-figure.png)

Figure 2: (a) Share of policies with a median novelty rating of 0 or 1 (familiar or incremental). Each point covers five iterations in six runs. Replay, elite selection and branching are simplified baselines. (b) Change in the IPC gain of MOSAIC V1 over LRU, in percentage points (pp), when requiring a median rating of at least 2 before selecting by training hits. Rows identify the model (Qwen or SmolLM), seed and search workload.*

## Versions
V1

## Workloads
Search: omnetpp and soplex. Evaluation: lbm, mcf, milc, zeusmp, namd.

## Configuration, measurement and selection
Qwen2.5-Coder-0.5B seed 811; SmolLM2-135M seeds 811 and 982; six methods, 50 iterations, 36 runs, 1800 proposals. Evaluation 512 KiB, 16-way LLC, single core; 0.5M warmup, 4.4M measured instructions. Panel (a) median reviewer score per five-step block; panel (b) compare V1 novelty-qualified vs highest-training-hit nomination.

## Reproduction

Group expansion/MOSAIC-Enhanced-Results.csv by method and five-step block; apply median_rating < 2. Join qualified/summary.csv and validation/summary.csv on model, seed, workload, arm=MOSAIC; subtract vs_LRU_pct.

[Repository reproduction instructions](../README.md).

## Available measurement records and source

The files below are unchanged copies of the available records. The original relative paths are listed to support restoring the original source tree before running scripts.

| Original relative path | View file on GitHub |
|---|---|
| `records/MOSAIC-Enhanced-Experiment/expansion/MOSAIC-Enhanced-Results.csv` | [MOSAIC-Enhanced-Results.csv](02--records--MOSAIC-Enhanced-Experiment--expansion--MOSAIC-Enhanced-Results.csv) |
| `records/MOSAIC-Enhanced-Experiment/expansion/qualified/selection.csv` | [selection.csv](02--records--MOSAIC-Enhanced-Experiment--expansion--qualified--selection.csv) |
| `records/MOSAIC-Enhanced-Experiment/expansion/qualified/summary.csv` | [summary.csv](02--records--MOSAIC-Enhanced-Experiment--expansion--qualified--summary.csv) |
| `records/MOSAIC-Enhanced-Experiment/expansion/validation/summary.csv` | [summary.csv](02--records--MOSAIC-Enhanced-Experiment--expansion--validation--summary.csv) |

