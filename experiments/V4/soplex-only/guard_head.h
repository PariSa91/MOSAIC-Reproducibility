// ===== MOSAIC V3 guard (set dueling against LRU, Qureshi et al. ISCA 2007) =====
// The searched policy below is compiled under renamed entry points. About 64 leader sets (1/32, chosen by a hash of the set index)
// always follow it, about 64 always follow LRU; a 12-bit saturating selector counts their miss difference and the other sets
// switch to the leader group that leads by a net 256 misses (hysteresis), starting with LRU. The searched policy sees every
// access in every set, so its predictors keep training; LRU state is kept for every set.
#define InitReplacementState mosaic_inner_Init
#define GetVictimInSet mosaic_inner_Victim
#define UpdateReplacementState mosaic_inner_Update
#define PrintStats_Heartbeat mosaic_inner_HB
#define PrintStats mosaic_inner_PS
// ----- searched policy -----
