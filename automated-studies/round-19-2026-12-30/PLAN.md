# MOSAIC Round 19 · 2026-12-30

Round 18's correction had no held-out opportunities because the parent had to
disagree with its lifetime-adjusted variant and win the first reuse comparison.
Here the challenger is the oldest resident, compared with the actual inherited
policy's final nominee. Eligible pairs disagree and their inherited score gap is
at most 768 or 3072. The plan is frozen before any Round 19 measurements.

For each set keep at most one live race. At an eligible fill, record both
addresses and the action, regardless of which candidate was evicted. Settle on
the first demand reuse of either, censor on a nondemand reinsertion of the
evicted tag or overwrite of the retained line, and expire after 16 full fills
to that set. Lost later races are counted. Adaptive policies choose the oldest
candidate when the signed score favors it by 2 or on a deterministic 1-in-16
exploration probe. Pooled and dirty-pair/pressure-context scoring use the same
footprint. The lightweight regret control uses only returns of the evicted
candidate for updates and has the same timer, probes and context. Compare
inherited, passive audit, frozen probes, always oldest when eligible, pooled
paired updates, contextual paired updates and contextual return-only regret.
Report actual changed choices and activation, including warmup.

Development uses two seeds on the three reused traces from Round 18. Score
0.5 mean plus 0.5 minimum IPC/LRU. The catalogue is the same for four controllers
(ridge novelty, identical performance-only ridge, nearest, uniform) with three
seeds and eight offers per chain. The two margins and seven named modes are
supplied. The controllers nominate settings. Each proposal reveals only its own
stored simulator result. No LLM or checkpoint inference. Select the earliest
observed maximum; no imputation or outcome-aware tuning.

For out-of-sample testing use facesim at 750M, Ligra BC at 500M and, if available,
CF as a familiar-family stress check. Use [40M,45M) windows, three execution
seeds, 500k warmup and 4.4M ROI. If downloads fail, replace the missing workload
with fluidanimate [40M,45M) before any policy outcomes and label the family as
previously studied. Keep any failures. Validate against native baselines and
the released Round 18 nominee on identical steppings. Replay is not used.
