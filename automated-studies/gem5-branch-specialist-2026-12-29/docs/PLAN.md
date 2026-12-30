# MOSAIC branch specialist

The LLM proposes branch direction predictors and measures them on the pinned single-core ChampSim build. The independent component test freezes the previously tuned L2 prefetcher and V1-with-probation replacement. The stock control reuses the simulator's original bimodal policy, including byte-address modulo indexing and zero initialization. The source preserves the existing `O3_CPU` interface and exposes runtime choices through `BRANCH_MODE`.

First wave: stock bimodal, stock-equivalent gshare and 24-outcome perceptron, a conventional global/local tournament, and four tagged-history proposals. The tagged variants vary global history, folded path information, a recurring loop exit override, and a shorter local-backed history design. The tagged designs are inspired by TAGE, with substantial simplifications. They are not hardware-equivalent reproductions of a modern TAGE-SC-L implementation.

Tune on the same five trace windows used by the joint search: omnetpp, mcf, soplex, Ligra CF, and raytrace. Use 400,000 warmup instructions, 1,550,000 instructions in each timing region, and IPC relative to the frozen stock run to rank candidates. Measure direction MPKI from exact simulator event counters. Use deterministic trace direction replay as an additional search screen, not for IPC. Shortlisted new variants run in full ChampSim before selection. Run the selected design and baselines on distinct transfer traces. Exact trace and binary hashes are in the manifests.

The checked-in simulator exposes only the branch PC and the trace's taken bit to the predictor. It calls the training hook immediately after prediction in program order. There is no speculative delayed history, BTB/indirect-target optimization, synthesis, predictor access latency, or wrong-path execution in this test. Storage estimates are logical state budgets, not circuit cost. Results cover these trace windows rather than all behavior of the named applications.

References

- André Seznec and Pierre Michaud, [A case for partially tagged geometric history length branch prediction](https://jilp.org/vol8/v8paper1.pdf), JILP, 2006.
- Daniel A. Jiménez and Calvin Lin, [Dynamic Branch Prediction with Perceptrons](https://www.cs.utexas.edu/~lin/papers/hpca01.pdf), HPCA, 2001.
- Daniel A. Jiménez, [Multiperspective Perceptron Predictor with TAGE](https://jilp.org/cbp2016/paper/DanielJimenez2.pdf), CBP 2016. The published hybrid combines a hashed perceptron and TAGE with a statistical override. The experimental segmented chooser compares outcomes only where its supplied predictors disagree and indexes the arbitration by recent outcome context. Combining a perceptron with tagged history is established prior art.
