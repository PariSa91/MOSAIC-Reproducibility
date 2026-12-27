# Figure 6: V3/V4 reviewer overlap and non-SPEC risk

![Figure 6 as shown in the manuscript](06-manuscript-figure.png)

Figure 6: Idea overlap and out-of-suite transfer for MOSAIC V3 and its V4 hybrid. (a) Mean reviewer-assessed overlap with the nearest published mechanism over the complete search records (Table 4 gives the replay coverage). (b) Fraction of complete proposals losing more than 5 percentage points of total LLC hit rate relative to LRU on at least one of 43 non-SPEC trace windows. Guarded and unguarded results are shown separately; the baseline searches use their original unguarded rules. Replay counts and denominators are provided in Table 4. These are replay hit-rate results, not IPC.

## Versions
V3, V4

## Workloads
Search: soplex alone or soplex + omnetpp. Evaluation: 43 trace windows listed in workloads.csv.

## Configuration, measurement and selection
CRC-2 single core, 2 MiB LLC, no prefetching, 20M warmup, up to 80M measured instructions. Three chains × 25 proposals; exclude <32768 LRU misses or <20M measured instructions (8 of 51). Overlap assessed independently; tail risk from LLC replay counts.

## Reproduction

From extracted repro directory run HS=ns python held/allprop.py t1 and HS=ns python held/allprop.py t2; compare their generated JSONs with the archive. Run python reproduce.py in this folder to render the verified overlap and loss proportions.

[Repository reproduction instructions](../README.md).

## Available measurement records and source

The files below are unchanged copies of the available records. The original relative paths are listed to support restoring the original source tree before running scripts.

| Original relative path | View file on GitHub |
|---|---|
| `data.csv` | [data.csv](06--data.csv) |
| `figure.pdf` | [figure.pdf](06--figure.pdf) |
| `overlap.csv` | [overlap.csv](06--overlap.csv) |
| `records/repro/held/allprop.py` | [allprop.py](06--records--repro--held--allprop.py) |
| `records/repro/held/load.py` | [load.py](06--records--repro--held--load.py) |
| `records/repro/out2/allprop_t1_ns.json` | [allprop_t1_ns.json](06--records--repro--out2--allprop_t1_ns.json) |
| `records/repro/out2/allprop_t2_ns.json` | [allprop_t2_ns.json](06--records--repro--out2--allprop_t2_ns.json) |
| `records/repro/out2/fig_t1_ns.json` | [fig_t1_ns.json](06--records--repro--out2--fig_t1_ns.json) |
| `records/repro/out2/fig_t2_ns.json` | [fig_t2_ns.json](06--records--repro--out2--fig_t2_ns.json) |
| `reproduce.py` | [reproduce.py](06--reproduce.py) |
| `workloads.csv` | [workloads.csv](06--workloads.csv) |

