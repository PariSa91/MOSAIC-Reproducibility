# Run history

- Reused the verified Figure 3 replacement-policy implementations, including LRU, the common starting policy, the shared V1 finalist and the Split-plus-lease finalist. Added an optional clean unused-prefetch eviction preference.
- Implemented one L2-observed prefetcher framework with next-line, PC-stride, fill-target, degree and congestion controls. These were supplied search dimensions and no model was called.
- The first build linked the new hooks without the inherited engine. The linker reported unresolved policy symbols and no simulation started. The build now includes the engine in the normal linker step. The first error log is preserved.
- Retrieved the two fixed Athena prefixes and verified raw and compressed checksums. Kept their provenance distinct from the previously used evaluation windows.
