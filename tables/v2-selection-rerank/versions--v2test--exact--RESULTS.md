# Measured IPC and estimated IPC for final selection

This follow-up compares two ways of ranking the same generated policies. Every row uses the same ChampSim windows. The measured score is the instruction count divided by cycles on the training workload omnetpp. The estimate comes from the previously calibrated replay of the training workload. Reranking after search does not change the proposals or the search path. This comparison is exploratory because earlier outcomes on these workloads were known before the follow-up. PLAN.md fixes the comparison.

There are 375 successful training measurements for 375 candidates and 116 distinct transfer measurements for the winners. The total includes 94 matching policy-workload logs reused from the first experiment. The counts include only completed simulator runs. Input source hashes, raw counters, reviews and every selection are supplied.

## Measured IPC gains over the supplied LRU

Each number is the mean across three selections, one from each search run. Transfer gives equal weight to mcf, soplex, lbm and milc. For V2 only, the + q rule maximizes in-loop novelty and non-overlap within one percentage point of the highest IPC gain. The final panel did not enter selection. Panel novelty averages the three archived AI review prompts across the selected policies.

| Archive | Selection | omnetpp | mcf | soplex | lbm | milc | Transfer | Panel novelty | Nearest overlap |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| MOSAIC V2 | Estimated IPC | +1.107% | +0.948% | +1.579% | +7.974% | +0.452% | +2.738% | 2.278 | 0.378 |
| MOSAIC V2 | Measured IPC | +1.135% | +0.930% | +1.673% | +6.955% | +0.452% | +2.502% | 2.278 | 0.411 |
| MOSAIC V2 | Estimated IPC + q | +1.012% | +0.839% | +1.196% | +6.573% | +0.426% | +2.258% | 2.500 | 0.417 |
| MOSAIC V2 | Measured IPC + q | +1.048% | +0.817% | +1.208% | +6.560% | +0.432% | +2.254% | 2.556 | 0.411 |
| Top-k | Estimated IPC | +1.345% | +0.558% | +1.801% | +9.422% | +0.265% | +3.011% | 2.000 | 0.844 |
| Top-k | Measured IPC | +1.403% | +0.590% | +2.623% | +8.690% | +0.246% | +3.037% | 1.889 | 0.883 |
| Graph search | Estimated IPC | +1.468% | +1.403% | +3.098% | +11.193% | +0.662% | +4.089% | 1.722 | 0.781 |
| Graph search | Measured IPC | +1.480% | +1.437% | +2.827% | +9.656% | +0.662% | +3.645% | 1.889 | 0.661 |
| Replay | Estimated IPC | +0.762% | +0.734% | +1.799% | +7.969% | +0.458% | +2.740% | 2.000 | 0.876 |
| Replay | Measured IPC | +1.098% | +0.713% | +0.533% | +8.246% | +0.449% | +2.486% | 1.944 | 0.856 |
| Original objective | Estimated IPC | +1.286% | +1.384% | +3.001% | +8.520% | +0.662% | +3.392% | 2.000 | 0.722 |
| Original objective | Measured IPC | +1.357% | +1.378% | +2.979% | +9.416% | +0.662% | +3.609% | 2.000 | 0.711 |

## How often did the IPC rankings agree?

The first column counts runs for which maximizing estimated and measured IPC selected the very same source file. The next column is the mean increase in measured training IPC gain from using the measured ranking. The corresponding transfer change uses the same two sets of winners. These are percentage-point differences.

| Archive | Same choice out of 3 | Training change | Transfer change |
|---|---:|---:|---:|
| MOSAIC V2 | 1 | +0.028 | -0.236 |
| Replay | 0 | +0.336 | -0.254 |
| Top-k | 0 | +0.058 | +0.026 |
| Graph search | 1 | +0.012 | -0.443 |
| Original objective | 2 | +0.071 | +0.217 |

## Audit and rerun

- candidates.csv and all_training.csv list every source and its training outcome. all_proposals.csv adds the post-selection review records. counters.csv includes instruction, cycle, LLC event counts and a reuse flag for each complete case. The raw logs and all policy sources are included. The original index starts at zero. The figures in rank_summary.csv describing similarity and panel scores average proposals at indices 15 through 24, independent of final policy selection.
- by_run.csv lists every winner with scores and all workload gains. methods.csv aggregates those winners. Some rules choose identical policies. No comparison of policies selected on different runs is paired across archives.
- To regenerate the tables, run python3 verify.py from the parent directory. To rerun all simulations, first run bash rebuild.sh there, then bash rerank.sh in this directory. The fifth worker used for the recorded run accelerated the training queue only. The rebuild uses the same formulas in a four-worker queue. The default network retrieval is subject to availability of the Zenodo trace prefixes. The offline path uses the archived inputs listed in the parent trace manifest.
- Both experiments here share the one-core configuration, supplied reference implementations and short windows in the parent PLAN.md. Earlier archived experiments had different trace windows. Treat the new measurements separately.
