# Figure 3. Ablation Study of MOSAIC Search and Eviction Mechanisms

![The five MOSAIC variants and two baselines on the fixed omnetpp stream. Both variants with a lease finish near 30.49%.](03-manuscript-figure.png)

[Figure 3 PDF](03-manuscript-figure.pdf) · [All 42 runs](03-all-trajectories.pdf) · [Download the Figure 3 plotting package](03-v1-hit-rate-trajectory.zip)

Panel (a) shows the mean of the six running maxima for each rule on a logarithmic evaluation axis. Panel (b) shows the six maxima at evaluation 275 and their mean. Every run began with the same policy and 4,742 hits out of 33,662 requests (14.09%). LRU recorded 10,177 hits (30.233%).

## Search rules

The figure compares two search baselines with five variants of the MOSAIC V1 framework. The original `arm` values remain in the CSV files and source so each observation can be traced to its run. Select a figure label to see that rule's six trajectories and the policy choices highlighted for seed 10427.

| Figure label | Recorded `arm` | How the next policy is selected | Mean best LLC hit rate |
|---|---|---|---:|
| [Random Search](curve-v1-random.pdf) | `Random` | Draw a new policy. | 30.279% |
| [Local Search](curve-v1-local.pdf) | `Local` | Edit the best policy seen so far. | 30.326% |
| [MOSAIC-Archive](curve-v1-archive.pdf) | `Archive` | Predict total hits from similar policies without a novelty bonus. | 30.345% |
| [MOSAIC-V1](curve-v1-mosaic.pdf) | `MOSAIC` | Reward predicted total hits and novelty. Favor a dissimilar parent at crossover. | 30.337% |
| [MOSAIC-Split](curve-v1-split.pdf) | `Split` | Combine ranks for predicted total, demand and writeback hits with a novelty bonus. | 30.345% |
| [MOSAIC-Archive-L](curve-v1-archive-lease.pdf) | `Archive+lease` | Let MOSAIC-Archive tune eviction protection. | 30.489% |
| [MOSAIC-Split-L](curve-v1-split-lease.pdf) | `Split+lease` | Let MOSAIC-Split tune eviction protection. | 30.485% |

**Archive and Split describe how candidates are ranked.** MOSAIC-Archive estimates hits using the five most similar previously evaluated policies. MOSAIC-Split weights the ranks of predicted total, demand and writeback hits by 0.60, 0.15 and 0.25. Its novelty weight is 0.08 for edits and 0.45 for crossover. The measured objective for all seven rules is total LLC hits.

**The suffix -L denotes a tunable lease.** The search can select 0, 4, 6, 8, 10, 12 or 14 subsequent fills to the same set. An active lease lowers a line's eviction score by four. Expiration restores the ordinary score. The search selected eight or ten fills in all 12 lease-enabled runs. The lease and the available durations were supplied to the search.

## Workload and interpretation

Each rule used the same six seeds and evaluated 275 policies per seed on a fixed stream from a 512 KiB LRU cache running `471.omnetpp-188B`. The stream includes warmup and contains 21,198 loads, 2,349 requests for ownership and 10,115 writebacks. Every hit counts once. Compared with their respective unprotected variants, MOSAIC-Archive-L and MOSAIC-Split-L improved the mean best total hit rate by 0.144 and 0.140 percentage points. These are replay results. The [summary](03--records--versions--trajectory--summary.csv) reports the separate ChampSim IPC checks in Table 28.

## Comparing all five MOSAIC variants

[Ten pairwise comparisons](03-variant-pairs.csv) · [Six runs per method](03-variant-seeds.csv) · [Means and three ChampSim checks](03-variant-means.csv) · [Calculation script](03-compare-variants.py)

Each peak is the first policy to attain the maximum total hit count in its run. The median counts evaluations until a policy first exceeds LRU's 10,177 hits. The two IPC columns below use the same selected policies in different windows of `omnetpp`. Their reference is LRU in the corresponding window.

