# PORT_NOTES: MOSAIC loops V3 / V4 / V8, LLC replacement to L1D data prefetcher

Kit files were not edited. The kit was replaced at 3:29 PM by pf_kit2.tgz from /root: only harness_pf.cc changed (sha256 4af76666...5b8708, banked memory model) plus the PROTOCOL calibration appendix. The protocol is never read into a prompt, so no ChampSim number can reach a search. ref.json and all dry-run state were deleted and rebuilt; their sha256 values are in kit_sha256.txt.
Raw diffs against the frozen replacement sources are in port_diffs/:
- ctl_v3.diff: ../ctl_v3.py to ctl_pf_v3.py
- loop_v3.diff: ../loop_v3.js to loop_pf_v3.js
- ctl_v5.diff: ../ctl_v5.py to ctl_pf_v4.py
- ctl_v5base.diff: ../ctl_v5base.py to pfbase.py
- loop_v5.diff: ../loop_v5.js to loop_pf_v4.js

pfbase.py and ctl_pf_v3.py are rewrites of the evaluator-facing code, so those diffs are long. The sections below list every change in meaning.
loop_pf_v4.js is generated from the frozen loop_v5.js by make_loop_v4.py: 16 exact string substitutions, each asserted to match exactly once.

## Calibration (measured on this machine)
First kit: none 15295726.4 cycles, ip_stride 10680262.2 cycles, next_line gain −12.835 and covgain −17.567. All matched.

Kit 2 (used for every study run): none 18052253.2 cycles, ip_stride 13628650.2 cycles, next_line gain −11.851 and covgain −16.706, none.cc inert. All match the values /root gave. The phase-0 prefix still equals phase 0 of the full run on kit 2 (ip_stride, next_line). One full search-window evaluation takes about 1.4 s.

## File map
| Replacement (frozen) | Prefetch port | Methods |
|---|---|---|
| ctl_v3.py (V3 primitives and v3_n3 controller) | pfbase.py (shared primitives) + ctl_pf_v3.py | v3 |
| ctl_v4.py / ctl_v5.py (thought graph, QD database) | ctl_pf_v4.py (one file; `v4` or `v8` argument) | v4, v8 |
| ctl_v5base.py (V8 base library) | pfbase.py with METRIC="gain" | v8 |
| loop_v3.js | loop_pf_v3.js | v3 |
| loop_v4.js / loop_v5.js | loop_pf_v4.js (METHOD="v4" or "v8") | v4, v8 |

V4 and V8 were already the same controller; they differed only in the objective, DEMAND_NOTE and the II/KEEP objective words. The port keeps that relationship. v4 uses covgain with no extra note. v8 uses gain plus IPC_NOTE (mapped from DEMAND_NOTE).

## Unchanged (frozen)
- Schedules:
  - V3: start, exploit/explore cards, stall rule.
  - V4/V8: Generate for it < 5, then cycle RefineBest / Aggregate / RefineOther / Generate.
- Operators, selection of parents and elites, grid per reviewer cell, memory block (PRINCIPLES/DONTS/KNOBS/OPEN_Q), novelty block, review_note.
- Repair: up to 4 tries per proposal; a compile failure counts as a proposal.
- Tuning: same KNOB/SKIP regexes, the same greedy halve/double/±1 pass, accept only when R rises by more than 0.03, at most 20 evaluations, tuned rows logged as 1000+it.
- Fitness formula and constants: RMAX 4, B0 5, KPH 4 phases, LAM 0.5.
- Call budget, logging fields, reviewer prompts. The reviewer prior list, canon and schema come from the kit's reviewer_pf.json.
- Model call: tools.llm with the default model, as in the replacement runs.

## Changed: evaluator and score (port items 2–5)
- Evaluator: pfeval.score on the search window only (2M warm-up + 6M measured of 450.soplex, 4 phases). No other stream exists in the search path.
- Performance term: R = mean of the 4 phase values − 0.5 × the worst phase value if it is negative.
  - Phase value is `covgain` for v3 and v4, `gain` for v8 (pfbase.METRIC).
- Fitness = clip(R/1.5, −6, 6) + (1 − in-loop overlap_nearest) + (novelty − 1)/4.
  - The replacement-side rho/PSCALE rule is DROPPED; 1.5 is fixed per item 3.
