# Independent mechanism review before performance

LeCaR and CACHEUS use competing eviction experts and post-eviction feedback.
SHiP distinguishes cache lines by learned demand re-reference likelihood.
Round 21's runner-up is derived from a supplied incumbent scoring function.
The cold challenger filters by a supplied demand-hit bit already maintained
by the policy. The closest mechanism is Round 20's paired-choice credit rule
with an internal challenger instead of an external recency expert. Search
chooses configurations across these supplied rules. This study does not
establish that a new replacement family was invented. Compare passive and
fixed-probe controls to separate comparison availability, exploration cost
and incremental learning. Exact events are observed outcomes, not
counterfactual cache trajectories.

- https://www.usenix.org/conference/hotstorage18/presentation/vietri
- https://www.usenix.org/conference/fast21/presentation/rodriguez
- https://jaleels.org/ajaleel/publications/micro2011-SHiP.pdf
