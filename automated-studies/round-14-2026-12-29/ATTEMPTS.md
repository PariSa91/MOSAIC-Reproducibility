# Attempts and outcomes

- Verified the exact Round 13 input and its nested predecessors. Verified the separate continuation kit against its own manifest. The initial provenance checks are in `verify-predecessor.log` and `verify-kit.log`.
- Rebuilt the authored Round 14 shared policy from the verified Round 13 parent. The existing verified ChampSim and reference binaries retain their recorded identities. The build and UBSan boundary test are in `build.log` and `unit.log`.
- Ran the frozen training matrix, the ready-window evaluation, the historical-seed diagnostic, and the full evaluation. The job plans, per-attempt status records, logs, and counters are separate. A status of `existing` means the full evaluation reused an exact successful ready-window result; it is counted once. Policies that lose IPC and policies with zero admitted changes remain in the tables.
- Download and hash outcomes are in `download/` and `fetch.log`. Archived input routes and slices are in `inherited-window-sources/`.
- An audit invocation used the wrong working directory for the root-relative preliminary manifest. The first check and successful corrected check are both in `verify-preflight-manifest.log`. The separately frozen manifest was also checked from its intended directory.
- No language model call was made. The policies are the deterministic parameterizations of `policy.cc` listed in `run.py`. Proposal menus, proposal scores, nominations, and executable configurations are recorded separately.

All 228 unique ChampSim runs completed. The second evaluation pass reused 60 exact ready-window outcomes and added 60 fresh cases. All six cases of each evaluation arm are present on both cohorts. The final verification matched Round 13's instructions, cycles, and hit counts on all 12 paired cases. The control search tied MOSAIC. See the README and decision-count tables for performance losses and gate activity.
