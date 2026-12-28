# Strategy families for generated prefetchers (written before any proposal was read)

Assign ONE primary family: the mechanism that decides WHICH lines are prefetched. Read the code, ignore names and comments.
- `next-line/stream`: sequential or direction-detected streams; fixed or adaptive distance.
- `PC stride`: per-PC last address and stride with confidence (IP-stride, IPCP constant stride).
- `delta correlation`: history of deltas (per PC, per page or global) predicts the next delta(s) (GHB DC, VLDP, SPP signatures).
- `offset scoring`: candidate offsets scored against recent accesses or requests; best offset(s) used (BOP, MLOP, Sandbox, Berti).
- `spatial footprint`: region bit patterns recorded and replayed (SMS, Bingo, DSPatch, AMPM maps).
- `temporal/address correlation`: successor of an address or miss replayed (Markov, STMS, ISB, Domino, Triage).
- `learned selector`: an explicit learner (perceptron, bandit, RL, weighted vote) picks the action from features (PPF, Pythia).
- `hybrid/classifier`: several of the above run side by side with a per-PC or global chooser (IPCP).
- `feedback control only`: the candidate lines come from a trivial rule; the contribution is throttling by accuracy, lateness, pollution or fill latency (FDP).
- `other:<three words>`: none of the above.
Also record: `timing_aware` (true if fill latency, lateness or arrival time changes what is prefetched), `uses_fill` (true if
pf_fill changes later decisions), `level_choice` (true if it chooses between L1D and L2 fills).
