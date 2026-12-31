# Attempts and provenance

- Verified Round 20's archive, prior inventory, and the native baseline
  libraries from recovered parent work. Continued with the same simulator.
- The initial trace download and staging hit local disk exhaustion; the
  tentative source manifests and unsuccessful input records are retained.
  A second download in temporary storage verified both full Ligra sources.
- Historical check identified overlap with an archived Components-Shortcut
  phase. New Ligra phase offsets were fixed before any confirmation run.
  See HOLDOUT.md. Known prior Athena use limits fresh-family claims.
- The initial training run's ledger was interrupted by disk exhaustion.
  It is retained with raw logs and any pending outputs. All training jobs
  were rerun with unchanged input, model, seeds and policy in temporary
  storage. Nominations use the successful rerun only.
- Built and ran the undefined-behavior boundary test for challenger identity,
  prior-family parity, hit-bit fallback and score ties. Search uses scripted
  acquisition controllers and invokes no language model.
