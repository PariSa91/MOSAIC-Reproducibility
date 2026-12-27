# MOSAIC Figure 2: measured reimplementation

## Result
A reviewer-style idea-novelty objective keeps the search away from known policies. Replay, top-k and Graph-of-Thought search return to them.
All values are means over iterations 16-25, with the three independent runs in parentheses.

| Method | Overlap with nearest of LRU, SHiP++, Hawkeye | Overlap with nearest published policy | Novelty, 1-5 | Policies scoring 2.5 or more |
|---|---|---|---|---|
| Replay (AlphaEvolve-style) | 0.77 (0.77, 0.81, 0.72) | 0.87 (0.84, 0.86, 0.90) | 1.92 (1.98, 2.00, 1.78) | 0 of 75 |
| Top-k (FunSearch-style) | 0.79 (0.76, 0.79, 0.81) | 0.83 (0.83, 0.81, 0.86) | 2.00 (2.00, 2.00, 2.00) | 0 of 75 |
| Graph-of-Thought | 0.59 (0.74, 0.54, 0.48) | 0.85 (0.94, 0.87, 0.75) | 1.44 (1.33, 1.32, 1.66) | 0 of 75 |
| MOSAIC, original objective | 0.54 (0.48, 0.67, 0.46) | 0.68 (0.66, 0.75, 0.63) | 2.00 (2.00, 2.01, 2.00) | 0 of 75 |
| MOSAIC, idea-novelty objective | 0.29 (0.32, 0.32, 0.24) | 0.40 (0.39, 0.46, 0.34) | 2.36 (2.40, 2.01, 2.67) | 27 of 75 |

Both overlap measures separate every idea-novelty run from every run of every other method. A reviewer prompt that the search never used
gives the same picture (nearest standard policy: 0.76, 0.79, 0.58, 0.52, 0.26 in table order).

## What is and is not supported
Supported by these runs:
- Replay and top-k converge on known ideas within 2-5 iterations and stay there.
- An explicit idea-novelty objective prevents that convergence, in all three fresh runs.

Not supported by these runs:
- The 0.78 crossings at iterations 7, 11 and 15. With the paper's own text-embedding cosine, none of the 375 policies reached 0.78
  (late means 0.62, 0.63, 0.60, 0.53, 0.49).
- Smooth curves. Graph-of-Thought alternates between exploring and returning to known policies.
- Dips at crossovers. Crossover and refinement steps have similar overlap (0.26 and 0.29).
- MOSAIC with its original embedding objective producing more novel ideas. It lowers overlap, but its novelty equals top-k (2.00), and its
  overlap range touches Graph-of-Thought's.
- Higher speed from the novelty objective. See below. Novelty in one of the three runs (2.01) is level with top-k.

## Algorithm change
1. Objective: clip((IPC/IPC_LRU - 1)/3%, -1, 1) + (1 - idea overlap with nearest prior work) + (novelty - 1)/4.
2. Idea stage at the start, at each crossover, and after two steps without gain: five ideas are proposed, a blind reviewer compares them
   with 18 published policies and with ideas already built, and the best one is implemented.
3. Refinement between idea stages keeps the credited idea and raises IPC.
4. Crossover chooses the second parent by reviewed novelty instead of embedding distance.

## Versions tried
| Version | Change | Length | Overlap / novelty, all iterations | Outcome |
|---|---|---|---|---|
| mosaic | Paper's objective | 3 x 25 | 0.54 / 1.83 | Comparison method |
| replay_n | Replay plus reviewer objective | 8 policies | 0.46 / 2.04 | Pilot, stopped |
| mosaic_n | MOSAIC plus reviewer objective | 7 policies | 0.46 / 2.00 | Pilot, kept rebuilding SHiP-like counters |
| mosaic_n2 | Idea stage at every step | 15 policies | 0.27 / 2.13 | Novel, IPC mostly at or below LRU |
| mosaic_n3 | Idea stage only when needed | 3 x 25 fresh (plus 12 pilot) | 0.28 / 2.3 | Final, frozen before the fresh runs |

## Full ChampSim check (IPC change over LRU; 2M warm-up, 8M measured)
Best policy of each run by search IPC.

| Policy | omnetpp | mcf | soplex |
|---|---|---|---|
| SHiP++ | +5.3% | +6.7% | -1.5% |
| Hawkeye (own port) | +1.4% | +8.1% | -1.3% |
| Replay | +3.5, +2.9, +4.5% | +9.0, -0.0, +6.2% | +1.0, -6.7, -3.1% |
| Top-k | +1.9, +2.8, +5.3% | +0.9, +0.4, +8.6% | +1.5, -5.8, -2.4% |
| Graph-of-Thought | +3.9, +2.6, +3.1% | +1.2, +8.2, +5.6% | -9.6, -2.5, +1.8% |
| MOSAIC, original | +2.6, +3.3, +5.0% | +4.4, +8.2, +1.2% | +2.6, -0.2, -1.7% |
| MOSAIC, idea-novelty | +3.6, +3.9, +1.9% | +1.2, +2.0, +0.0% | -6.4, -3.1, -5.8% |

The search saw omnetpp only. The bzip2 window does not react to LLC policy (all within 0.01%) and is left out of the table.
The strongest idea-novelty policy that is also faster on omnetpp is "Fill-Phase-Coherent Concentration Escape Clock"
(novelty 2.8, +3.6%): it evicts cold lines from a page signature that dominates the same way across a group of 32 sets.

## Method and limits
- 5 methods x 3 runs x 25 iterations = 375 policies, plus 42 pilot policies. All are scored and all are in `scores.csv`. No run was dropped.
- Draft Figure 2 uses 50 iterations; the horizon was cut to 25 for compute before late-iteration scores were seen.
- Scoring: three blind LLM reviews per policy from comment-free code. Two use the list of 18 prior policies, one uses no list.
  The two prompts agree (Spearman 0.85 for overlap, 0.74 for novelty). Known policies and disguised copies score 1-2.
- The same model family writes and reviews the policies. A small human review sample would remove that weakness.
- The y-axis is not the paper's metric. It is reviewer-judged idea overlap, so the paper text and axis label must change with the figure.
- One model instead of four, no temperature control, search fitness from a fast replay of the omnetpp LLC stream (r = 0.87 with
  ChampSim IPC over 32 policies), short windows, baselines adapted to one proposal per iteration.
- The comparison runs use replicates 0-2 and the final MOSAIC version uses fresh replicates 3-5, because 0-2 were used to tune it.
- Protocol and every dated revision: `PROTOCOL.md`.

Trace source: https://zenodo.org/records/10959705
Policy sources: https://github.com/JustinFCalderon/champsim-llc-replacement, https://github.com/SorayaMobaraki/cache-replacement-policies

## Draft caption
Figure 2. Idea overlap with the nearest of LRU, SHiP++ and Hawkeye (a), overlap with the nearest published policy (b) and reviewer novelty
(c) over 25 search iterations; lines are means and bands are ranges of three runs.
