# Protocol for the data-prefetcher searches, fixed before the first search call

Date: December 27, 2026. Requested by the PI: write the six search loops for data prefetchers, run them, and build the
prefetcher catalog in the same form as the replacement-policy catalog.

## Question
Does the search paradigm change which prefetching algorithms the model writes, in the way it did for LLC replacement?

## Design
- Six methods, three independent chains each (r0, r1, r2), 25 proposals per chain, counting compile failures and inert
  prefetchers. 450 proposals in total. No chain is restarted or dropped because of its result.
- Methods: `topk` (FunSearch-style), `replay` (AlphaEvolve-style), `got` (Graph-of-Thought), `v3` (MOSAIC V3),
  `v4` (MOSAIC V4 hybrid), `v8` (MOSAIC V8). Same model call and same budget as in the replacement study.
- Port rule: each loop is the replacement loop with only these parts exchanged: the task contract, the interface exemplar,
  the evaluator, the diagnostics shown to the model, and the prior-work list of the in-loop reviewer. Selection rules,
  schedules, operators, memory and fitness formulas stay as frozen for replacement.

## Task
L1D prefetcher, ChampSim hooks `prefetcher_cache_operate` and `prefetcher_cache_fill`, reached through `inc/pf_api.h`
(`pf_init`, `pf_operate`, `pf_fill`, `prefetch_line`). L1D 48 KiB (64 x 12), L2 512 KiB, LLC 512 KiB LRU, no other
prefetcher, single core. The 32 KiB metadata budget is a prompt constraint; it is not measured. The exact contract text is
`CONTRACT` in `pfeval.py`. Exemplar and reference: IP-stride (`refs/ip_stride.cc`, 1024 entries, degree 3).

## Evaluator used inside the searches
`harness_pf.cc`: replay of the instruction trace through a first-order out-of-order model (352-entry window, register
dependences, bimodal redirects) and three cache levels with prefetch arrival latency, an 8-entry prefetch queue, 16 L1D
misses in flight and a memory rate limit. Search window: 450.soplex-247B, 2M instructions warm-up, 6M measured, four equal
phases. Nothing else is visible to any search.
- `gain`: model IPC in % over IP-stride. Performance metric of `topk`, `replay`, `got` and `v8`.
- `covgain`: L1D load misses removed, in points over IP-stride (a late prefetch counts as a miss). Performance metric of
  `v3` and `v4`. This mirrors replacement, where V3 and V4 were fed total hit rate and V8 the metric closer to IPC.
- Inert: fewer accepted, non-redundant prefetch requests than 1% of loads. Replaces the "differs from LRU on <10% of evictions" rule.
- The LRU-fallback guard of V3/V4/V8 has no counterpart here. The deployed program is the raw prefetcher.
- Diagnostics shown to the MOSAIC variants per phase: gain, coverage, accuracy, late share, useless fills, refused requests,
  change in memory-level misses. They replace the Belady-gap and writeback diagnostics.
- V3/V4/V8 fitness: clip(R/1.5, -6, 6) + (1 - in-loop overlap) + (novelty - 1)/4, R = mean of the four phase values of the
  method's performance metric minus 0.5 x the worst phase if negative. Floor value for inert programs as before.
- Calibration against ChampSim IPC, done before the first search call: see the table at the end.

## Scoring after the searches
- Panel, frozen in `reviewer_pf.json`: two reviews with the 24-entry prior-work list and one open-knowledge review, blind
  (comment-stripped code only; no name, method, step or result). Novelty 1-5, overlap with the nearest prior work 0-1.
  The in-loop reviews are not used in results.
- Strategy family: one blind classification per proposal with the family list in `FAMILIES.md`, written before any proposal is read.
- ChampSim IPC (modern ChampSim, commit 5f0be14, `cs/config_pf.json`, wrapper `prefetcher/pfw`): 2M warm-up + 6M measured on
  450.soplex-247B, for every catalog entry, with no-prefetch, next-line and IP-stride controls.
- Trace not seen by any search: 471.omnetpp-188B, same window, for the catalog entries, if compute allows; reported
  separately. It is a SPEC trace and is not called held-out in the PI's sense (a workload prior work has not seen).

