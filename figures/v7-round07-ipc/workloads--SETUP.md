# ChampSim experimental setup
Single-core, 512 sets × 16 ways × 64 B = 512 KiB LLC, no prefetching. ChampSim revision c411b88755a341f4795993c194b76071e4fbdc55; C++17 g++ 14.2.0; Python 3.12.16. Full instructions/cycles, not replay hits. All trace bytes are excluded from this release. Use the public trace sources and regenerators in code/source-and-build.zip.

| Panel | Workloads | Offset within listed source trace | Warm-up / measured instructions |
|---|---|---|---|
| Training | 429.mcf-22B; Athena facesim drop1500M, Components drop15750M | mcf 18M; Athena 120M | 200k / 2.2M |
| W2 development | 470.lbm-1274B, 433.milc-127B | 18M | 200k / 2.2M |
| Athena development | ligra_CF drop154750M, ligra_PageRankDelta drop56500M | 10M | 100k / 1.1M |
| Additional local phases | BFS drop500M, PageRankDelta drop1250M, facesim drop750M | 140M | 200k / 2.2M |
| Additional local canneal | canneal drop5000M length15M | 10M | 200k / 2.2M |
| CPU2017 | 605.mcf_s-1554B, 623.xalancbmk_s-700B, 627.cam4_s-573B | 140M | 200k / 2.2M |

CRC2: https://zenodo.org/records/10959705 ; Athena: https://zenodo.org/records/17850673. Window manifests include exact source names and hashes, and input-sha256.txt / additional-inputs.sha256 record exact slices. Selection frozen on three training inputs: seeds 8021–8023, three matched deterministic controllers plus random, 20 proposals + 1 common initial observation, 30 candidate configurations. Selected policy identical across MOSAIC, performance-only and nearest controls (three seeds). See the protocol and limitations in code/PLAN.md, code/ADDITIONAL-PLAN.md and results/RESULTS.md.