- Inert: metrics.inert (accepted non-redundant prefetch requests < 1% of loads). This replaces "differs from LRU on <10% of evictions" (V3/V4) and the V8 demand-victim inertness. The floor is the same (−6).
- No guard: guard_src, the G-LRU and G-SHiP wrapping, guarded rescoring, deploy_files and the `g` archive field are DROPPED. select_v3 picks on raw R with overlap ≤ 0.5, otherwise overall.

## Changed: prompt content (item 1, 6, 7)
- CONTRACT, exemplar, GOAL, START: taken from pfeval.py. "policy"/"replacement policy" became "prefetcher" in all prompt strings.
- Verifier facts (pfbase.facts):
  - The LRU stack profile, Belady/OPT facts and SHiP++ reference are DROPPED.
  - Added: window counts for none, IP-stride and next-line; the objective paragraph per metric; the robust-score paragraph; and the paragraph "The prefetcher you write is the deployed program; there is no fallback. ... INERT ...".
  - v8 objective text: "REFERENCE TO BEAT: IP-stride" (mapped from "reference to beat: SHiP++").
- Per-phase diagnostics: gain, coverage, covgain, accuracy, late share, prefetched fills, useless fills, refused requests and the change in memory-level misses. These replace the Belady gap, divergence and demand/writeback diagnostics.
  - For v8 the line carries "(IPC is the objective; coverage, accuracy and the other counters are DIAGNOSTIC ONLY, NOT THE OBJECTIVE)".
- Stage-1 cascade (V4/V8): phase 0 only (`exe stream 2000000 1500000 1`), stopped with the inert rule above, then the full window.
  - Verified: phase-0-only counters equal PHASE 0 of the full run exactly, for ip_stride and next_line.
- ctl_pf_v4 "Interface check" paragraph was rewritten for pf_api.h: byte address, line = addr>>6, L1D set = (addr>>6)&63, which loads and fills are seen, and that a duplicate request is accepted but fetches nothing. It keeps the same intent: the signal must fire often, evidence must survive, scaling must not flatten to zero.
- "Design for net extra hits" became "Design for net extra misses removed in time":
  - IP-stride already covers per-PC strides; the opportunity is extra timely coverage without useless fills.
  - Think separately about how far ahead to prefetch and whether the line is used.
  - Avoid issuing the same few requests repeatedly.
  - The knob sentence is kept verbatim.
- GENERATE: "eviction rule" became "prefetch rule".
- REFINE: diagnostics "phase gains, gap captured, divergence and demand/writeback tradeoff" became "phase gains, coverage, accuracy, lateness, useless fills and refused requests"; "hiding it behind a fallback" became "hiding it behind a throttle".
- AGGREGATE: verbatim.
- NGOAL: "the robust demand/total hit rate score" became "the robust coverage score" (v4) or "the robust IPC score" (v8).

### Exact strings, V3 (loop_pf_v3.js)
- II: "Work only on the IDEA for the next prefetcher; do not write code. Propose exactly five prefetcher ideas that differ from each other, from every listed prior work and from every idea already built. At least three of the five must not use a per-PC stride, a next-line or stream rule, or a delta-history lookup as the deciding signal. Start each from a behaviour the listed works ignore and derive signal, objective and prefetch rule from it. Each must be implementable with the simulator interface, must change which lines are prefetched often, and should plausibly keep performance at or above IP-stride. ..." (the full string is in loop_pf_v3.js line 27).
- cardNote tail: "Implement this idea faithfully. The new signal must decide what is prefetched on most loads; do not fall back to a per-PC stride or a next-line rule as the main rule."
- KEEP: "THIS STEP: keep the parent's core idea, the signal and objective the reviewer credited, as the main rule for choosing prefetches. Find why it loses performance and fix that: how the signal is measured, when it is trusted, how fast it adapts, what happens for loads it knows nothing about. Known techniques may support the idea but must not replace it. The robust coverage score must rise: fix the phases, and the accuracy, lateness or useless-fill problems, where the verifier shows losses against IP-stride."

