"""Extend the Round 24 timing build with read-only ROB head observation."""
from pathlib import Path
import difflib
import sys

D = Path(__file__).resolve().parent
root = Path(sys.argv[1])
diff = []

def edit(rel, changes):
    p = root / rel
    original = s = p.read_text()
    for a, b in changes:
        assert s.count(a) == 1, (rel, a, s.count(a))
        s = s.replace(a, b)
    p.write_text(s)
    diff.extend(difflib.unified_diff(original.splitlines(True), s.splitlines(True), f"a/{rel}", f"b/{rel}"))

edit("src/cache.cc", [
    ("static uint64_t mos_last_cycle", """uint64_t mos_head[LLC_MSHR_SIZE]{}, mos_head_only[LLC_MSHR_SIZE]{};
uint64_t mos_head_cycles=0, mos_head_line_samples=0, mos_head_only_samples=0;
uint64_t mos_head_fills=0, mos_head_fill_cycles=0, mos_head_fill_only=0;
uint64_t mos_fill_head=0, mos_fill_head_only=0;
static uint64_t mos_last_cycle"""),
    ("                mos_open[index]=now;", "                mos_open[index]=now;\n                mos_head[index]=mos_head_only[index]=0;"),
    ("                    mos_fill_valid=1;", """                    mos_fill_head=mos_head[mshr_index];
                    mos_fill_head_only=mos_head_only[mshr_index];
                    assert(mos_fill_head_only<=mos_fill_head && mos_fill_head<=mos_fill_service);
                    mos_head_fills+=mos_fill_head!=0;
                    mos_head_fill_cycles+=mos_fill_head;
                    mos_head_fill_only+=mos_fill_head_only;
                    mos_fill_valid=1;"""),
])

edit("src/main.cc", [
    ("                    ooo_cpu[i].retire_rob();", """                    ooo_cpu[i].retire_rob();
                else {
                    extern void mos_observe_head(const O3_CPU&);
                    mos_observe_head(ooo_cpu[i]);
                }"""),
])
edit("src/ooo_cpu.cc", [
    ('#include "set.h"', '#include "set.h"\n#include "uncore.h"'),
    ("void O3_CPU::retire_rob()", """extern uint64_t mos_head[], mos_head_only[];
extern uint64_t mos_head_cycles, mos_head_line_samples, mos_head_only_samples;

// Match only entries that still have a request downstream.
static int pending_line(const CACHE& cache, uint64_t line) {
    for (unsigned i=0; i<cache.MSHR.SIZE; ++i) {
        const auto& entry=cache.MSHR.entry[i];
        if (entry.address==line && entry.returned!=COMPLETED)
            return i;
    }
    return -1;
}

void mos_observe_head(const O3_CPU& core) {
    const auto& head=core.ROB.entry[core.ROB.head];
    if (!head.ip || head.executed==COMPLETED || head.num_mem_ops<=0) return;
    uint64_t charged=0;
    static_assert(LLC_MSHR_SIZE<=64, "head line bitmap");
    for (const auto index: head.lq_index) {
        if (index>=core.LQ.SIZE) continue;
        const auto& load=core.LQ.entry[index];
        if (load.instr_id!=head.instr_id || load.rob_index!=core.ROB.head ||
            load.fetched!=INFLIGHT || !load.physical_address) continue;
        const auto line=load.physical_address>>LOG2_BLOCK_SIZE;
        if (!line) continue;
        const int l1=pending_line(core.L1D,line);
        if (l1<0) continue;
        auto& request=core.L1D.MSHR.entry[l1];
        const bool primary=request.type==LOAD && request.lq_index==index &&
                           request.instr_id==head.instr_id;
        if (!primary && !(request.load_merged && request.lq_index_depend_on_me.search(index)))
            continue;
        if (pending_line(core.L2C,line)<0) continue;
        const int llc=pending_line(uncore.LLC,line);
        if (llc<0 || (charged&(uint64_t{1}<<llc))) continue;
        const auto type=uncore.LLC.MSHR.entry[llc].type;
        if (type!=LOAD && type!=RFO) continue;
        charged|=uint64_t{1}<<llc;
        ++mos_head[llc];
        ++mos_head_line_samples;
        if (head.num_mem_ops==1) {
            ++mos_head_only[llc];
            ++mos_head_only_samples;
        }
    }
    mos_head_cycles+=charged!=0;
}

void O3_CPU::retire_rob()"""),
])
edit(str(D/"shim.cc"), [
    ("extern uint64_t mos_fill_service", """extern uint64_t mos_head_cycles, mos_head_line_samples, mos_head_only_samples;
extern uint64_t mos_head_fills, mos_head_fill_cycles, mos_head_fill_only;
extern uint64_t mos_fill_head, mos_fill_head_only;
extern uint64_t mos_fill_service"""),
    ("Timing timing;", """Timing timing;
using HeadTiming=void(*)(Addr,Addr);
HeadTiming head_timing;"""),
    ('    timing=reinterpret_cast<Timing>(dlsym(so,"typed_timing"));', '''    timing=reinterpret_cast<Timing>(dlsym(so,"typed_timing"));
    head_timing=reinterpret_cast<HeadTiming>(dlsym(so,"typed_head_timing"));'''),
    ("    touch(set,int(way),addr,ip,hit!=0,type);", """    if(head_timing)head_timing(mos_fill_valid?mos_fill_head:0,mos_fill_valid?mos_fill_head_only:0);
    touch(set,int(way),addr,ip,hit!=0,type);"""),
    ('    std::printf("Round24 demandFills', '''    std::printf("Round25 headCycles=%llu headLineSamples=%llu headOnlySamples=%llu headFills=%llu headFillCycles=%llu headFillOnly=%llu\\n",
        (Addr)mos_head_cycles,(Addr)mos_head_line_samples,(Addr)mos_head_only_samples,
        (Addr)mos_head_fills,(Addr)mos_head_fill_cycles,(Addr)mos_head_fill_only);
    std::printf("Round24 demandFills'''),
])
(D/"head-timing.diff").write_text("".join(line.replace(str(D)+"/","") if line[:4] in ("--- ","+++ ") else line for line in diff))
