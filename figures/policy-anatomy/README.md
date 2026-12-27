> **Availability.** This directory currently contains the index only. The files described below are in the separate analysis package and have not been uploaded here. The original scatterplot uses a horizontal display offset of up to 0.035 novelty units (seed 1). Demand gains are unchanged.

# Anatomy of the generated replacement policies

The standalone section uses the original experiment labels. The demand-aware chains labeled MOSAIC V5 in the plots correspond to V8 in the manuscript (chains 6–8). Hybrid corresponds to V4. The manuscript uses V5 for a separate opponent-feedback experiment.

## Section and measurements

- Compile main.tex twice with pdfLaTeX to build the original section with the three vector plots, four TikZ diagrams and policy pseudocode. The integrated manuscript adapts numbering, layout and nomenclature.
- cs_soplex.csv contains seven full-simulator results for the extreme proposals. ipc_vs_lru_pct is a relative IPC change. Replay gains in the plots are differences in demand hit rate in percentage points.
- search-records.zip contains the original search logs for chains 6–8 on t1 for topk, replay, got, v3_n3 and v4_h, with controller, harness and reviewer files. The 375 scheduled steps have indices 0–24. Keep the 13 additional tuning rows separate. The frozen review instructions include a fifth score level.
- figs.py and lineage.py read all.json and write into sec/. tax.py uses the original workspace path and updates study/all.json in place. Use a working copy. The standalone source export omits that combined file, the demand-aware chains and the raw ablation logs. The supplied plots preserve the original values. The search archive alone cannot regenerate the complete 447-proposal analysis.
