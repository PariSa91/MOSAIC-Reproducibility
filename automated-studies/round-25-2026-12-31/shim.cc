// Adapter for the original CACHE::llc_* API. Never link this as a policy.
#include "cache.h"
#include <dlfcn.h>
#include <cstdlib>
#include <cstdio>
extern uint64_t mos_head_cycles, mos_head_line_samples, mos_head_only_samples;
extern uint64_t mos_head_fills, mos_head_fill_cycles, mos_head_fill_only;
extern uint64_t mos_fill_head, mos_fill_head_only;
extern uint64_t mos_fill_service,mos_fill_isolated,mos_fill_valid;
extern uint64_t mos_demand_fills,mos_service_total,mos_iso_total,mos_overlap_fills;
namespace {
using Addr = unsigned long long;
using Init = void(*)(int,int);
using Pick = int(*)(unsigned,Addr,unsigned,unsigned,unsigned);
using Touch = void(*)(unsigned,int,Addr,Addr,bool,unsigned);
Pick pick;
Touch touch;
using Timing=void(*)(Addr,Addr,bool);
Timing timing;
using HeadTiming=void(*)(Addr,Addr);
HeadTiming head_timing;
unsigned long long probes=0,evicts=0;
template<class T> T symbol(void* so,const char* name) {
    T f=reinterpret_cast<T>(dlsym(so,name));
    if(!f){std::fprintf(stderr,"Missing symbol %s\n",name);std::exit(2);}
    return f;
}
}
void CACHE::llc_initialize_replacement() {
    const char* path=std::getenv("POLICY_LIB");
    if(!path||!*path){std::fprintf(stderr,"Set POLICY_LIB to a policy shared object\n");std::exit(2);}
    auto* so=dlopen(path,RTLD_NOW|RTLD_LOCAL);
    if(!so){std::fprintf(stderr,"%s\n",dlerror());std::exit(2);}
    pick=symbol<Pick>(so,"typed_pick");
    touch=symbol<Touch>(so,"typed_touch");
    timing=reinterpret_cast<Timing>(dlsym(so,"typed_timing"));
    head_timing=reinterpret_cast<HeadTiming>(dlsym(so,"typed_head_timing"));
    symbol<Init>(so,"pilot_init")(NUM_SET,NUM_WAY);
}
uint32_t CACHE::llc_find_victim(uint32_t,uint64_t,uint32_t set,const BLOCK* ways,uint64_t,uint64_t addr,uint32_t type){
    for(uint32_t w=0;w<NUM_WAY;w++) if(!ways[w].valid) return w;
    ++probes;
    unsigned mask=0;for(unsigned w=0;w<NUM_WAY;w++)mask|=unsigned(ways[w].dirty!=0)<<w;
    unsigned occupancy=lower_level?lower_level->get_occupancy(2,ways[0].address):0;
    int w=pick(set,addr,type,mask,occupancy);
    if(w<0||unsigned(w)>=NUM_WAY){std::fprintf(stderr,"Invalid victim %d\n",w);std::exit(2);}
    return unsigned(w);
}
void CACHE::llc_update_replacement_state(uint32_t,uint32_t set,uint32_t way,uint64_t addr,uint64_t ip,uint64_t,uint32_t type,uint8_t hit){
    
    if(!hit && block[set][way].valid) ++evicts;
    if(timing)timing(mos_fill_service,mos_fill_isolated,mos_fill_valid!=0);
    if(head_timing)head_timing(mos_fill_valid?mos_fill_head:0,mos_fill_valid?mos_fill_head_only:0);
    touch(set,int(way),addr,ip,hit!=0,type);
}
void CACHE::llc_replacement_final_stats() {
    std::printf("Round25 headCycles=%llu headLineSamples=%llu headOnlySamples=%llu headFills=%llu headFillCycles=%llu headFillOnly=%llu\n",
        (Addr)mos_head_cycles,(Addr)mos_head_line_samples,(Addr)mos_head_only_samples,
        (Addr)mos_head_fills,(Addr)mos_head_fill_cycles,(Addr)mos_head_fill_only);
    std::printf("Round24 demandFills=%llu serviceCycles=%llu isolatedCycles=%llu overlapFills=%llu\n",(Addr)mos_demand_fills,(Addr)mos_service_total,(Addr)mos_iso_total,(Addr)mos_overlap_fills);
    std::printf("Pilot full-set victim calls (including warmup): %llu, valid-line replacements: %llu\n",probes,evicts);
}
