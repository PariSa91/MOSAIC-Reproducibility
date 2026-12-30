# Integration attempts

The first build failed because the simulator exposes its upper cache links through a generic MEMORY pointer. The first compiler log is retained.

The first simulations exposed a legacy L1I completion path that sent a speculative fill to the reorder buffer even when no demand instruction was waiting. Repaired L1I to enqueue CPU completion only for demand fills. Late prefetches still upgrade to demands via the existing MSHR promotion path. The initial simulation logs and build checksum are kept separately. The same first-round designs ran again after the repair.
