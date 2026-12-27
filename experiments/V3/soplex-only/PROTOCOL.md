# Protocol, fixed before the first search run

Claim under test (Figure 2): replay, top-k and Graph-of-Thought proposals enter cosine similarity >= 0.78 to the
nearest of LRU, SHiP++ and Hawkeye by iterations 7, 11 and 15 and stay there. MOSAIC stays in 0.50-0.66.

- 4 methods, 50 iterations each, 3 independent replicates. Same model, prompt contract, LRU exemplar, trace and window.
- Trace: 471.omnetpp-188B, 2M warm-up + 3M measured instructions, ChampSim CRC-2 config 1.
- Similarity logged for every proposal, whether or not it compiles or scores well.
- Two metrics, both reported: `sim_paper` (Appendix A text: name + description + code, MiniLM, 256-token truncation)
  and `sim_full` (whole program, comments removed).
- Every replicate is plotted. No run is dropped or restarted because of its result.
- Any algorithm change made after seeing these results is reported as a separate, labelled variant.

Known differences from the paper: one backbone instead of four, so rotation (section 4.7) is off; sampling temperature
is not settable; short simulation window; Hawkeye baseline is a port written for this run.

## Revision before any search run: novelty of the idea

Requested by the PI: novelty is the novelty of the algorithmic idea, scored as an ISCA/HPCA/MICRO reviewer would.
- `reviewer.json`: blind reviewer (sees code without comments, not name, method or iteration) scores novelty 1-5 and idea
  overlap 0-1 with LRU, SHiP++, Hawkeye and with the nearest of 18 prior works. Calibration: runs/calibration.json.
- Two added methods use it as an objective: `mosaic_n` and `replay_n`.
  fitness = clip((IPC/IPC_LRU - 1)/3%, -1, 1) + (1 - overlap_nearest) + (novelty - 1)/4. One proposal per iteration, as in the others.
- FINAL scores come from a separate panel run after the search on every policy of all six methods: two list-based reviews
  and one review from a differently worded prompt with no prior-work list. The in-loop review is not used in the results.
- Primary outcomes, last 25 iterations, per replicate: panel idea overlap with nearest of LRU/SHiP++/Hawkeye; panel overlap
  with nearest prior work; panel novelty; best IPC. The objective is supported if mosaic_n and replay_n beat mosaic and replay
  on novelty in every replicate. The published MOSAIC claim is supported if mosaic beats replay, topk and got the same way.
- Interface fix found in the smoke test: the simulator requests victims while ways are empty. The contract now says so and the
  three baselines fill empty ways first.

## Second revision, after iteration 0 of the first launch
- Search fitness now uses a replay of the recorded LLC stream (r = 0.87 with ChampSim IPC, n = 32, max error 1.1%). The first
  launch (1-2 iterations per chain, kept in old/) was stopped for speed, not for its results. Best policies are re-run in ChampSim.
- The search objective ("novelty proxy") may be revised as often as needed. Each version gets its own name and is reported.
  The scoring panel is frozen from here on: reviewer.json plus the open-knowledge prompt in panel.js. The final version is confirmed
  on fresh replicates (3, 4, 5) that were not used to choose it.

## Third revision, before any panel score was seen
- Model throughput is about 5 policies per minute over all chains. Order of work: tune the objective on replicates 0-2 at short horizon,
  then run the main comparison. Primary horizon shortened from 50 to 25 iterations for compute reasons (covers the published
  crossing points 7, 11 and 15 and about four crossovers). "Last 25 iterations" becomes "last 10 iterations".
- `mosaic_n` and `replay_n` are pilots and stay at the length they reached. `mosaic_n2`: idea stage, five ideas reviewed before code, best one built.
- mosaic_n2 was relaunched once after 1 generation per chain because of a script error (review file not written); nothing had been scored.
- `mosaic_n3`: idea stage only at the start, at crossovers, and after two steps without gain; the steps between keep the idea and raise IPC.
- FREEZE (23:58 UTC, Dec 25): `mosaic_n3` is the final version, chosen on replicates 0-2 (4 iterations each) from in-loop reviews and IPC.
  Panel scores seen so far: first 65 policies, almost all baselines. Main comparison: replay, topk, got, mosaic on replicates 0-2;
  mosaic_n3 on fresh replicates 3-5; 25 iterations each. All scored by the frozen panel.
- 00:58 UTC, before any panel score beyond iteration 4 was seen: for throughput the panel scores even iterations of all five main-comparison
  chains first (0, 2, ..., 24), odd iterations afterwards if time allows. The figure uses even iterations only unless all odd ones are scored.
