# Round 22 · Screening and blockwise eviction credit · 2026-12-31

Round 21 opened more comparisons but observed no demand-reuse labels in
its held-out graph windows. Test whether the observation bottleneck persists
on a different panel and whether credit based on blocks of demand outcomes
improves on the inherited signed counter when labels are available.

Supply an eight-label block per dirty/pressure context. Each label votes
for the incumbent or challenger using the observed demand-reuse ordering
and the actual eviction action. After eight labels, permit the challenger
if at least six favor it. Replace that decision at the next completed
block. The same 1/16 probing rate applies while learning and while a context
has insufficient evidence. Censored or expired comparisons cast no votes.
This is an engineering threshold, not an inferential confidence bound.
Compare with the signed contextual counter, victim-only credit, fixed
probe, passive audit, and native parent. Hold pair deadline at 16 same-set
fills, carry across writebacks and margin at 3072. Test the inherited
runner-up and cold challenger. Include native LRU, SHiP++, Hawkeye, and
the Round 20 and Round 21 seed-matched policies under the same simulator.

Use mcf, canneal and cactu_s3477 from earlier experiments as development.
Reuse the fixed training objective (half mean and half minimum IPC/LRU),
two execution seeds 220011–220012, 200k warmup, 1.4M ROI. All controllers
share their menus. Three search seeds 2201–2203, eight proposals, earliest
maximum. Compare ridge with 0.10 distance bonus to performance-only ridge,
nearest neighbor and uniform. No LLM calls. The mechanisms and operators
are supplied. Search chooses from their parameterizations.

Attempt fresh source identities streamcluster drop250M, raytrace drop23500M,
and SPEC 481.wrf-1254B, from Athena's manifest. Try CF as a prespecified
fallback only if fewer than two preferred inputs verify. Use development-
independent screening windows [104M,105.5M) and reserved confirmation
windows [108M,111M), 200k/1M and 400k/2.4M warmup/ROI, respectively. For CF,
these windows follow the identified earlier automated phases. Screen using
a passive runner-up audit with seed 220031. Mark active if there are at least
1,000 full-set decisions and 12 demand labels per million retired instructions
as counted over the entire measured simulation, including warmup in the
policy counters. Retain and evaluate every verified holdout, irrespective of
screen status. Screening results do not affect nomination or exclusion.
Confirm at seeds 220021–220023. Report exact windows, prior family exposure,
all missing inputs, IPC, hit rates and activation. Plot every proposal's
descriptor similarity as a qualitative check of the v1 Figure 2 hypothesis.