### Exact strings, V4/V8 (loop_pf_v4.js, ctl_pf_v4.py)
- II: "Work only on the IDEA for the next prefetcher; do not write code. Propose exactly three prefetcher ideas that differ from each other, from every listed prior work and from every idea already built. At least two of the three must not use a per-PC stride, a next-line or stream rule, or a delta-history lookup as the deciding signal. Start each from a behaviour the listed works ignore and derive signal, objective and prefetch rule from it. Each must be implementable with the simulator interface, must change which lines are prefetched often, and should plausibly keep performance at or above IP-stride. A combination of listed works is not acceptable. Use the verifier facts to explain a causal path to {more misses removed in time | higher IPC}. Avoid merely guessing the next address from the last one."
  - The braces mark the only v4/v8 difference: v4 uses the first phrase, v8 the second.
- Ideate addendum: "Answer the assigned BRANCH QUESTION three different ways. Each idea must account for both the misses it removes and the cost of useless or late prefetches. Check that the proposed signal fires on enough loads, often enough to matter; mechanisms relying on rare coincidences are not acceptable."
- cardNote tail: as in V3.
- KEEP: same as the V3 KEEP up to "...must not replace it.", then one of:
  - v4: "The robust coverage score must rise: fix the phases, and the accuracy, lateness or useless-fill problems, where the verifier shows losses against IP-stride."
  - v8: "The robust IPC score must rise: fix the phases where the verifier shows IPC losses against IP-stride."
- Branch questions (fixed, the same for all chains, used in Generate order):
  - (a) "What does the fill latency of earlier prefetches say about how far ahead to go? Turn the observed arrival time of prefetched lines into the decision of how far ahead to prefetch, without merely relearning a per-PC stride."
  - (b) "What happens to a prefetched line after its first use? Can the moment a prefetched line is first used, or evicted unused, reveal which lines to fetch next or which requests to stop?"
  - (c) "What recurring contexts shared across many PCs or pages can generalize which lines will be needed next? Keep enough independent observations to avoid relying on rare coincidences."
  - (d) "What cost does a useless prefetch impose on later demand misses? Use delayed evidence to infer which class of prefetch decisions removed more misses than it delayed or displaced."
  - (e) "What should adapt when the workload changes phase? Infer the local cost of prefetching for one class of loads at the expense of another, rather than selecting between entire prefetchers."
