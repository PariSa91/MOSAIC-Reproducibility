# Automated MOSAIC search: Round 01

The original frozen plans, search histories, policy implementations, counters, source/input hashes, successful and unsuccessful runs, analysis and figures are included where retained.
Local Qwen/SmolLM selection: actual prompt strings and logits appear in runs/*.jsonl; model acquisition identifiers in get_models.py; the later extension uses scripted selection. 

## Download and inspect

[Complete public-safe records](round-01-records.zip). The ZIP preserves original relative paths; independently check every included file against [contents.csv](round-01-contents.csv). Selected plans and results are provided below where retained. Reuse the exact compiler/simulator configuration and input-source hashes in the plans, scripts and logs; acquire trace data independently under the source license. Original trace binaries, weights, executable binaries and third-party reference-source copies are excluded. Original upstream/source manifests can reference omitted dependencies. No missing prompts, model identity, results or measurements are reconstructed.

Included files: 593; potential secret/non-text exclusions: 0.


---

# MOSAIC, first continuation round, 25 December 2026

Fixed before running. Six paired conditions use two local models and six model/seed combinations, two of which share seeds across models. All five arms use both training streams, the same grammar, starting policy 1100001 and 47 iterations, with one choice out of four options per iteration by balanced logits. Replay chooses a parent uniformly among three leaders, Elite always starts from the best, Branch starts a new branch every four steps. The control and MOSAIC diversify after five unsuccessful edits. Only MOSAIC chooses its four options by distance from known signatures, search history and within-menu alternatives, with extra priority for underused comparisons on stalls. The others use shuffled options. The arms are simplified search controllers. They do not reimplement external systems.

Primary selection maximizes mean demand hits relative to starting policy across the two recorded request streams (equal relative weighting), including the seed, ties earliest. A secondary mechanistic analysis nominates the best active long-window policy per MOSAIC run (modes 2-5 with at least one changed decision across training) and disables the entire additional learner for the same policies. Keep losses, nulls and missing outcomes. In addition, report the highest performing within-training nominee across all MOSAIC seeds separately, never as the mean. No selection on validation IPC. No fitting or smoothing the similarity curves. Compare independently defined algorithm features and rates of substantive scores for every proposed policy, with comparison to replay, elite and branching as well as the matched control. Test recurrence by counting separate visits to the old descriptive threshold below 0.55 after returning above it. These scales differ from the old paper's code similarity, so differences are descriptive only.

Full single-core ChampSim, 512 KiB, 16 ways. Use 500k warmup and 4.4M measured instructions, verify no wrapping. Evaluate LRU, SHiP++, Hawkeye for five apps lbm, mcf, milc, zeusmp, namd, preserving zero replacements. Report geometric means of ratios for each nominee and arithmetic average of gains over conditions. Reuse identical policy simulations once per trace. First evaluate the prior development window. Then compare all five arms on a disjoint 5M instruction slice of each program if available. Those slices are new phases of the same applications, not independent workloads. Previous MOSAIC is the six qualified selections listed in expansion/qualified/summary.csv. Compare them on the disjoint interval as well. Any further analysis is exploratory. No claims of statistical independence, universal priority or hardware feasibility. No latency or area charge in simulator.
