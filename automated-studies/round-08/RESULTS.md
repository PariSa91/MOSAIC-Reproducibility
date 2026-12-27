# MOSAIC Search Round 08 — 2026-12-27

## Outcome
Full ChampSim timing only. Original R7 archive and recursively stored continuation kit verified. New randomly sampled dirty-parent vs best-score clean eviction replaces rare paired demand feedback with two measured proxy channels. Probe decisions are deterministic for a fixed seed and committed-offer index; queue cost is the mean pre-replacement occupancy across the next 16 global full fills, demand cost is the first observed demand return to the evicted line within that horizon. Not an isolated counterfactual latency measurement. No local LLM was used. The independent-of-performance mechanism assessment is grade 2/3 (engineered recombination of dirty-aware eviction, bandwidth-aware replacement and online policy learning), not established priority or strong independent originality.

All 441 full-simulator attempts preserved (main 423, pilot 18); statuses: {'complete': 441}. Main logs, source/input hashes, exact instruction/cycle values, hit count arithmetic and trial accounting verified. 3/3 typed/native LRU exact parity rows. Two UBSan synthetic unit tests: finite trial, action counts, signal update, late demand expiry and censoring. Raw logs preserve all outcomes; unit tests validate semantics only.

## Frozen search
22 candidate configurations; 3 seeds, 4 equally budgeted controllers, 18 subsequent proposals/chain plus a common step 0. Search observes shared precomputed training measurements only as proposals are made; seed count is not independent physical simulator replicates for deterministic policies. Runtime training seed 900013; paired test seeds 900021–900023. Training: mcf, facesim, Components. Three fresh-to-continuation trace windows plus six reused development windows (all named in PLAN.md), 2.2M measured instructions following 200k warmup, equal weighting. cactu and gcc new to archived local trials, xalancbmk different reference phase of a previously observed app; not a completely untouched suite. Prior R7 and R5, LRU, SHiP++, Hawkeye reference ports executed with identical configuration.

| Search seed | MOSAIC | Performance-only | Nearest | Random | MOSAIC training score |
|---:|---|---|---|---|---:|
| 9031 | 11021123_30 | 11021123_30 | 11021123_30 | 11021123_30 | 1.01640699 |
| 9032 | 11021123_30 | 11021123_30 | 11021123_30 | 11021123_90 | 1.01640699 |
| 9033 | 11021123_30 | 11021123_30 | 11021123_30 | 11021123_90 | 1.01640699 |

## Equal-weight IPC geomean changes on matched app/seed choices
| Panel | Arm | Complete | vs LRU | vs SHiP++ | vs Hawkeye | vs R7 | vs matched Control | vs Fixed | vs Probe |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| development | Combined | 18/18 | +4.428% | +2.223% | +1.681% | +0.127% | +0.004% | +0.004% | +0.001% |
| development | Control | 18/18 | +4.423% | +2.219% | +1.676% | +0.122% | +0.000% | +0.000% | -0.004% |
| development | Demand | 18/18 | +4.428% | +2.224% | +1.681% | +0.127% | +0.005% | +0.005% | +0.001% |
| development | Fixed | 18/18 | +4.423% | +2.219% | +1.676% | +0.122% | +0.000% | +0.000% | -0.004% |
| development | MOSAIC | 18/18 | +4.423% | +2.219% | +1.676% | +0.122% | +0.000% | +0.000% | -0.004% |
| development | MatchedLRU | 18/18 | +0.076% | -2.037% | -2.557% | -4.046% | -4.163% | -4.163% | -4.167% |
| development | Nearest | 18/18 | +4.423% | +2.219% | +1.676% | +0.122% | +0.000% | +0.000% | -0.004% |
| development | NoGate | 18/18 | +4.125% | +1.927% | +1.386% | -0.163% | -0.285% | -0.285% | -0.289% |
| development | Probe | 18/18 | +4.427% | +2.223% | +1.680% | +0.126% | +0.004% | +0.004% | +0.000% |
| development | Queue | 18/18 | +4.427% | +2.222% | +1.680% | +0.126% | +0.003% | +0.003% | -0.001% |
| development | Random | 18/18 | +4.353% | +2.149% | +1.608% | +0.055% | -0.068% | -0.068% | -0.072% |
| fresh | Combined | 9/9 | +1.534% | +0.385% | +0.895% | -0.013% | +0.017% | +0.017% | -0.027% |
| fresh | Control | 9/9 | +1.516% | +0.368% | +0.878% | -0.031% | +0.000% | +0.000% | -0.044% |
| fresh | Demand | 9/9 | +1.547% | +0.398% | +0.909% | -0.000% | +0.031% | +0.031% | -0.014% |
| fresh | Fixed | 9/9 | +1.516% | +0.368% | +0.878% | -0.031% | +0.000% | +0.000% | -0.044% |
| fresh | MOSAIC | 9/9 | +1.516% | +0.368% | +0.878% | -0.031% | +0.000% | +0.000% | -0.044% |
| fresh | MatchedLRU | 9/9 | -0.041% | -1.173% | -0.670% | -1.565% | -1.535% | -1.535% | -1.578% |
| fresh | Nearest | 9/9 | +1.516% | +0.368% | +0.878% | -0.031% | +0.000% | +0.000% | -0.044% |
| fresh | NoGate | 9/9 | +1.625% | +0.475% | +0.986% | +0.077% | +0.107% | +0.107% | +0.063% |
| fresh | Probe | 9/9 | +1.561% | +0.412% | +0.923% | +0.013% | +0.044% | +0.044% | +0.000% |
| fresh | Queue | 9/9 | +1.527% | +0.378% | +0.888% | -0.020% | +0.010% | +0.010% | -0.034% |
| fresh | Random | 9/9 | +1.558% | +0.409% | +0.920% | +0.011% | +0.041% | +0.041% | -0.003% |

