# Reproduction

Place this directory next to the source folders retained by the joint experiment: layered-prefetch, joint-prefetch, and variant-followup. Build the unmodified layered simulator following its manifest and then run:

    bash build.sh
    python3 trial.py train-r1 --mode off pc multi strict
    python3 trial.py train-r2 --mode safe4 adapt cal calwide
    python3 freeze_selection.py
    python3 trial.py heldout --mode off adapt strict --trace lbm-W2 milc-W2 ligra-CF fluidanimate gemsfdtd streamcluster
    python3 trial.py prefetch-ablation --mode off adapt --trace mcf ligra-CF --traffic off
    python3 verify.py
    python3 summarize.py

Run in a clean copy if the recorded CSVs and logs are already present. The freeze script intentionally refuses to overwrite the committed selection. The trace staging paths and requested instruction counts are inherited from joint-prefetch/config.json, and that study retains the raw source and compressed hashes. All log names in the CSVs carry the binary's variant and full ROI input in their header. Preserve the trace basenames.

For joint integration, pass the simulator source tree to patch_hermes.py after the existing baseline patches. The script installs src/hermes.cc and inc/hermes.h. Build them with the same simulator object list. Use HERMES_MODE=off for the exact disabled control, HERMES_MODE=adapt for the throughput candidate, or HERMES_MODE=strict for the traffic-conscious counterpart. Modes and defaults are named in hermes.cc. The PHY request interface is the existing simulator DRAM queue rather than an analytical latency penalty.

The warm predictor updates during warmup; issued speculative traffic starts at the ROI. Prediction quality counters refer to matched representative load outcomes. The separate late-demand merge and completed-buffer counters describe mechanism utilization. A buffered response can service a regular demand or a regular cache-prefetch transaction that reaches the controller.

The original build had one text-anchor ambiguity because a disabled preprocessor block duplicated the live controller response. The integration script now scopes the patch to the live code before that block. The first smoke and all benchmark runs use the corrected patch. An early reporting helper was renamed to freeze_selection.py to avoid shadowing Python's standard select module; that failure did not change measurements or the already committed JSON.
