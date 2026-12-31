# Round 21 · Candidate disagreement · 2026-12-30

Round 20 preserved CF comparisons across writebacks but found no demand labels
in its holdout. BC and facesim offered no comparisons. This round changes the
challenger while holding the parent, clean-first behavior, and first-demand
credit loop fixed. Compare the original oldest line, the highest-scoring
non-incumbent under the inherited eviction score, and the highest-scoring
non-incumbent with no recorded demand hit since insertion (fallback to the
unrestricted runner-up). Inherited tie breaking uses recency. Use margin 3072
unless explicitly marked wider (6144), a 16-fill deadline and 1/16 fixed
probing. Censoring across writeback is either inherited cancel or carried.
Run passive, fixed-probe, victim-only and two-sided arms where listed in run.py.
Compare full-set decisions, original oldest agreement, margin rejection,
opportunities, ticket openings, demand labels and actual IPC. Selection sees
IPC only in training. Every supplied setting and baseline is evaluated.

Run the three reused development traces with seeds 210011 and 210012, 200k
warmup and 1.4M measured. Freeze reward as half mean and half minimum IPC/LRU.
Matched controllers use three search seeds 2101–2103 and eight proposals,
with shared menus. Compare ridge plus categorical novelty, performance-only
ridge, nearest neighbor and uniform. Nominate earliest maximum.
Verify native LRU, SHiP++, Hawkeye, Round 19 and the Round 20 nominee. Round 20
selected exactly the Round 18 policy, with no Round 20 feedback enabled.

Holdout priority is Triangle and Components-Shortcut from Athena, [24M,27M)
records. These workload families may have appeared outside these automated
searches. Compare their exact source and windows against retained manifests.
Include CF [48M,51M) as a previously studied family and fill in fluidanimate
[48M,51M) only if either primary download fails. Freeze workload availability
before held-out collection. Rerun all settings at seeds 210021–210023 with 400k
warmup and 2.4M measured instructions. Compute paired geometric-mean IPC ratios
from retired instructions and cycles. Show every proposal's descriptor cosine
to the prior-art bank, without fitting v1 endpoints. Local acquisition models
are deterministic statistical surrogates. Search invokes no language model.
