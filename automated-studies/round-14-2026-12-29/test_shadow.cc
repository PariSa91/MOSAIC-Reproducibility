#include "policy.cc"
int main() {
    auto &set=p.sets[0];
    int scores[16]{};
    for(int i=0;i<16;i++){set.line[i].last=i+1;set.line[i].key=i;}
    p.C=0;
    p.dirty=1;
    p.occupancy=36;
    p.scale=3000;
    scores[0]=4096;
    scores[1]=1200;
    assert(p.projectFinal(set,0,scores)==1);
    scores[1]=1000;
    assert(p.projectFinal(set,0,scores)==0);
    p.dirty=0;
    p.C=3;
    p.duel[p.idx(0,1)]=6;
    scores[1]=1600;
    assert(p.projectFinal(set,0,scores)==1);
    scores[1]=1000;
    assert(p.projectFinal(set,0,scores)==0);
    puts("Shadow queue-price and duel boundaries passed.");
}
