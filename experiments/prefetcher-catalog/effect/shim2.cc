// Effect-level overlap with stride prefetching. A shadow per-PC predictor (stride = the PC's previous or current nonzero line delta) is run beside the candidate.
// An accepted request for line X issued while handling a load of line L by PC p is "stride-explained" if X = L + s*k for 1 <= k <= 12 with s the previous or
// the current line delta of p, and "next-line-explained" if X - L is in 1..4. First demand uses of prefetched lines are credited to the request that fetched them.
#include "pf_api.h"
#include <unordered_map>
#include <cstdio>
void cand_init(); void cand_operate(uint64_t,uint64_t,int,int,int); void cand_fill(uint64_t,int,int,int,uint64_t);
struct E{uint64_t last; int64_t s;}; static std::unordered_map<uint64_t,E> tab; static std::unordered_map<uint64_t,int> owner;
static long acc[4],use[4],unowned=0,outside=0; static bool in_op=false; static uint64_t L; static int64_t s0=0,s1=0;
struct Dump{ ~Dump(){ const char*p=getenv("ATTR_OUT"); FILE*f=p?fopen(p,"w"):stderr; fprintf(f,"ACC %ld %ld %ld %ld\nUSE %ld %ld %ld %ld\nUNOWNED %ld\nOUTSIDE %ld\n",acc[0],acc[1],acc[2],acc[3],use[0],use[1],use[2],use[3],unowned,outside); if(p)fclose(f);} } dump_;
static bool mult(int64_t d,int64_t s){ if(s==0||d==0) return false; if(d%s) return false; int64_t k=d/s; return k>=1&&k<=12; }
int pf_tagged(uint64_t a,int l,int){ int r=prefetch_line(a,l); if(r){ int c=0; if(in_op){ int64_t d=(int64_t)(a>>6)-(int64_t)L; if(mult(d,s0)||mult(d,s1)) c|=1; if(d>=1&&d<=4) c|=2; } else outside++; acc[c]++; owner[a>>6]=c; } return r; }
void pf_init(){ cand_init(); }
void pf_operate(uint64_t addr,uint64_t ip,int hit,int useful,int type){
  L=addr>>6; if(useful){ auto it=owner.find(L); if(it!=owner.end()){use[it->second]++; owner.erase(it);} else unowned++; }
  auto it=tab.find(ip); s0=0; s1=0;
  if(it!=tab.end()){ s0=it->second.s; int64_t d=(int64_t)L-(int64_t)it->second.last; s1=d; if(d!=0) it->second.s=d; it->second.last=L; } else tab[ip]=E{L,0};
  in_op=true; cand_operate(addr,ip,hit,useful,type); in_op=false; }
void pf_fill(uint64_t addr,int set,int way,int prefetch,uint64_t ev){ cand_fill(addr,set,way,prefetch,ev); }
