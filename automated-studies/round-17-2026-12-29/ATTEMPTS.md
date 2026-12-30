# Attempt and provenance record

Verified the saved Round 16 continuation, its nested history, and the separate kit retained within it. Compiled the Round 17 policy from that source. The C++ sanitizer test passed the post-censor enrollment, slot capacity, audit, signed update, reinsertion and expiry cases. Simulator job plans and logs retain unsuccessful cases explicitly.

Both fresh Athena traces passed full source checksums. The [30M,35M) record slices are disjoint from the earlier preparation ranges identified in the recovered study history. Earlier runs used these source families and, in some cases, the same compressed trace file. Round 17 therefore uses the term held-out window rather than unseen workload. The reused PageRankDelta and raytrace windows are Round 16 diagnostics. No LLM was called. The nested history preserves captured prompts and earlier experiments where available.
