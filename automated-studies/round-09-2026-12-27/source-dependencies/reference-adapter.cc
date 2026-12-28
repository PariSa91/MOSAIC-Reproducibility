// The public module is included after changing its method names to free functions.
// Its state, decision logic and update order are preserved.
#include <bits/stdc++.h>
#include "cache.h"
static_assert(LLC_SET==512 && LLC_WAY==16 && NUM_CPUS==1);
#ifdef SHIP
// An isolated glibc generator ensures policy draws cannot perturb ChampSim page allocation.
static unsigned long calls=0;
static int isolated_draw(){
    static struct random_data rng{};
    static char bytes[128];
    static bool initialized=false;
    if(!initialized){
        int ret=initstate_r(1,bytes,sizeof bytes,&rng);
        assert(!ret);
        initialized=true;
    }
    int32_t x;
    int ret=random_r(&rng,&x);
    assert(!ret);
    ++calls;
    return x;
}
#define rand isolated_draw
#include "shippp_mod.cc"
#undef rand
#else
#include "hawkeye_mod.cc"
#endif
static uint64_t full_probes,valid_replacements,first_fills,records;
void CACHE::llc_initialize_replacement(){
    module_initialize_replacement();
    int samples=0;
    for(int s=0;s<LLC_SET;s++){
#ifdef SHIP
        samples+=ship_sample[s];
#else
        if(SAMPLED_SET(s))++samples;
#endif
    }
    printf("Reference sampled sets: %d\n",samples);
}
uint32_t CACHE::llc_find_victim(uint32_t cpu, uint64_t id, uint32_t set, const BLOCK* row, uint64_t ip, uint64_t addr, uint32_t kind){
    for(uint32_t w=0;w<LLC_WAY;w++)if(!row[w].valid) return w;
    ++full_probes;
    auto w=module_find_victim(cpu,id,set,row,ip,addr,kind);
    assert(w<LLC_WAY && row[w].valid);
    return w;
}
void CACHE::llc_update_replacement_state(uint32_t cpu,uint32_t set,uint32_t way,uint64_t addr,uint64_t ip,uint64_t victim,uint32_t kind,uint8_t hit){
    assert(way<LLC_WAY&&set<LLC_SET);
    ++records;
    if(!hit){
        if(block[set][way].valid)++valid_replacements;
        else ++first_fills;
    }
    module_update_replacement_state(cpu,set,way,addr,ip,victim,kind,hit);
}
void CACHE::llc_replacement_final_stats(){
    printf("Reference probes: %lu replacements: %lu cold fills: %lu records: %lu\n",full_probes,valid_replacements,first_fills,records);
#ifdef SHIP
    printf("Reference RNG calls: %lu\n",calls);
#endif
    module_replacement_final_stats();
}
