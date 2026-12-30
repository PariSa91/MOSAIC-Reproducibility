# Value prediction on completed gem5 loads

The x86 SE guest runs graph traversal, nearest-neighbor feature comparison, and
byte classification. The guest records the actual contents of selected volatile
loads with their program site identifiers and effective virtual addresses. The
same static ELFs run natively as an independent check on record order and bytes.
The simulator guest run collects timing and functional ground truth. It uses a
2 GHz O3 core, 32 KiB private instruction and data caches, 256 KiB L2 and 2 MiB LLC.

The predictor runs separately on those recorded architectural loads. Its
feedback lags are counted in selected loads. Site+address predictors are eligible
when that address is already known. A marked load feeds a later address
calculation in the guest source. O3 wake-up and misprediction recovery require
a separate timing model. The fixed
32-load lag and the accuracy score were carried over from the previous round.

The two new inputs are the public SNAP Wiki-Vote graph and the official gem5
v24.1.0.3 release notes. The graph is converted into undirected CSR adjacency
with deduplicated edges and a consistent vertex index. The public Wine feature
data were previously evaluated in the native study. Each input now runs through
a static no-libc guest with two new fixed seeds. The earlier LLM-authored hybrid
is frozen in this round, alongside no speculation, address-last and PC-last
controls, plus strict address-last at the hybrid's confidence threshold. The
strict address control uses the ordinary address hash, while the hybrid salts
tags by bank. This experiment reused the frozen candidates from the earlier
LLM search. Model calls for this round were zero.

Last-value prediction follows the temporal-locality mechanism studied in
Lipasti, Wilkerson, and Shen, *Value Locality and Load Value Prediction*,
ASPLOS 1996. The address control uses the static site and effective address as
its key. The frozen hybrid combines that key with PC-based last, stride, and
two-value alternation proposals. Its stride and alternation projections count
older unresolved loads with the same PC. The generator supplied these forms and
the search selected the combination and confidence threshold. Stride, history,
and hybrid prediction were already considered by Sazeides and Smith,
*The Predictability of Data Values*, MICRO 1997.

[ASPLOS 1996 paper](https://doi.org/10.1145/237090.237173) · [MICRO 1997 paper](https://doi.org/10.1109/MICRO.1997.645815)

## Reproduction

1. Use a Linux x86-64 host with GCC, G++, Python 3.12, scikit-learn 1.8.0 and
   matplotlib. Use a gem5 v24 x86 binary with O3 and classic caches enabled. The
   exact revision used for a run can be checked in `records/gem5-version.log`.
2. Run `python3 source/study.py build`. Input downloads and extracted files go in
   `build/inputs`. The script checks input hashes, writes native value streams,
   verifies record counts, and saves ELF and stream hashes.
3. Run `python3 source/study.py simulate /absolute/path/to/gem5.opt --jobs 2`.
   `gem5.fast` is also suitable because the guest records its observations
   directly. The script checks record bytes against native guest output and
   preserves each gem5 run's stdout, stderr, config, counters, and exit status.
4. Run `python3 source/report.py`. The report, CSV and plot report predictor
   replay separately from the gem5 instructions/cycles of the instrumented guest.
5. Use `sha256sum -c SHA256SUMS` to verify the delivered text, logs, tables and
   figures. The dataset and ELF inputs and their value streams are reproducible
   from the source and specified toolchain.

The 24-byte, little-endian wire record is `(uint32 site, uint32 address use,
uint64 effective virtual address, uint64 returned value)`.

## Simulator trace checks

The guest cross-check uses a separate 8,192-load build of the Wiki-Vote guest
with seed 7121. `runs/exec-crosscheck/command.log` gives the exact gem5 options.
`source/exec_records.py` extracts the scalar O3 loads that have a result, an
effective address, and a commit sequence number. `source/check_exec.py` checks
the guest's selected `(address, value)` pairs as an ordered subsequence of that
hardware trace. Cross-check selection and the six main replay inputs are separate.

```sh
gcc -std=gnu17 -O2 -g -static -nostdlib -no-pie -fno-pie \
  -fno-stack-protector -fno-builtin -Wall -Wextra -Werror \
  -DKERNEL=1 -DSEED=7121 -DLOADS=8192 source/guest.c \
  build/wiki-vote-7121.S -o build/exec-crosscheck
python3 source/exec_records.py runs/exec-crosscheck/committed-trace.gz \
  build/exec-crosscheck.committed-values.bin
python3 source/check_exec.py build/exec-crosscheck.instrumented.bin \
  build/exec-crosscheck.committed-values.bin
```

The shared garden diagnostic enables gem5 Exec tracing around the `workbegin`
and `workend` boundaries of the existing shared configuration. Replay uses
completed scalar architectural load results only. Run `source/exec_records.py`
on the shared `committed-trace.gz` to inspect the predictor input, or run
`python3 source/shared_graph_report.py` for extraction and comparison together.
Dependence labels are unavailable in this trace. The shared case is graph, seed
19, 150,000 ROI iterations, with the same L2 stride prefetcher and base shared
cache configuration. `runs/shared-graph-19/input-sha256.txt` identifies the
sibling reference code and guest. `configs/shared-original` retains the exact
source bytes. To rebuild the same binary in an independent staging directory,
copy those four files to `build/shared-source/src/` and run its
`build_workloads.sh` against the gem5 v24.1.0.3 source tree. The resulting binary
matched the captured executable byte-for-byte. `command.log` records the original
run and flags. For another run use the staged `garden_se.py` and guest paths.

When a full Wine fixture hit its 240-second limit, the recovery protocol used
16,384 selected values per run for Wine and release notes, with 4,096 warm-up
values. `records/recovery-plan.md` records the decision. Run the same commands
from `recovery/` to reconstruct its results. `source/combine_reports.py` uses
complete seed pairs and keeps the two window sizes explicit.

The official GHCR fallback simulator is gem5 v24.0.0.0. Source, binary and
runtime layer identifiers are recorded in `records`. Parent-supplied wrapper
`../swarm-branch/gem5-oci` launches the exact Ubuntu Python runtime dependencies.
