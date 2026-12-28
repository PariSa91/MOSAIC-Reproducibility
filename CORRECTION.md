# Correction notice — December 28, 2026

**MOSAIC: Memory-Organized Search with Anti-Imitation Crossover for Training-Free Microarchitecture Optimization**

[arXiv:2611.31733](https://arxiv.org/abs/2611.31733) · [Version 1](https://arxiv.org/abs/2611.31733v1)

The following correction appears in the revised manuscript submitted as a replacement for arXiv:2611.31733 on December 28, 2026. Figure numbers in this notice refer to the original arXiv version (v1), not the revised manuscript's figure numbering.

> Plotting errors introduced numerical values not obtained from experimental measurements in Figure 2 and panels (a) and (c) of Figure 20 and added random scatter in Figures 17 and 18. These figure numbers refer to v1. As of December 28, 2026, a search of publicly indexed scholarly literature identified no research papers citing v1. We immediately identified the discrepancy when we compared the plots with the experimental records. We replaced Figure 2 with measured results from a follow-up evaluation and replaced Figures 17 and 18 and the affected panels of Figure 20 with plots from the actual experimental reports. We withdrew the exact numerical comparisons for V0 that we could not verify from the available records. The main relative trends remain supported by multiple repeated experiments under the stated protocols. Where the experimental reports corroborate the original qualitative trends, the replacement plots retain those trends with less smooth trajectories. The corrected evaluations continue to support several central findings. MOSAIC-Split-L surpassed LRU's replay hit rate within 10–20 evaluations in four of six runs, and MOSAIC V2 reduced model-assessed overlap with published mechanisms by up to 54.61% and improved mean total LLC hit rate on four held-out workloads by up to 13.69% over competing search methods. With adaptive eviction feedback, the relative total hit-rate gain reached 34.27% over unmodified AlphaEvolve-style search. Controls with identical feedback attained comparable hit rates. Without feedback, MOSAIC V2's demand hit rate and IPC were lower than those of the three controls. All newly reported experimental results are accompanied by the corresponding executable source code, experimental configurations, and available measurement data to enable reproduction. The experimental evaluations follow the protocols described below.

## Reproducibility

- [Figure and artifact index](FIGURE-INDEX.md)
- [Automated study register](automated-studies/README.md)
- [Repository instructions and archive downloads](README.md)

The affected original plots and withdrawn numerical comparisons should not be used as evidence. Historical source and measurement records are preserved; figure-specific evidence notes identify the available records and limitations.
