#include "policy.cc"
int main(){
 p.lateMode=1;p.lateHorizon=16;
 auto& old=p.sets[0].line[1];
 old.tag=5;old.born=7;
 p.discord[0]={9,5,7,1,0,4};
 ++p.discordOpened;
 p.observeDisagreement(0,1,22,false,0,true);
 assert(p.lateOpened==1&&p.lossRetained==1&&p.late[0].left==16);
 p.openLate(0,99);assert(p.lateSuppressed==1&&p.late[0].evicted==9);
 p.observeLate(0,9,false,0,true);
 assert(p.lateReturn==1&&p.lateCharged==0&&p.admissionScore[0]==0);
 p.lateMode=2;
 p.openLate(0,9);p.observeLate(0,9,false,0,true);
 assert(p.lateReturn==2&&p.lateCharged==1&&p.admissionScore[0]==-1);
 p.openLate(0,9);p.observeLate(0,9,false,3,true);
 assert(p.lateNonDemand==1&&p.admissionScore[0]==-1);
 p.lateHorizon=64;p.openLate(0,9);
 for(unsigned n=1;n<64;n++){p.observeLate(0,99,false,0,true);assert(p.late[0].left==64-n);}
 p.observeLate(0,99,false,0,true);
 assert(p.lateExpired==1&&p.late[0].left==0);
 puts("Late return, charge, capacity, reinsertion and expiry passed.");
}