| Variant | Mean peak hit rate | Relative gain over LRU | Median evaluations | Runs above LRU by 20 | First IPC vs. LRU | Later IPC vs. LRU |
|---|---:|---:|---:|---:|---:|---:|
| MOSAIC-Archive | 30.345% | +0.372% | 27.5 | 1/6 | −0.076% | +1.021% |
| MOSAIC-V1 | 30.337% | +0.344% | 17.5 | 4/6 | −0.073% | +0.930% |
| MOSAIC-Split | 30.345% | +0.372% | 18 | 3/6 | −0.076% | +1.021% |
| MOSAIC-Archive-L | 30.489% | +0.847% | 16 | 3/6 | +0.216% | +0.878% |
| MOSAIC-Split-L | 30.485% | +0.835% | 13.5 | 5/6 | +0.255% | +0.782% |

Archive and Split selected the same two policies with the same frequencies. Split took 34.55% fewer evaluations to beat LRU by the median. Archive-L averaged 1.17 more hits than Split-L across 33,662 requests. It won three seed pairs, tied one and lost two. The initial policy achieved +1.593% IPC over LRU in the first window, exceeding every search mean.

Adding a lease increased mean peak hit rate by 0.473% for Archive and 0.462% for Split. Both improved in all six paired runs. Demand hit rate rose from 0.546% to 0.787% for Archive (+44.04% relative) and to 0.734% for Split (+34.33%). Compared with each unleased search, the lease raised first-window IPC by 0.292% and 0.331%, respectively, and reduced later IPC by 0.142% and 0.237%.

The pairwise file gives the relative change of A against B as `100 × (mean A / mean B − 1)` before rounding. Wins, ties and losses refer to peak total hits in runs with the same seed. Each hit-rate denominator is fixed across the replay runs, so ratios of mean counts and rates coincide. IPC uses the archived ChampSim means.

**Structural diversity.** For each proposal after initialization, we calculate the minimum Jaccard distance between its feature set and those of eight fixed templates and all earlier proposals in its run. The mean covers 1,644 proposals per method. Base distance omits lease features. Full distance counts the active lease's duration and its interaction with priority. MOSAIC-V1 led the five variants in base distance, 52.69% above Archive and 42.69% above Split. Random Search scored higher still. This calculation measures diversity within the search grammar. The idea ratings in the separate model-directed study answer a different question.

Run the following from the repository root using Python 3.10 or newer. It regenerates the three CSV files from the archived trajectories, feature definitions and simulation summary, with no additional packages or simulator runs.

```sh
python3 artifacts/03-compare-variants.py
```

## Reproduce the plots

From the repository root, run the commands below with Python 3.10 or newer and Matplotlib 3.5 or newer. The second command also requires pandas.

```sh
python3 artifacts/03--records--versions--trajectory--plot.py
python3 artifacts/03-plot-individual.py
```

The [Figure 3 script](03--records--versions--trajectory--plot.py) reads [measurements.csv](03--records--versions--trajectory--measurements.csv), verifies the recorded running maxima and checks the seven final means against [summary.csv](03--records--versions--trajectory--summary.csv). It writes `trajectory.pdf`, `03-manuscript-figure.png` and `all-trajectories.pdf` alongside the script. The [individual plot script](03-plot-individual.py) writes the seven linked `curve-v1-*.pdf` files. The [40 V1 mechanism comparisons](03-v1-mechanism-comparisons.pdf) use the same labels.

To reproduce the main figure offline, extract the [Figure 3 package](03-v1-hit-rate-trajectory.zip) and run `python3 records/versions/trajectory/plot.py` from its README directory. The original release archive retains the historical display names.

## Search implementation and records

| Stage | Original source and settings |
|---|---|
| Initial four rules | [search.py](03--records--versions--trajectory--search.py) · [config.json](03--records--versions--trajectory--config.json) |
| Split scoring and both lease variants | [extension.py](03--records--versions--trajectory--extension.py) · [extension_config.json](03--records--versions--trajectory--extension_config.json) |
| Policy representation and evaluation | [language.py](03--records--versions--trajectory--language.py) · [engine.cc](03--records--versions--trajectory--engine.cc) · [lease.cc](03--records--versions--trajectory--lease.cc) |

These files preserve the original search identifiers. To rerun the search, follow the [repository instructions](../README.md) for the earlier experiments archive and use its original `versions/trajectory/` directory structure and required trace inputs. Rendering the plots from the recorded measurements does not require a trace.
