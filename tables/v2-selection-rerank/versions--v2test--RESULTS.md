# Selecting policies from MOSAIC V2

These evaluations change only the last selection step on the same three recorded searches. The 75 proposals, their parents and their estimated IPC are fixed. The four new selection rules were specified in PLAN.md after inspecting the training records and before evaluating this set of short ChampSim windows. The earlier study was already known. The separate follow-up inside exact/ reranks on measured training IPC.

## What changed

The balanced selector first requires estimated IPC at least as high as replay LRU. It adds the existing in-loop novelty term to predicted IPC gain in percentage points and subtracts half the loss in total hit-rate points, if any. It does not clip the IPC gain at 3%. The stability selector adds a penalty for weaker parent performance. Both chose the same three policies. They are one observed set of policies, so agreement is not an independent replication.

| Selection or comparator | Panel novelty, 1–5 | Nearest overlap | Training IPC vs LRU | Transfer IPC vs LRU |
|---|---:|---:|---:|---:|
| Replay | 2.000 | 0.876 | +0.762% | +2.740% |
| Top-k | 2.000 | 0.844 | +1.345% | +3.011% |
| Graph search | 1.722 | 0.781 | +1.468% | +4.089% |
| Original objective | 2.000 | 0.722 | +1.286% | +3.392% |
| V2 highest estimated IPC | 2.278 | 0.378 | +1.107% | +2.738% |
| V2 highest original fitness | 2.444 | 0.422 | +1.026% | +2.193% |
| V2 novelty within 1 point of best estimate | 2.500 | 0.417 | +1.012% | +2.258% |
| V2 balanced | 2.556 | 0.417 | +1.125% | +2.508% |
| V2 stability | 2.556 | 0.417 | +1.125% | +2.508% |
| V2 distance | 2.467 | 0.361 | +0.115% | −0.083% |

The two IPC columns above are measured in the simulator. Selection used training estimates only. The three V2 searches are runs 3–5. Comparator searches use runs 0–2. Final panel novelty and overlap refer to the selected policies, using the stored three-prompt review of each policy's code. The model also helped generate the policies. These ratings do not establish publication-level originality.

The balanced selector improves on the original V2 fitness selection by 0.315 percentage points in mean transfer IPC. It trails selection on predicted IPC by 0.230 points. Its transfer gain comes largely from lbm. Its three run-level gains were +4.256%, +3.534% and −0.265%. The overall mean and strong novelty rating do not establish that novelty causes generalization. Graph search had the highest transfer IPC in these windows.

## Evidence

- training.csv lists the 75 proposals, estimated training IPC, input scores, eligibility and selections. choices.csv maps every selected slot to its source hash. Two or more rules may use a single identical policy.
- logs contains all 125 policy-workload logs and final compiler logs. counters.csv has one row per distinct simulation. outcomes.csv expands them to 165 selected slots across five workloads. by_run.csv and methods.csv aggregate the 33 slots. The 25 unique policies include three reference policies. No simulation failed.
- Every policy used a fresh process. All gains are computed as 100 times the ratio of IPC to the matched workload's reference IPC minus 100. IPC is the instruction counter divided by the cycle counter. Transfer is the arithmetic mean across mcf, soplex, lbm and milc, with equal weight per run. omnetpp is kept separate. SHiP++ and the Hawkeye port average +0.604% and +0.896% relative to supplied LRU on the four transfer workloads.
- archive includes the training logs, selected comparator sources, V2 sources, saved panel records and the earlier study protocol. The earlier protocol describes different intended windows. The current measurements use PLAN.md and the individual simulator logs. Selection uses the saved searches. The same model generated policies and reviewed their novelty.
- The simulator uses one core, 2,048 sets, 16 ways, 64-byte lines, no prefetcher, bimodal branches and 400,000 warm-up plus 1,550,000 measured instructions per application. The adapter calls the CRC-2 interface on every LLC access including writebacks. The reference LRU is the supplied CRC-2 implementation which updates on writeback hits. Generic upstream LRU skips them. The adapter passes ChampSim's full block tag as stored, consistent with the replay harness. Some generated policies shift a tag as if it excluded the set bits, which can affect their behavior. The protocol keeps each policy's logic unchanged. The controller incurs no extra hardware latency in this simulator.
- The initial adapter build met duplicate symbols from the simulator's CRC-2 stubs. The final adapter isolates symbols and all 25 policy sources compile unchanged. The initial diagnostics are retained in logs_build_first. A clean rebuild produced identical counters and textual output except elapsed time for supplied LRU and V2 run 3's fitness selection on every workload. See rebuild_audit/matches.csv. These ten repeats are validation only.

## Reproduction

Run commands from this directory on Linux. The local checks require Python 3.9 or newer and use the standard library. Rebuilding also needs GNU Make, a C++17 compiler, bash, unzip, gzip and checksum tools. The recorded build used GCC 14.2.0 on x86-64. Random draws in individual policies and page allocation can depend on platform and C library.

1. Run `sha256sum -c frozen.sha256` to verify the selection inputs, then `python3 report.py` to recompute the tables from the logs. To repeat the selection from archived proposals in a working copy, run `python3 choose.py archive` and check the hashes again.
2. In a fresh copy run `bash rebuild.sh`. The script creates rerun/ and verifies the policy selections before building. It uses the pinned upstream ChampSim source archive at revision c411b88755a341f4795993c194b76071e4fbdc55 and corrects the upstream fastset word count to ceil(n/64). The upstream archive includes its own license. The primary run linked the previously built objects for this revision. The program rebuilds those objects from source.
3. The default path retrieves 8 MiB prefixes of the five Zenodo files listed in original_inputs.json. The script checks the raw SHA-256 digests of the first two million records. To run without network, set PILOT_PATH to an absolute path with the input files listed in trace_info.json. Keep the phase names identical because ChampSim seeds page allocation from the filename. Large trace inputs and compiled binaries are excluded.
4. The traces are from Dimitrios Chasapis, SPEC CPU 2006 ChampSim Traces, Zenodo v1, DOI 10.5281/zenodo.10959705, CC BY 4.0. Only initial windows of these traces are covered. Other cache sizes or longer windows could give different results.
