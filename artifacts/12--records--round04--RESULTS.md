# MOSAIC Round 04 | 26 December 2026
**Continue.** The stream fallback helped more than the opponent-specific learner. None of the comparisons establish the milestone. All eight workloads are development data.

## Geometric mean IPC change (%)
Equal weights across applications and three search seeds. One simulation per distinct binary, mode, ID and input. The previous comparison uses the first three Round 03 winners. Control has the same menu, model and selection with zero exploration bonus. Modified controls include the identical fallback.

| Configuration | LRU | SHiP++ | Hawkeye | Matched control | Same policy without opponent lookup |
|---|---:|---:|---:|---:|---:|
| SPEC W2 primary | +0.919 | −0.051 | −0.183 | −0.098 | +0.086 |
| Athena primary | +0.571 | −3.928 | −3.722 | −0.160 | +0.026 |
| SPEC W2 exploratory fallback | +1.463 | +0.488 | +0.355 | +0.133 | +0.016 |
| Athena exploratory fallback | +3.888 | −0.760 | −0.547 | +0.152 | +0.012 |

Primary vs Round 03 was −0.040% on SPEC, +0.173% on Athena. Against nearest-neighbor selection the corresponding differences were −0.066% and −0.061%. Training fitness uses demand hits. IPC here is retired ROI instructions divided by cycles. Primary total/demand LLC differences from LRU were −1.636/+0.026 percentage points and +0.051/+0.127 respectively.

## Attribution and scope
The contingency rule was introduced after seeing that none of the selected MOSAIC policies learned any PageRankDelta preferences. After 32 consecutive fills in a set without a recorded hit, it chooses the most recently inserted line. Modified MOSAIC beat modified Control on two of three SPEC seeds and all three Athena seeds. Plain LRU with the same supplied rule already gained 1.100% and 3.039% over LRU. On PageRankDelta modified MOSAIC gained 8.880% vs LRU and tied modified Control, while LRU with the rule gained 8.889%. All three primary MOSAIC policies had zero demand hits there. The fallback reduced writeback hits from 17,781 to 14,071 while IPC rose. There is no evidence of improved demand reuse on this workload. Simulator timing, memory traffic and writeback handling warrant checking before inferring a hardware benefit. The 11.10% PageRankDelta shortfall in the primary run uses SHiP++ as denominator. SHiP++ was about 12.49% faster than primary MOSAIC. No turnover on namd or fluidanimate, both retained.

## Cost and originality
The supplied 4,096-entry table adds 4,096 bytes plus instrumentation to Round 03. The full C++ object is 1,265,944 bytes, increasing to 1,266,464 with the fallback. Storage for 32 tickets per set remains allocated even with shorter horizons. These are host object sizes. Timing, hardware storage optimization and power are unmodeled. Across the three nominees, SPEC had 356,728 lookups and 62,134 overrides in 665,665 valid evictions. Athena had 58,621 lookups and 2,120 overrides in 76,943. Fallback executed on 743,543/844,533 and 40,320/88,688 evictions respectively, including warmup. It can supersede an earlier override. The extra table has little measurable benefit once the fallback operates. The fallback resembles insertion policies that limit stream residency (Qureshi et al., ISCA 2007, https://jaleels.org/ajaleel/publications/isca2007-dip.pdf). Both mechanisms were supplied. Search only chose configurations.

## Figure 2
564 measured proposals, 346 distinct, all verified with UBSan. No missing steps. Mechanism cosine ranged 0.767–0.791 in all four controllers. MOSAIC averaged 0.7834 and Control 0.7821. Their scores tied on 88/141 matched steps. MOSAIC was lower on 18 and higher on 35. Its training fitness was lower on 72, tied on 27 and higher on 42. No proposal went below 0.55. This narrow grammar cannot establish the v1 source-code trend or test crossover dips. Each seed uses 47 shared menus without crossover. Prior methods remain in trajectories.pdf and in the nested originals.

## Next
Freeze a selector that distinguishes dirty streaming from useful demand reuse, compare against direct LIP and LRU plus the stream rule, and measure writeback traffic, queue occupancy and stall cycles on unseen workloads. Use a smaller sampled table. Keep controls matched before any further tuning. No independent novelty confirmation or unseen-workload replication yet.