### Selected MOSAIC per workload
Hit rates are mean across seeded choices; no unsupported extrapolation. Full demand = LOAD+RFO. All arm measurements, full per-workload hit-rate/IPC/writeback and DRAM counters in by-workload.csv and paired.csv.
| Panel | Workload | IPC | vs LRU | vs R7 | Demand hit rate | Total hit rate |
|---|---|---:|---:|---:|---:|---:|
| development | cam4_s | 0.919615 | +0.000% | +0.000% | 1.004% | 7.181% |
| development | canneal | 0.166336 | +0.585% | -0.016% | 1.472% | 17.035% |
| development | lbm | 0.609112 | +3.454% | +0.434% | 0.040% | 14.537% |
| development | mcf_s | 0.173066 | +18.293% | +0.225% | 13.519% | 13.683% |
| development | milc | 0.463059 | +3.064% | +0.130% | 0.000% | 16.909% |
| development | xalancbmk_s | 0.279014 | +2.197% | -0.037% | 86.331% | 86.627% |
| fresh | cactu_s3477 | 0.882408 | +4.568% | -0.073% | 49.985% | 51.154% |
| fresh | gcc_s734 | 0.320492 | +0.009% | +0.000% | 0.274% | 0.536% |
| fresh | xalancbmk_s592 | 0.385680 | +0.039% | -0.018% | 89.214% | 90.092% |

## Credit assignment and follow-up (development only)
The fixed-price 3000 R5 parent was nominated by all three MOSAIC runs and all three performance-only controls. No adaptive intervention mechanism was selected. Initial training returns: 0 across adaptive/probe R5 candidates. Queue pressure estimators did update in active workloads. Follow-up plan was written after training but before held-out results were analyzed: separate 16-global-fill queue horizon and 8/32 same-set-fill demand ghosts, preserving two channels. Only development workloads tested.
| Horizon | Method | Opens | Returns | Expires | Censor | Overwrite | Live | Geomean vs fixed | Geomean vs same probe |
|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 8 | probe | 5107 | 5 | 2711 | 1053 | 1058 | 280 | -0.113% | +0.000% |
| 8 | demand | 4960 | 1 | 2605 | 1069 | 1013 | 272 | -0.110% | +0.003% |
| 8 | combined | 5082 | 1 | 2703 | 1060 | 1035 | 283 | -0.088% | +0.025% |
| 32 | probe | 5107 | 5 | 809 | 1566 | 2165 | 562 | -0.113% | +0.000% |
| 32 | demand | 4941 | 3 | 769 | 1559 | 2078 | 532 | -0.070% | +0.043% |
| 32 | combined | 5000 | 5 | 794 | 1584 | 2093 | 524 | -0.069% | +0.044% |

