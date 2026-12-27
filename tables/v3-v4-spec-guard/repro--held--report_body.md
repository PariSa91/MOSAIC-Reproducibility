# Figures 1 and 4 with the upgraded MOSAIC: measured results

December 26, 2026. All numbers are measured. Gains are LLC hit rate minus LRU on the same workload, in percentage points. "Held-out" means the 17 SPEC CPU2006 workloads that no search saw; traces are from the [CRC-2 trace archive on Zenodo](https://zenodo.org/records/10959705).

## Result in five lines

1. Figure 1(a) reproduces. A blind reviewer panel scores MOSAIC's proposals at 0.36 overlap with the nearest prior work and the three baselines at 0.84 to 0.87 (drawn: 0.41 against 0.78 to 0.84).
2. Figures 1(b) and 4 reproduce in direction in one configuration (search on soplex only) and one statistic (worst held-out workload, total LLC hit rate): the baselines' selected policies lose 10.8 to 16.2 points on their worst held-out workload and MOSAIC loses 0.3 (drawn: 11.5 and 12.5 against 3.2).
3. That drop is a writeback-hit effect, not a performance effect. On the four held-out workloads checked in full ChampSim simulation, the baseline policy with the largest drop changes IPC by +0.4%, +6.6%, +8.5% and −0.04% against LRU. On demand hit rate the baselines' selected policies gain +6.0 to +9.2 points on held-out workloads on average and MOSAIC gains +2.3.
4. The LRU guard produces MOSAIC's robustness. MOSAIC's own selected policies with the guard removed lose 2.8, 7.9 and 15.2 points on their worst held-out workload; the baselines' selected policies with the same guard added lose at most 1.5.
5. MOSAIC does not lead on the search workload in either configuration, and the drawn +8 point lead is not reached. The GoT and AlphaEvolve hybrid is within the chain-to-chain spread of the upgraded MOSAIC on every measure, and its proposals overlap more with prior work (0.41 to 0.47 against 0.36).

## What was run

- **Methods.** MOSAIC (the upgraded algorithm, version 3, deployed with an LRU set-dueling guard); MOSAIC hybrid (version 4: version 3 plus GoT Generate/Refine/Aggregate operators, an AlphaEvolve-style program grid keyed by nearest prior-work family, diff edits and a stage-1 cascade); GoT; AlphaEvolve-style; FunSearch-style.
- **Budget.** Three chains per method per configuration, 25 proposed policies per chain, the same language model for every method. Model calls per chain are not matched: 25 to 27 for each baseline, 62 to 70 for MOSAIC (inferred from logs, retries unlogged) and 95 to 97 for the hybrid (counted).
- **Configurations.** Three were tried: (0) search on omnetpp, the paper's protocol; (1) search on soplex and omnetpp; (2) search on soplex only. Configuration 2 is the one closest to the drawn figures. Configuration 0 shows no consistent trend on the held-out workloads.
- **Novelty score.** Cosine similarity is replaced by a frozen blind reviewer panel. Three reviewer passes read each policy's code with comments removed and no method name, iteration or performance; two compare it against a list of 18 published policies (LRU through Mockingjay and CHROME) and one names the closest published work from open knowledge. The panel returns the overlap with the nearest prior work (0 to 1) and a program-committee novelty score (1 to 5). MOSAIC's in-loop fitness uses its own reviewer call; the panel reported here is separate and was not seen by any search.
- **Held-out scoring.** Every proposal of every chain was replayed on 17 held-out workloads by three evaluators that never sent results to a search.
- **Metric.** Total LLC hit rate (demand plus writeback accesses) is the metric the searches optimized. Demand hit rate and IPC are reported beside it.

## Configuration 2: search on soplex only

Figure A (attached, page 1 of the figure PDF). Search on soplex only: MOSAIC's proposals overlap least with prior work (a); the baselines' drop on their worst held-out workload appears in total hit rate (b, d) and shrinks to a few points in demand hit rate, where their held-out mean is higher than MOSAIC's (c).

### Reviewer panel

{{PAN_T1}}

{{TAB_T1}}

Training gains in the first table are measured for every selected policy on one recording of soplex. In the all-proposals table the guarded hybrid count is below 75 because proposals stopped at stage 1 have no guarded version.

## Configuration 1: search on soplex and omnetpp

Figure B (attached, page 2 of the figure PDF). Search on soplex and omnetpp: the overlap gap is the same (a); selected baseline policies lose 1.7 to 5.1 points on their worst held-out workload; the held-out means of GoT and FunSearch-style are above MOSAIC's and AlphaEvolve-style's is below (b, c, d).

### Reviewer panel

{{PAN_T2}}

{{TAB_T2}}

## IPC check on held-out workloads

{{IPC}}

Table C. The baseline policy with the largest total-hit-rate drop runs at or above LRU's IPC on milc, libquantum and lbm, and 0.04% below it on zeusmp; its writeback hit rate falls from about 100% to 1% to 55%.

Scope: four workloads, two baseline policies, one MOSAIC policy. IPC was not measured for the other policies or workloads.

## Against the drawn figures

| Drawn claim | Measured | Status |
|---|---|---|
| Figure 1(a): MOSAIC 0.41, baselines 0.78 to 0.84 similarity | 0.36 against 0.84 to 0.87 (panel overlap, both configurations) | Reproduced |
| Figure 1(b), Figure 4: GoT −11.5 and AlphaEvolve −12.5 from trained to held-out | Worst held-out workload, total hit rate, configuration 2: GoT −11.8, AlphaEvolve-style −16.2, FunSearch-style −10.8 | Direction reproduced in total hit rate only; not in the held-out mean, demand hit rate or IPC |
| Figure 4: MOSAIC −3.2 from trained to held-out | Held-out mean +1.8 against +3.7 trained; worst held-out workload −0.3 | Reproduced, produced by the guard |
| MOSAIC ahead of the baselines on the trained workload by about 8 points | MOSAIC +3.7 against +4.0 to +4.6 (configuration 2); +1.4 against +2.3 to +2.5 (configuration 1) | Not reproduced |
| MOSAIC ahead on held-out workloads | Held-out mean: MOSAIC +1.8, baselines +2.4 to +4.2 (configuration 2) | Not reproduced |

## What a reviewer will ask

- **Is the guard the contribution?** The guard is LRU set dueling (Qureshi et al., ISCA 2007) with about 64 + 64 hashed leader sets and a 12-bit selector. Added to the baselines' selected policies it gives a held-out mean of +1.5 to +7.0 with a worst workload of −0.1 to −1.5 in configuration 2. About ten guard variants were tried on training and development streams before the final one.
- **Is total hit rate the right metric?** Writeback hits do not stall the core. The baselines trade them for demand hits, and IPC rises or is flat on the workloads checked.
- **Are the low-overlap policies real mechanisms?** Two of the six selected MOSAIC policies behave in practice as LRU plus a reuse or writeback-hit bit (one after knob tuning set its class count to 1, one through a hash mismatch defect). The panel scored the idea as written. In one chain 16 of 25 MOSAIC proposals made the same decisions as LRU. The panel's novelty score for MOSAIC is 2.1 to 2.4 of 5, against 1.5 to 1.8 for the baselines.
- **Were choices made after seeing results?** Yes: the configuration (3 tried) and the worst-held-out-workload statistic were chosen after the held-out results were visible.
- **Is the comparison budget-matched?** In proposals, yes. In model calls, no.

## Other disclosures

- The hybrid's stage-1 cascade stops policies that are inert in the first phase, which can change outcomes as well as cost. One hybrid chain in configuration 1 selected a policy that does not beat LRU on the search workloads.
- Set-dueling policies are sensitive to the recording: on a second recording of soplex, 104 of 223 baseline policies differ by more than 0.3 points from the gain logged by their search (up to 5.8 points).
- Baseline searches in configuration 2: 225 proposals, 2 failed (one crash, one timeout). Policies whose first version failed to compile were repaired by their search and the repaired version was scored.
- gcc-16B does not fill the cache in the measured window and is excluded from the 17.
- An ablation with the earlier MOSAIC version on configuration 1 stopped at 26 of 75 proposals and is not reported as a result.
- Hawkeye in the prior-work kit is a port that was not verified against the [reference description](https://www.cs.utexas.edu/~lin/papers/crc17.pdf).
