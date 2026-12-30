# Rebuild and verify the layered LLM-guided experiment

The archive root reproduces the experiment's directory structure. The ChampSim source, inherited MOSAIC policy, earlier experiment's inputs and measurement metadata, and patched hooks are included. Trace binaries and executable builds are excluded.

From the sibling `joint-prefetch` folder, run `python3 prepare_inputs.py` and `python3 fetch_new.py` or supply the exact trace files from the previous saved experiment. The scripts check the [SPEC CPU2006](https://zenodo.org/records/10959705) and [Athena](https://zenodo.org/records/17850673) windows against their manifests.

Use Python 3.12, GNU make, unzip, and a GCC toolchain with C++17 support. From `layered-prefetch`, run `bash build.sh`, then `python3 study.py round1`, `python3 study.py round2`, `python3 study.py compose`, and `python3 study.py heldout`. Preserve or rename the delivered logs before a clean rerun. The final C++ source dispatches the same round-1 modes used for measurement. The round-2 code only adds new mode names. The first round's stub and the repair logs are archived separately.

Run `python3 report.py` to regenerate the report. The LLM-guided experiment used the session's model to author code and respond to measured feedback. Rebuilding reruns the exact authored candidates and frozen selection rules without requesting fresh model output. See `llm-round1-brief.md`, `round1-feedback.md`, `llm-round2-response.md` and the two candidate source files for the proposal history.
