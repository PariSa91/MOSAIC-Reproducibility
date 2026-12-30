# Pre-performance mechanism review

The nearest prior work remains LeCaR and CACHEUS, which adapt cache replacement
using retrospective eviction regret, and Round 19's paired first-demand label.
This round changes the observation horizon across a hierarchy event. A
writeback preserves evidence that the evicted address is worth watching,
without itself giving positive or negative credit. A demand hit to that
address can now settle the original comparison. This is a supplied
measurement-and-credit modification to the inherited chooser and does not
establish a substantially distinct replacement family. Search chooses credit
aggregation and lifetime. Compare matched probe, victim-only and original-censor
controls to separate observation yield, learning and initial decisions.

- https://www.usenix.org/conference/hotstorage18/presentation/vietri
- https://www.usenix.org/conference/fast21/presentation/rodriguez
