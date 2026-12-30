# Round 20 · Writeback-tolerant eviction feedback · 2026-12-30

Round 19 found that nondemand reinsertion, mostly writeback, canceled many CF
comparisons before a demand label could arrive. Keep the ticket when the evicted
address returns via writeback and the retained way is intact. Demand reuse of
that evicted address may now be a hit or a miss. The first demand reuse of
either contestant still settles the ticket. Keep the original age deadline,
retained-way overwrite censor and prefetch censor. The address identities are
exact line addresses. This is an observation of reuse in the executed cache
trajectory and supplies no counterfactual timing guarantee.

Hold the Round 19 incumbent/challenger, 3072 score margin, per-set one-ticket
budget (12,296 native bytes), dirty/pressure context and fixed 1-in-16
deterministic probe. The catalogue is native, inherited fixed probe, and
writeback-tolerant matched fixed probe, pooled learning, contextual learning
and victim-only contextual learning at 16 and 64 fills. Also run horizon-matched
contextual learning with original censoring, native LRU, SHiP++, Hawkeye, and
the previous MOSAIC search winner. The previous winner is the actual Round 19
library with regret at the first seed and fixed probe at the second/third.

Freeze score at equal parts arithmetic mean and minimum IPC/LRU on the three
reused training workloads, two execution seeds. Three search seeds and eight
evaluated proposals per controller with shared slates. Ridge with a novelty
bonus of 0.10, ridge with performance only, nearest neighbor and uniform
reveal only queried native outcomes. Earliest maximum wins. Score every run,
preserve missing results and record the nominations before holdout. Binary
descriptor similarity is a mechanism-level comparison to v1's hypothesis,
using its own reference bank and no fit to the historical curve. No LLM
invocation. The ticket rule, representation and candidate catalogue are
human/assistant supplied. Search only selects among those choices.

Use 200k warmup and 1.4M measured instructions for development. Holdout uses
3M source records, [45M,48M), with 400k warmup and 2.4M measured instructions.
Test facesim and BC if source hashes verify; CF is included as a familiar-family
transfer diagnostic. Add fluidanimate only if either download fails. All
available holdout workloads use three new execution seeds. Run all ablations
and report per workload and paired geometric means. Report labels after
writeback, eviction changes, hit rates, IPC and state overhead. Preserve
failures and indicate which workload families appeared in previous research.
