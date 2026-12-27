# MOSAIC V3 frozen design (frozen Dec 26 ~00:05 EST, before replicates v3_n3 r6/r7/r8, SUFFIX t2)
Method name in ctl_v3.py: v3_n3 (V2 = mosaic_n3 idea stage + blind reviewer, unchanged, plus the items below). Orchestration: loop_v3.js (= loop_multi.js; KEEP text asks for the robust score).
TRAIN = streams/450.soplex-247B.bin:1249817,streams/471.omnetpp-188B.bin:589809. 25 proposals per chain.
1. Robust fitness: each training stream cut into 4 equal disjoint phases of the measured window; R = mean of the 8 phase gains (total hit rate minus LRU, points) - 0.5*max(0, -worst phase gain). Computed on the UNGUARDED policy.
2. Fitness = clip(R/1.5, -6, 6) + (1 - in-loop overlap) + (novelty-1)/4. Inert mechanism (victim = LRU's victim in >90% of full-set evictions) gets the floor -6.
3. Guard (deployed policy): policy wrapped in set dueling vs LRU (v3/guard_head.h + guard_tail.h): ~128 policy-leader and ~128 LRU-leader sets chosen by a multiplicative hash of the set index, 6-bit PSEL, followers use the leader group with fewer misses; the inner policy sees every access.
4. Verifier facts in every prompt (training streams only): LRU/Belady/SHiP++ total and demand hit rates, writeback hit share, LRU stack profile of writeback and demand hits.
5. Per-policy diagnostics to the LLM and memory: robust score, per-stream gain, Belady bound and gap captured, % evictions differing from LRU, % evictions of one of the 8 most recent lines, demand and writeback hits vs LRU, 4 phase gains.
6. Knob tuning, no LLM calls: when a non-inert proposal sets a new chain-best raw R, one greedy pass over up to 8 integer #define/const knobs (halve, double, +-1 if <=4), accept if R rises >0.03, <=20 replays (+2 to score the tuned variant). Tuned variant archived as it=1000+i, can be a parent. Counted in log (tune_evals).
7. FINAL SELECTION RULE (fixed now): among archived policies (proposals and tuned variants) with in-loop overlap_nearest <= 0.5, the one with the highest GUARDED robust score R_g on the training streams; if none qualifies, highest R_g overall. Deployed file = its *_g.cc (guarded). `TRAIN=... SUFFIX=t2 python3 ctl_v3.py select v3_n3 <rep>` writes selected.json.
8. Log: reward = guarded mean gain (same definition as ctl_multi reward); raw_reward, R_raw, R_g, raw and guarded per-stream/per-phase details, sim_evals, tune_evals.
Development runs (disclosed, not results): v3_n3 dev0, dev1 (soplex only, 5 proposals each), dev2 (4), dev3 (3) on soplex+omnetpp.
Alternatives tried during development (all on stream.bin, omnetpp long, soplex long; 21 old policies + SHiP++/Hawkeye for the guard):
- Guard: 32+32 leaders by set-index bits with 10-bit PSEL (first version had the PSEL sign inverted: bug, fixed); hashed 32+32 with 10/8/6-bit PSEL; 64+64 with 10/8; 128+128 with 8/6 bits (chosen: best mean gain and regret on the two long training streams; SHiP++ guarded omnetpp 46.40 vs LRU 45.63, soplex 54.27 vs raw 53.98).
- Residency floor (never evict one of the 4 most recent lines) with and without dueling: worse than dueling alone for SHiP++/Hawkeye; dropped.
- Inert rule: none (dev0/dev1 chains collapsed to exact-LRU behaviour after 1-2 proposals), threshold 1% with -1 / -2 penalty (dev2/dev3 still collapsed to <1% divergence), final 10% with floor -6.
- Fitness performance scale: V2's clip(reward/3,+-1) replaced by R/1.5 clipped [-2,3], then [-6,6] (clip at -2 removed the gradient among losing mechanisms).
- Tuning: initially only for R>0; final: any non-inert new chain best.
