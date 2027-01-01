"""Build the timing ABI on the pinned single-core ChampSim source."""
import difflib,sys
from pathlib import Path
D=Path(__file__).resolve().parent
root=Path(sys.argv[1])
cache=root/"src/cache.cc"
old=cache.read_text()
s=old
def patch(a,b,count=1):
    global s
    assert s.count(a)==count,a
    s=s.replace(a,b)
patch('uint64_t l2pf_access = 0;', '''uint64_t l2pf_access = 0;

// Exactly one LLC and one simulated CPU in the pinned build.
static uint64_t mos_open[LLC_MSHR_SIZE]{},mos_iso_at_open[LLC_MSHR_SIZE]{};
static uint64_t mos_last_cycle=0,mos_iso=0;
uint64_t mos_fill_service=0,mos_fill_isolated=0,mos_fill_valid=0;
uint64_t mos_demand_fills=0,mos_service_total=0,mos_iso_total=0,mos_overlap_fills=0;
static void mos_tick(uint64_t cycle,unsigned slots){
    assert(cycle>=mos_last_cycle);
    if(slots==1)mos_iso+=cycle-mos_last_cycle;
    mos_last_cycle=cycle;
}''')
patch('            MSHR.entry[index] = *packet;',
'''            if(cache_type==IS_LLC){
                assert(index<LLC_MSHR_SIZE);
                const auto now=current_core_cycle[packet->cpu];
                mos_tick(now,MSHR.occupancy);
                mos_open[index]=now;
                mos_iso_at_open[index]=mos_iso;
            }
            MSHR.entry[index] = *packet;''')
patch('            MSHR.remove_queue(&MSHR.entry[mshr_index]);',
'''            if(cache_type==IS_LLC)mos_tick(current_core_cycle[fill_cpu],MSHR.occupancy);
            MSHR.remove_queue(&MSHR.entry[mshr_index]);''',2)
line='                llc_update_replacement_state(fill_cpu, set, way, MSHR.entry[mshr_index].full_addr, MSHR.entry[mshr_index].ip, block[set][way].full_addr, MSHR.entry[mshr_index].type, 0);'
patch(line,'''                if(MSHR.entry[mshr_index].type==LOAD||MSHR.entry[mshr_index].type==RFO){
                    const auto now=current_core_cycle[fill_cpu];
                    mos_tick(now,MSHR.occupancy);
                    assert(mshr_index<LLC_MSHR_SIZE && now>=mos_open[mshr_index]);
                    mos_fill_service=now-mos_open[mshr_index];
                    mos_fill_isolated=mos_iso-mos_iso_at_open[mshr_index];
                    assert(mos_fill_isolated<=mos_fill_service);
                    mos_fill_valid=1;
                    ++mos_demand_fills;
                    mos_service_total+=mos_fill_service;
                    mos_iso_total+=mos_fill_isolated;
                    mos_overlap_fills+=mos_fill_service>mos_fill_isolated;
                }
'''+line+'''
                mos_fill_valid=0;''')
cache.write_text(s)
(D/"cache-timing.diff").write_text("".join(difflib.unified_diff(old.splitlines(True),s.splitlines(True),fromfile="upstream/src/cache.cc",tofile="instrumented/src/cache.cc")))
shim=(D/"shim-parent.cc").read_text().replace('#include <cstdio>','#include <cstdio>\nextern uint64_t mos_fill_service,mos_fill_isolated,mos_fill_valid;\nextern uint64_t mos_demand_fills,mos_service_total,mos_iso_total,mos_overlap_fills;')
shim=shim.replace('Touch touch;','Touch touch;\nusing Timing=void(*)(Addr,Addr,bool);\nTiming timing;')
shim=shim.replace('    touch=symbol<Touch>(so,"typed_touch");','    touch=symbol<Touch>(so,"typed_touch");\n    timing=reinterpret_cast<Timing>(dlsym(so,"typed_timing"));')
shim=shim.replace('    touch(set,int(way),addr,ip,hit!=0,type);','    if(timing)timing(mos_fill_service,mos_fill_isolated,mos_fill_valid!=0);\n    touch(set,int(way),addr,ip,hit!=0,type);')
shim=shim.replace('    std::printf("Pilot full-set','    std::printf("Round24 demandFills=%llu serviceCycles=%llu isolatedCycles=%llu overlapFills=%llu\\n",(Addr)mos_demand_fills,(Addr)mos_service_total,(Addr)mos_iso_total,(Addr)mos_overlap_fills);\n    std::printf("Pilot full-set')
(D/"shim.cc").write_text(shim)