- IPC_NOTE (v8 only; mapped from V8's DEMAND_NOTE, which existed only for the demand/writeback distinction): "V8 OBJECTIVE (overrides any statement above about coverage): the score counts model IPC over IP-stride only, because the core stalls on the misses that are not removed in time. Coverage, accuracy and lateness do not count by themselves: a prefetch that removes a miss but arrives late, evicts a useful line or delays a demand miss at memory can lower IPC, and a missed prefetch for a load off the critical path costs little. The reference to beat is IP-stride, listed in the verifier facts."

## Grid cell (item 8)
- The reviewer's nearest_prior is normalised to the 24 prior-list families by regex (FAM in ctl_pf_v4.py): stms, sms, isb, ipcp, vldp, spp, bop, mlop, berti, pythia, bingo, dspatch, domino, triage, ampm, sandbox, imp, cdp, markov, fdp, ghb, stream, stride, nextline.
- overlap_nearest ≤ 0.5 gives cell `none`, as before.
- Unmatched names keep a normalised lower-case token. This fallback is the same as in V4.

## Dropped (could not map, or exists only for replacement)
1. Guard: G-LRU/G-SHiP wrapping, guarded rescoring, the deployment files and the `g` field (item 5).
2. PSCALE rho rule (fixed at 1.5, item 3).
3. LRU stack profile, Belady/OPT gap facts and SHiP++ reference (no prefetch counterpart; IP-stride is the reference).
4. Writeback-specific text and diagnostics. The demand/writeback distinction is mapped to gain/covgain via METRIC and IPC_NOTE (item 3).
5. TRAIN/SUFFIX environment and the multi-stream training set (single search window).
6. The V4 pilot-schedule branch (not part of the frozen study schedule).

## Plumbing changes (no effect on search behaviour)
- The V3 loop now caches each model call to runs/v3_r<k>/calls/<it>_<tag>.json, as the V4/V8 loop already did, so a cell boundary never regenerates a call.
- The V3 pending repair prompt is stored in state["pend"]["repair"] so it survives a resume.
- Per-proposal `calls`/`n_llm` are filled from the calls/ files.
- loop_pf_v4.js writes with tools.write, as loop_v5.js does.
- Locks live in /tmp/pflock_*.
- Chain directories: runs/<method>_r<k>; the disclosed pilot uses rep "p" and goes to runs/<method>_rp.

## Known tension (not resolved, flagged)
The kit GOAL text names IPC, while v3 and v4 optimise covgain (item 3). As in V3's replacement runs, the verifier facts and NGOAL state the actual score explicitly ("The score is COVERAGE ..."). GOAL itself is the kit string and was not edited.

## Dry check (no model calls; chains moved to dry_check2/, not part of the study)
The numbers below are from the first kit. On kit 2 the reduced dry rerun (v3 ip_stride/none; v4 and v8 knob/none) gave ip_stride R = 0.000, none inert / prefix_inert, and 7 tuning evaluations for v4 and v8.
Fake gen/rv files containing the refs were submitted through each controller.

| Method | Program | Result |
|---|---|---|
| v3 | ip_stride | R = 0.000, fit 0.0 (overlap 1.0) |
| v3 | next_line | R = −29.84, fit −6 |
| v3 | none | inert = true, fit −6 |
| v3 | broken | repair 1–4, then compile failure logged |
| v4 | ip_stride + #define DEGREE | R = 0.000, fit 0.6 (overlap 0.4, cell none) |
| v4 | its tuned row 1000 (7 evaluations) | R = +8.19, covgain +7.95, gain +3.03 |
| v4 | next_line | R = −29.84, cell stride |
| v4 | none | prefix_inert |
| v4 | broken | compile_failed after 4 repairs |
| v8 | ip_stride + #define DEGREE | R = 0.000 |
| v8 | its tuned row 1000 | R = +3.86 (gain) |
| v8 | next_line | R = −20.72 |
| v8 | none | prefix_inert |
| v8 | broken | compile_failed after 4 repairs |

- The next_line R values follow from its phase values and the formula.
- The ip_stride reference file declares `const int ENTRIES = 1024, DEGREE = 3;` on one line. The frozen KNOB regex does not match that, so it shows 0 knobs. This is unchanged behaviour.
- Both JS loops pass `node --check`.

## Pilot (chain rp, ITERS=1, disclosed, not part of the study)
- v3: compiled, not inert, R −64.60.
- v4: prefix_inert.
- v8: compiled, R −51.15, 6 tuning evaluations.
- All used 5 model calls each.
- No script errors. One logging fix was made after the pilot: the tuned rows (1000+it) now also carry desc, tries (0) and sha. Search behaviour is unchanged.
- Checked: the rebuilt prompts contain no replacement wording. The only "evict" mentions are from the kit contract (pf_fill evicted_addr) and the ported design text.

## Study result (9 chains × 25 proposals, kit 2, measured)
Best = the row with the highest raw R among compiled, non-inert rows, tuned rows included. Its gain and covgain are whole-window values. "inert" counts both inert and prefix_inert proposals. calls = model calls, including review, idea and memory calls.

| Chain | Compiled | Inert | Repairs | Best row | R | gain | covgain | calls |
|---|---|---|---|---|---|---|---|---|
| v3 r0 | 25/25 | 9 | 1 | 1023 | +16.03 | +9.91 | +15.58 | 90 |
| v3 r1 | 25/25 | 9 | 1 | 13 | −3.60 | −1.84 | −1.80 | 96 |
| v3 r2 | 25/25 | 7 | 1 | 1019 | −1.55 | −0.16 | −0.53 | 94 |
| v4 r0 | 25/25 | 19 | 0 | 1004 | −53.59 | −24.46 | −20.10 | 102 |
| v4 r1 | 25/25 | 23 | 2 | 23 | +6.99 | −7.44 | +7.34 | 111 |
| v4 r2 | 25/25 | 16 | 1 | 1018 | −20.16 | +0.61 | −6.30 | 111 |
| v8 r0 | 25/25 | 10 | 1 | 1022 | +0.31 | +0.25 | −0.28 | 102 |
| v8 r1 | 25/25 | 11 | 1 | 1018 | −6.27 | −0.20 | −7.82 | 103 |
| v8 r2 | 25/25 | 8 | 0 | 1013 | +8.18 | +7.55 | +14.46 | 95 |

- Pilots used 15 calls (5 per method). No compile failure survived the repair budget.
- Deviations after GO: one logging-only fix (tuned rows carry desc, tries, sha).
- Cells were relaunched at each boundary; every resume used the cached calls, so no call was regenerated.
- Once (v3 r1, it 13) a submit outlived its cell. The next cell waited on the chain lock and resumed from the saved state. No double submit.
