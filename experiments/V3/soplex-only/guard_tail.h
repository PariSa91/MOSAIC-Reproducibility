// ----- end of searched policy -----
#undef InitReplacementState
#undef GetVictimInSet
#undef UpdateReplacementState
#undef PrintStats_Heartbeat
#undef PrintStats
void InitReplacementState();
uint32_t GetVictimInSet(uint32_t, uint32_t, const BLOCK *, uint64_t, uint64_t, uint32_t);
void UpdateReplacementState(uint32_t, uint32_t, uint32_t, uint64_t, uint64_t, uint64_t, uint32_t, uint8_t);
void PrintStats_Heartbeat();
void PrintStats();
static uint8_t mosaic_g_lru[2048][16];
static int mosaic_g_psel = 2048;        // 12-bit selector (0..4095), starts at the midpoint
static bool mosaic_g_mode = false;      // follower mode: false = LRU, true = searched policy (start: LRU)
// leader sets chosen by a multiplicative hash of the set index: about 64 policy leaders and 64 LRU leaders
static uint8_t mosaic_g_role(uint32_t s) { uint32_t h = (s * 2654435761u) >> 26; return h < 2 ? 1 : (h < 4 ? 2 : 0); } // 1: policy leader, 2: LRU leader
static bool mosaic_g_use_pol(uint32_t s) { uint8_t r = mosaic_g_role(s); return r == 1 || (r == 0 && mosaic_g_mode); }
void InitReplacementState() { for (int i = 0; i < 2048; i++) for (int j = 0; j < 16; j++) mosaic_g_lru[i][j] = j; mosaic_inner_Init(); }
uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *cs, uint64_t PC, uint64_t paddr, uint32_t type) {
    uint32_t v = mosaic_inner_Victim(cpu, set, cs, PC, paddr, type);
    uint8_t r = mosaic_g_role(set);
    if (r == 1 && mosaic_g_psel < 4095) mosaic_g_psel++;   // miss in a policy leader set: towards LRU
    if (r == 2 && mosaic_g_psel > 0) mosaic_g_psel--;      // miss in an LRU leader set: towards the policy
    // hysteresis: followers switch only after a net 256-miss advantage of one leader group, because every mode switch costs hits
    if (mosaic_g_psel <= 2048 - 256) mosaic_g_mode = true; else if (mosaic_g_psel >= 2048 + 256) mosaic_g_mode = false;
    if (mosaic_g_use_pol(set)) return v;
    for (uint32_t w = 0; w < 16; w++) if (!cs[w].valid) return w;
    for (uint32_t w = 0; w < 16; w++) if (mosaic_g_lru[set][w] == 15) return w;
    return 0;
}
void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way, uint64_t paddr, uint64_t PC, uint64_t va, uint32_t type, uint8_t hit) {
    if (way < 16) { uint8_t o = mosaic_g_lru[set][way]; for (int i = 0; i < 16; i++) if (mosaic_g_lru[set][i] < o) mosaic_g_lru[set][i]++; mosaic_g_lru[set][way] = 0; }
    mosaic_inner_Update(cpu, set, way, paddr, PC, va, type, hit);
}
void PrintStats_Heartbeat() { mosaic_inner_HB(); }
void PrintStats() { mosaic_inner_PS(); }