## Catalog selection, fixed now
100 entries: 14 topk, 14 replay, 14 got, 20 v3, 18 v4, 20 v8 (the split of the replacement catalog). Within a method: compiled,
non-inert proposals of all three chains, ordered by panel novelty, ties by `gain`. If a method has fewer eligible proposals,
its unused places stay empty and the count is reported.

## Predictions, written before the run
1. `topk`, `replay` and `got` proposals concentrate in the stride / delta-correlation families; the MOSAIC variants spread over more families.
2. Panel novelty is higher for `v3`, `v4`, `v8` than for the three baselines.
3. The highest ChampSim IPC in the catalog comes from a baseline method.
4. `v8` reaches higher IPC than `v3` and `v4`.
Each is reported as held, held in part, or failed.

## Limits known in advance
One model, one search workload, three chains per method, 25 proposals per chain. The search evaluator is a model, not ChampSim.
The panel scores the idea in the code, not its effect. Storage is not measured. The MOSAIC variants use about five model calls
per proposal, the baselines one.

## Calibration of the search evaluator (done before the first search call)
Thirteen programs (no prefetch, next-line with degree 1, 2, 4, a far next-line, IP-stride with degree 1, 3, 6, IP-stride with
next-line fallback, a random in-page prefetcher with 2 and 6 requests per load, a per-page delta prefetcher with degree 2 and 5),
ChampSim against the model, 450.soplex-247B, 2M + 6M instructions, IPC change over no prefetching:
```
450.soplex far8     champsim 0.3520 ( +23.0%)  model 0.3758 ( +13.1%)  diff -10.0
450.soplex ips1     champsim 0.3670 ( +28.3%)  model 0.4149 ( +24.8%)  diff  -3.4
450.soplex ips3     champsim 0.3952 ( +38.1%)  model 0.4402 ( +32.5%)  diff  -5.7
450.soplex ips6     champsim 0.4062 ( +42.0%)  model 0.4557 ( +37.1%)  diff  -4.9
450.soplex ipsnl    champsim 0.4240 ( +48.2%)  model 0.4555 ( +37.1%)  diff -11.1
450.soplex junk2    champsim 0.3843 ( +34.3%)  model 0.4174 ( +25.6%)  diff  -8.7
450.soplex junk6    champsim 0.3783 ( +32.2%)  model 0.4250 ( +27.9%)  diff  -4.3
450.soplex nl1      champsim 0.3572 ( +24.9%)  model 0.3899 ( +17.3%)  diff  -7.5
450.soplex nl2      champsim 0.3649 ( +27.5%)  model 0.3902 ( +17.4%)  diff -10.1
450.soplex nl4      champsim 0.3636 ( +27.1%)  model 0.3874 ( +16.6%)  diff -10.5
450.soplex none     champsim 0.2861 (  +0.0%)  model 0.3324 (  +0.0%)  diff  +0.0
450.soplex pgd2     champsim 0.3853 ( +34.7%)  model 0.4303 ( +29.5%)  diff  -5.2
450.soplex pgd5     champsim 0.4055 ( +41.7%)  model 0.4557 ( +37.1%)  diff  -4.6
450.soplex-247B: n=13 Pearson r=0.961 Spearman rho=0.967 max |diff|=11.1 points
```
The model gives a smaller gain than ChampSim for every prefetcher (by 3 to 11 points) and keeps their order closely.
Two changes were made to the model during calibration, before any search call and with no generated prefetcher in hand:
demand misses wait for a free miss buffer, and memory is modelled with 32 banks, open-row hits and a shared data bus in place
of a fixed latency. The first version ranked the random prefetcher with 6 requests per load above IP-stride with degree 3;
ChampSim ranks it below. Files: `cal/`.

## Changes after the freeze (transport only)
- Panel cell: the family classifier's reply budget was raised from 8192 to 16384 tokens because the tool refuses budgets below 16384; the first panel launch
  failed on this before any score was written. Worker count lowered from 10 to 4 (16 calls in flight is the tool limit). Instructions, schemas, prior-work
  list and family list are unchanged (`panel_pf_cell.js.frozen` keeps the frozen file).
