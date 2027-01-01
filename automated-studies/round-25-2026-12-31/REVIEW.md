# Mechanism review

Review scope is the mechanism and its assumptions. No IPC, controller bonus, or proposal rank enters this assessment. This is an author-side reading of the implementation and prior art, with no blinded human or independent model review.

| Reference | Shared mechanism | Distinction in this implementation |
|---|---|---|
| Qureshi et al., A Case for MLP-Aware Cache Replacement, ISCA 2006 | Weight replacement evidence by how costly an LLC miss is expected to be | The experiment credits matched ROB-head load cycles, even with concurrent LLC misses. The weight affects an eviction comparison vote instead of directly changing a line's cost-and-recency rank. A distinct outcome needs the ablations. |
| Deshmukh and Patt, Criticality Driven Fetch, MICRO 2021 | Combine LLC-miss information with the processor's view of instruction criticality | The prior work uses criticality for instruction fetch. This experiment checks a pending load's actual queue membership and transfers cycles to a replacement comparison. Neither the use of criticality nor the processor/cache association should be treated as new alone. |
| SHiP and Hawkeye | Feedback derived from cache behavior and query context | SHiP uses signature-correlated re-reference. Hawkeye learns cache friendliness from an approximation to Belady's policy. This work weights paired evidence by the retiring instruction's observed dependence. |
| LeCaR | Adapt a replacement choice from re-reference after eviction | The inherited comparison ticket pairs the evicted and retained lines. The change is the measured weight of eligible demand-miss outcomes, not the paired comparison or adaptation. |

The new attribution signal, thresholds, strict-operand rule and all mechanism families were supplied. Controller search selects among supplied combinations. No claim of newly invented policy mechanism or independent novelty judgment follows from this round. A hit label still has unit weight, direct head blocking omits dependency chains, and matching a pending request measures an observed coincidence, not the cycles a counterfactual cache hit would recover.

Sources
- https://users.ece.cmu.edu/~omutlu/pub/qureshi_isca06.pdf
- https://hps.ece.utexas.edu/pub/DeshmukhPatt_CriticalityDrivenFetch.pdf
- See REFERENCES.md for the historical reference bank.
