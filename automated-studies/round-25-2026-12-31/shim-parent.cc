// Adapter for the original CACHE::llc_* API. Never link this as a policy.
#include "cache.h"
#include <dlfcn.h>
#include <cstdlib>
#include <cstdio>
namespace {
using Addr = unsigned long long;
using Init = void(*)(int,int);
using Pick = int(*)(unsigned,Addr,unsigned,unsigned,unsigned);
using Touch = void(*)(unsigned,int,Addr,Addr,bool,unsigned);
Pick pick;
Touch touch;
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
    touch(set,int(way),addr,ip,hit!=0,type);
}
void CACHE::llc_replacement_final_stats() {
    std::printf("Pilot full-set victim calls (including warmup): %llu, valid-line replacements: %llu\n",probes,evicts);
}
