# Attempts and provenance

- Recovered and verified Round 23's saved archive, including its nested
  continuation kit. Used the checked working copy of the identical Round 23
  controls and traced each native executable to its job manifest.
- Rebuilt the pinned single-core simulator. The exact native LRU and the
  unchanged Round 23 policy match the rebuilt executable in 600k-instruction
  parity checks on mcf and canneal. Recorded all original and rebuilt logs.
- Verified WRF and Streamcluster against source size, checksum and reserved
  slice hashes. WRF was unavailable in the preceding runs and did not
  contribute to their results. No assertion is made that earlier external
  work never used WRF. Streamcluster is a familiar application family.
- Artifact staging uses temporary storage because the workspace volume is
  nearly full. The private continuation retains the raw logs and input
  slices. The public projection contains text, hashes and original code
  changes without trace binaries or private paths.
- The search uses deterministic local statistics, without invoking a
  language model. No weights, prompt templates or responses apply.
