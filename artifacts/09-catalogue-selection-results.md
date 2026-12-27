# Figure 9: Seven/three catalogue selection

![Figure 9 as shown in the manuscript](09-manuscript-figure.png)

Figure 9: Seven/three catalogue selection. Filled marks are mean selection-set IPC gains over LRU and open marks are mean evaluation-set gains; vertical ticks give the three individual evaluation-set gains. Every controller uses the same three splits.

## Versions
V1

## Workloads
omnetpp, soplex, bzip2, gobmk, hmmer, lbm, mcf, milc, namd, zeusmp; test groups {bzip2, mcf, zeusmp}, {gobmk, lbm, milc}, {hmmer, namd, soplex}.

## Configuration, measurement and selection
Single core, 512 KiB 16-way LLC, no prefetching; 100k warmup / 850k measured instructions. All 19 distinct fixed nominees and three references on ten programs (220 simulations); matched LRU, SHiP++, Hawkeye and controller arms. Select highest geometric-mean IPC on complementary seven workloads among three nominated programs per controller, ties lower seed; retrospective catalogue choice.

## Reproduction

Use replacement-r05/folds.csv and original analyze.py; compute frozen selection and evaluation means.

[Repository reproduction instructions](../README.md).

## Available measurement records and source

The files below are unchanged copies of the available records. The original relative paths are listed to support restoring the original source tree before running scripts.

| Original relative path | View file on GitHub |
|---|---|
| `records/replacement-r05/analyze.py` | [analyze.py](09--records--replacement-r05--analyze.py) |
| `records/replacement-r05/folds.csv` | [folds.csv](09--records--replacement-r05--folds.csv) |
| `records/replacement-r05/folds.pdf` | [folds.pdf](09--records--replacement-r05--folds.pdf) |