The extra horizon recovers some demand observations, but in this pilot they are still very rare and many observations censor or overwrite. Reopening opportunities are correlated with replacement activity. Longer per-set tracking alone did not establish a substantial improvement over fixed-price policy. No results used to reselect frozen candidates.

## Figure 2 hypothesis (mechanism descriptor, not original code cosine)
| Method | Mean cosine | <.55 | >=.78 | Missing |
|---|---:|---:|---:|---:|
| Control | 0.68108 | 0/54 | 4/54 | 0 |
| MOSAIC | 0.68108 | 0/54 | 4/54 | 0 |
| Nearest | 0.68305 | 0/54 | 6/54 | 0 |
| Random | 0.68339 | 0/54 | 6/54 | 0 |

All individual trajectories and outcomes retained without smoothing, fitting or filtering. Thresholds are descriptive; this categorical similarity is not the earlier original source-code metric and not independent human novelty assessment.

## Overhead
One global ticket: conservative 42-bit address tag, 5-bit countdown, 3-bit context, 1-bit action, 10-bit queue sum, return bit (62 bits). 16 context/action estimates each need 8-bit queue and demand EWMAs and a valid bit (272 bits), plus 64-bit seed and 64-bit committed offer sequence; approximately 58 bytes theoretical incremental state, excluding diagnostics, inherited metadata, interface and wiring. Hardware costs not synthesized; actual host object size in counters. EWMA update uses shifts/adds, one best-clean comparison scan through 16 ways, one sampled intervention per 16 eligible committed offers when no previous ticket remains. Longer diagnostic adds one ghost/set (~42+6+3+1=52 bits ×512 = 3.25 KiB) and separate demand-valid bits. Actual simulation uses full 64-bit tags, ordinary integers, and diagnostic state. Queue occupancy is sampled per fill, not cycle-integrated, and no actual latency/power measurements.

## Next test
Prioritize demand-event-rich traces chosen on independent baseline data and an alternative source of demand credit, e.g. signature-conditioned hit lifetimes of retained lines and independent measurement of queue drain stalls in the simulator. Test matched control with identical queue/demand feedback and fixed static price. Include new windows independent of previously used data. Evaluate whether randomized probes add value beyond the parent; current signal and selection do not establish a novelty milestone.

## Artifact
Predecessor archived unmodified, all current decisions, seeds, configs, traces source checksums, raw and parsed logs, unsuccessful/preflight errors, analysis code, plots, and both frozen protocols included. No paper/repository update unless distinct verified positive result survives the matched tests.

## Final decision and interpretation
**Milestone not met; continue experimentation.** Fresh selected configuration: +1.516% vs LRU, +0.368% vs SHiP++, +0.878% vs Hawkeye, -0.031% vs Round07, 0.000% vs performance-only. CactuBSSN contributes +4.568% vs LRU but is -0.073% vs Round07; gcc and the new xalancbmk phase show nearly zero uplift. Probe-only has +0.044% vs fixed, combined -0.027% vs probe, demand-only -0.014% vs probe on the fresh panel. These outcomes do not establish an improvement from learning or novelty guidance; selected gains are inherited. 
For R5 scale-3000 randomized variants (observations include warmup), fresh workloads provide 43 demand returns among 1,633 completed trials across arms and seeds, reused development workloads 5 among 114,515. The contrast is informative about signal density, not independent events or proof of a specific benefit. For the exploratory pilot the longer-window probe-only path has six of six exact IPC parity comparisons against short probe-only. Pilot accounting 18/18 matches; 20 returns among 30,197 opened ghosts across mixed arms/horizons, with zero returns on the corresponding short probe windows. Learning does not improve aggregate development IPC over fixed-price. 
No distinct validated positive search/mechanism result warrants a manuscript or public repository addition this round. No changes to Overleaf, GitHub, email or arXiv. Plots retain all arms including controls, overlap, losses and missing values (none in completed searches). The figure style was adjusted after analysis to include baseline bars and label the similarity metric; no data or analysis plan changed.
