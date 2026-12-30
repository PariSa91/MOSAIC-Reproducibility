# Search controller mapping

The public MOSAIC version register defines V0–V6, and the repository separately identifies V7 with Round 07. This experiment compares portable analogues on a shared gem5 candidate grammar. The measurements are new; the historical engines and learned models are not executed as-is. Every arm sees the same frozen baseline, three search seeds, the same measured oracle, and six acquired policy evaluations per seed. Each seed begins with two identical randomized proposals across arms. Candidate scores are hidden until queried. A training score above the common hardware baseline requires the actual change to execute in gem5. A novelty preference cannot make an untested candidate the final nominee.

| Family | Pilot implementation | Historical component outside the pilot |
|---|---|---|
| Random | Uniform sampling without replacement | None |
| Performance-only | Nearest-neighbor prediction from measured IPC | No mechanism bonus |
| GoT-style | Multiple parent nodes with graph aggregation | Original LLM prompting and graph task modules |
| AlphaEvolve-style | Measured fitness tournament and local grammar mutation | Full LLM patch generation and population infrastructure |
| FunSearch-style | Sample an elite parent from a top-k measured archive | Full LLM generator and original island database |
| MOSAIC V0 | Compact feature history with diverse parent retrieval | Stored free-form summaries and embedding-based code crossover |
| MOSAIC V1 | Fixed grammar and mechanism diversity ranking; Archive and Split ranking controls | Legacy replacement grammar, V1.3 and V1.4 insertion leases and old replay interface |
| MOSAIC V2 | IPC-window pre-screen followed by frozen mechanism selection | LLM reviewer in the generation loop and adaptive replacement guard |
| MOSAIC V3 | Average and worst-workload scoring blended in selection | Exact phase-aware eviction search and LRU guard |
| MOSAIC V4 | Two-parent aggregation plus mechanism diversity | Original code transformation and phase-guard implementation |
| MOSAIC V5 | Performance contrast between two measured opponents | Opponent-specific cache eviction credit assignments |
| MOSAIC V6 | Opponent contrast with an additional worst-workload guard | Exact V5-derived streaming eviction fallback |

The two V1 lease versions remain available as their own measured ChampSim comparison in the repository. They are not relabeled as new gem5 results. The V5 and V6 policy-level features would require a compatible last-level replacement port to give them identical semantics here. Nominal version analogues cannot establish a win over the exact historical engines.


A frozen supplemental comparison adds the documented V7 ridge-and-diversity scheduling rule, the same scheduling rule from Round 08, and their matched no-novelty ridge control. It adds the single newly nominated design to a separate paired measurement batch. The original Round 07 delayed-regret and Round 08 randomized two-cost eviction engines remain independent ChampSim policy evaluations. The repository's Round 08 study names a round, so the supplement retains that name.
