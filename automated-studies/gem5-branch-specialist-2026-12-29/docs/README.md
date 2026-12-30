# MOSAIC branch specialist results

The base simulator config is the frozen tuned L2 prefetcher and fixed MOSAIC V1 replacement with clean speculative probation. Measured IPC is retired instructions divided by cycles. All percentage ratios below use an equal-workload geometric mean. MPKI is the arithmetic mean of the window-level rates. Replay was used only to screen candidates.

## Timed training

| Wave | Predictor | IPC versus stock | Mean MPKI |
|---|---|---:|---:|
| 1 | path | +3.128% | 5.6703 |
| 1 | loop | +3.121% | 5.6622 |
| 1 | tagged | +3.085% | 5.6408 |
| 1 | short-local | +3.080% | 5.6729 |
| 1 | perceptron | +2.824% | 5.8599 |
| 1 | tournament | +1.524% | 7.4286 |
| 1 | gshare | +1.456% | 7.4859 |
| 1 | stock | +0.000% | 8.9952 |
| 2 | segmented | +3.289% | 5.4827 |
| 2 | ensemble-path | +3.288% | 5.4948 |
| 2 | confidence | +3.276% | 5.4813 |
| 2 | ensemble | +3.223% | 5.4874 |

Frozen branch selection: **segmented**.

The selected policy predicts with both tagged global history and a 24-outcome perceptron. When they disagree, a saturating chooser keyed by the branch PC and the last six outcomes selects a predictor. The chooser learns only on disagreements. Both predictors are supplied mechanisms, and the LLM proposed combining them with this context-sensitive chooser.

Compare the selected design with the perceptron and the first-wave folded-path winner. The pure tagged design is a related lower-state control in the development sweep. Branch direction accuracy and simulated IPC can rank the candidates differently.

## Longer confirmation

These five new local trace files are the same frozen workload files as the integrated swarm. Each ran with 500,000 warmup and 4,400,000 measured instructions.

| Predictor | IPC versus stock | Mean MPKI |
|---|---:|---:|
| segmented | +11.570% | 0.5242 |
| path | +11.499% | 0.5345 |
| perceptron | +11.074% | 0.7605 |
| stock | +0.000% | 7.4752 |

The context chooser gains +0.063% over the simpler folded-path predictor and +0.446% over the perceptron on the transfer windows. Most of the advantage over the stock bimodal comes from xalanc and Ligra Components. The strong baseline comparison isolates the smaller incremental effect.

Each cell gives IPC / exact MPKI.

| Workload | stock | perceptron | path | segmented |
|---|---:|---:|---:|---:|
| leslie3d | 1.02154 / 0.242 | 1.02186 / 0.241 | 1.02155 / 0.243 | 1.02155 / 0.242 |
| xalanc | 0.60564 / 13.233 | 0.72835 / 0.060 | 0.72869 / 0.046 | 0.72874 / 0.041 |
| mcf-s | 0.32444 / 1.777 | 0.32481 / 1.575 | 0.32388 / 1.626 | 0.32488 / 1.580 |
| streamcluster-14750 | 0.72536 / 1.550 | 0.73523 / 0.044 | 0.73523 / 0.044 | 0.73523 / 0.044 |
| ligra-components | 0.95256 / 20.575 | 1.31931 / 1.883 | 1.34839 / 0.713 | 1.34839 / 0.713 |

## Verification and boundaries

Stock instructions, cycles and DRAM counts matched the saved tuned-L2 control on the four previously measured windows that overlap the training cohort. The two first-wave jobs that started after an in-place build were preserved under attempts and measured again using the exact initial binary before selection. All final timing rows retain the log and binary hashes.

The implementation estimates direction only. The simulator updates it with the trace outcome at fetch, immediately after prediction. It excludes predictor latency and wrong-path execution. Stock bimodal has about 4 KiB of modeled counters. The four-bank tagged-path design adds about 4.75 KiB, and the standard tagged/perceptron hybrids use about 13.7 KiB in logical tables. The wide diagnostic is larger. The data does not imply equal-area or hardware speedups.

## Reproduce

Run build.sh using the preceding coordinated-prefetch compiled tree, which provides the pinned ChampSim objects and the frozen memory policy. Run screen.py to replicate direction-only screening. The first timing round runs stock, gshare, perceptron, tournament, tagged, path, loop and short-local. The second round runs confidence, segmented, ensemble and ensemble-path. Run freeze.py before long transfer timing. The exact source, simulator binary, workload and log hashes are preserved in the manifests. Trace metadata comes from the predecessor experiment and the swarm-core fresh file manifests. Archive trace payloads are intentionally separate from the logs.

Use `verify.py` to confirm stock parity and regenerate the arbitration and LLC counter tables, and `plot.py` to render the measured IPC comparison.
