// Interprets variable-length replacement programs. ChampSim supplies requests in completion order.
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <vector>
using U=unsigned long long;
namespace {
struct Learner {int key=0, signal=0, estimator=0;float fast[512]={},slow[512]={};
    float get(unsigned i) const {
        if(estimator==0)return fast[i]/3.f;
        if(estimator==1)return fast[i];
        return std::clamp(1.5f*fast[i]-.5f*slow[i],-1.f,1.f);
    }
    void train(unsigned i,bool up){
        float y=up?1.f:-1.f;
        if(!estimator)fast[i]=std::clamp(fast[i]+y,-3.f,3.f);
        else{
            fast[i]+=(estimator==1?.25f:.5f)*(y-fast[i]);
            if(estimator==2)slow[i]+=.125f*(y-slow[i]);
        }
    }
};
struct Line { U tag=0,last=0,born=0; unsigned index[2]={}; int rank=0,hits=0; float snapshot=0; };
struct Set {
    U prev=0, fills=0, removed=0; int pressure=0, challenger=-1; unsigned old[2]={};
    Line lines[16];
};
struct Machine {
    std::vector<Set> cache;
    int base=0, read=0, mix=0,n=0,lease=0;
    U clock=0;Learner node[2];bool simple=false;
    void init(const char *id,int sets){
        cache.assign(sets,Set{});clock=0;simple=!std::strcmp(id,"LRU");
        if(simple){n=0;return;}
        auto d=[id](int i,int bound){int v=id[i]-'0';assert(v>=0&&v<bound);return v;};
        size_t len=std::strcspn(id,"_");
        assert(len==6||len==9);
        lease=0;
        if(id[len]){
            assert(std::strlen(id)==len+3);
            lease=d(len+1,2)*10+d(len+2,10);
            assert(lease>=4&&lease<=14&&lease%2==0);
        }
        base=d(0,3);read=d(1,4);mix=d(2,5);n=1+(mix!=0);
        assert(len==size_t(3+3*n) && !(mix==4&&read==0));
        for(int j=0;j<n;j++){
            node[j]=Learner{};
            node[j].key=d(3+j*3,5);node[j].signal=d(4+j*3,4);node[j].estimator=d(5+j*3,3);
        }
    }
    static unsigned fold(U x){
        x^=x>>32;x^=x>>16;x^=x>>9;return x&511;
    }
    unsigned key(int k,const Set& s,U addr,U pc)const{
        U page=addr>>12;
        if(k==0)return fold(pc);
        if(k==1)return fold(page);
        if(k==2)return fold(pc*131+page);
        if(k==3)return fold(pc*131+s.prev);
        return fold(pc*131+(s.pressure>>2)*83);
    }
    float prediction(const Line& l)const{
        float a=node[0].get(l.index[0]);
        if(!mix)return a;
        float b=node[1].get(l.index[1]);
        switch(mix){case 1:return (a+b)*.5f;case 2:return std::min(a,b);
          case 3:return std::abs(a)<.25f?b:a;case 4:return l.hits?b:a;}
        std::abort();
    }
    int pick(int si)const{
        const Set& s=cache[si];int best=0;float mx=-10;
        for(int i=0;i<16;i++){
            auto& l=s.lines[i];if(!l.last)return i;
            if(simple){if(l.last<s.lines[best].last)best=i;continue;}
            float p=0;
            if(!base){int rank=0;for(auto& other:s.lines)rank+=other.last>l.last;p=rank/15.f;}
            else if(base==1)p=l.rank/7.f;
            else p=(7+l.rank-l.hits)/14.f;
            float pred=l.snapshot;
            if(read>=2){float now=prediction(l);pred=read==2?now:std::clamp(1.5f*now-.5f*l.snapshot,-1.f,1.f);}
            float priority=p-.65f*pred;
            // Grant a newly admitted line a minimum number of intervening set fills.
            if(s.fills-l.born<static_cast<U>(lease))priority-=4.f;
            if(priority>mx||(priority==mx&&l.last<s.lines[best].last)){mx=priority;best=i;}
        }
        return best;
    }
    void touch(int si,int w,U addr,U ip,bool hit){
        auto& s=cache[si];auto& l=s.lines[w];U block=addr>>6;
        if(simple){l.tag=block;l.last=++clock;return;}
        if(hit){
            assert(l.last && l.tag==block);
            for(int j=0;j<n;j++){
                auto& z=node[j];
                if(z.signal==0)z.train(l.index[j],true);
                if(z.signal==1&&!l.hits)z.train(l.index[j],s.fills-l.born<=16);
            }
            l.hits=std::min(l.hits+1,7);l.rank=0;
            s.pressure=std::max(0,s.pressure-1);
            if(read==1||read==3)l.snapshot=prediction(l);
        }else{
            // Settle the previous displacement before overwriting any resident line.
            if(s.challenger>=0){
                const Line& arriving=s.lines[s.challenger];
                const bool oldWon=block==s.removed,newWon=arriving.hits!=0;
                for(int j=0;j<n;j++){
                    auto& z=node[j];auto old=s.old[j],now=arriving.index[j];
                    if(z.signal==2)z.train(old,oldWon);
                    // If the two keys alias, opposite labels carry no directional evidence.
                    if(z.signal==3&&oldWon!=newWon&&old!=now){z.train(old,oldWon);z.train(now,newWon);}
                }
            }
            s.challenger=-1;
            if(l.last){
                for(int j=0;j<n;j++){
                    auto& z=node[j];
                    if(z.signal<2&&!l.hits)z.train(l.index[j],false);
                    s.old[j]=l.index[j];
                }
                s.removed=l.tag;s.challenger=w;
            }
            for(auto& other:s.lines)if(other.last)other.rank=std::min(7,other.rank+1);
            l=Line{};l.tag=block;l.rank=4;l.born=++s.fills;
            for(int j=0;j<n;j++)l.index[j]=key(node[j].key,s,addr,ip);
            if(read!=2)l.snapshot=prediction(l);
            s.pressure=std::min(15,s.pressure+1);s.prev=ip;
        }
        l.last=++clock;
    }
} machine;
}
extern "C" void pilot_init(int n,int a){assert(a==16);const char* id=std::getenv("PROGRAM_ID");assert(id);machine.init(id,n);}
extern "C" int pilot_pick(unsigned si){return machine.pick(si);}
extern "C" void pilot_touch(unsigned si,int w,U addr,U ip,bool hit){machine.touch(si,w,addr,ip,hit);}
#ifdef TRAIN
#include <cstdio>
struct Record{uint64_t addr,ip,old,id;uint32_t set,way,kind,op;};
static_assert(sizeof(Record)==48);
static std::vector<Record> trace;
extern "C" int load_stream(const char* f){
    trace.clear();FILE *fp=std::fopen(f,"rb");if(!fp)return -1;Record r;
    while(std::fread(&r,sizeof(r),1,fp)==1){
        if(r.op==0)continue;
        assert((r.op==1||r.op==2)&&r.set<512&&r.way<16&&r.kind<4&&((r.addr>>6)&511)==r.set);
        trace.push_back(r);
    }
    assert(feof(fp)&&!ferror(fp));std::fclose(fp);return int(trace.size());
}
extern "C" int count_demand(){int n=0;for(const auto& r:trace)n+=r.kind<2;return n;}
extern "C" int replay(const char* id,int *hitsByType){
    for(int k=0;k<4;k++)hitsByType[k]=0;
    machine.init(id,512);int hits=0;
    for(auto& r:trace){
        int way=0;auto& s=machine.cache[r.set];while(way<16&&s.lines[way].last&&s.lines[way].tag!=(r.addr>>6))++way;
        bool hit=way<16&&s.lines[way].last;
        if(way==16)way=machine.pick(r.set);
        if(machine.simple){assert(hit==(r.op==2)&&unsigned(way)==r.way);}
        if(hit){++hitsByType[r.kind];if(r.kind<2)++hits;}
        if(!hit||r.kind!=3)machine.touch(r.set,way,r.addr,r.ip,hit);
    }
    return hits;
}
#endif
