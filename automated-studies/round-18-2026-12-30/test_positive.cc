#include "policy.cc"

static void first_hit(unsigned mode, unsigned horizon)
{
    p.lateMode=mode;
    p.lateHorizon=horizon;
    auto &line=p.sets[0].line[1];
    line.tag=5;
    line.born=7;
    p.discord[0]={9,5,7,1,0,4};
    ++p.discordOpened;
    p.observeDisagreement(0,1,5,true,0,false);
}

int main()
{
    first_hit(3,4);
    assert(p.late[0].left==4 && p.admissionScore[0]==1);
    p.observeLate(0,9,false,0,true);
    assert(p.lateReturn==1 && p.lateCharged==0 && p.admissionScore[0]==1);
    first_hit(4,4);
    p.observeLate(0,9,false,0,true);
    assert(p.lateCharged==1 && p.admissionScore[0]==1);
    first_hit(4,4);
    p.observeLate(0,9,false,3,true);
    assert(p.lateNonDemand==1 && p.lateCharged==1 && p.admissionScore[0]==2);
    first_hit(4,4);
    for(int i=0;i<4;++i) p.observeLate(0,44,false,0,true);
    p.observeLate(0,9,false,0,true);
    assert(p.lateExpired==1 && p.lateCharged==1 && p.admissionScore[0]==3);
    p.discord[0]={9,5,7,1,0,4};
    ++p.discordOpened;
    p.observeDisagreement(0,1,17,false,0,true);
    assert(p.lossRetained==1 && p.late[0].left==0);
    puts("Positive enrollment, audit, charge, nondemand return, expiry, and censor exclusion passed.");
}
