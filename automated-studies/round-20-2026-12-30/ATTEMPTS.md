# Attempts and provenance

- Used the intact Round 19 checkpoint and its earlier inherited working copy.
  Verified the extracted parent SHA-256 inventory and inherited policy library
  digests. The private archive embeds the parent release and its history.
- Acquired matching public Athena traces for facesim and BC, previously
  unavailable during Round 19. Their source sizes and published MD5 checksums
  matched the source record. SHA-256 binds the input and exact extracted phase.
  CF and the unused fluidanimate fallback came from verified local originals.
- The development settings had prior exposure. Facesim, BC, and CF are familiar
  workload families, with reserved trace windows. The tests make no fresh-family
  replication claim.
- The UBSan boundary test covers writeback carry, retained overwrite, prefetch
  cancellation, expiry, and demand-hit settlement after a writeback. Previously
  observed failures and scores are retained through the parent archive.
- The retained acquisition records place Round 11 BC at records [10M,12.5M)
  and Round 7 facesim at [140M,142.5M) of the same input traces. These documented
  windows are disjoint from the current [45M,48M) holdout. Round 19's CF window
  ends at 45M. The experiment makes no claim to enumerate external uses of
  these workload traces.
