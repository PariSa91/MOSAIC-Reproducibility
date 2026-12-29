#include "policy.cc"
int main(){
 auto& s=p.sets[0];
 s.line[3].tag=9;s.line[3].born=7;p.pairAdmission=2;
 assert(p.pairContext(s.line[3],767)==0);
 p.occupancy=12;
 assert(p.pairContext(s.line[3],768)==3);
 auto& t=p.discord[0];
 const Disagreement example{10,9,7,3,3,4};
 t=example;p.observeDisagreement(0,3,9,true,0,false);
 assert(!t.left&&p.discordGood==1&&p.admissionScore[3]==1);
 t=example;p.observeDisagreement(0,5,10,false,0,true);
 assert(!t.left&&p.discordBad==1&&p.admissionScore[3]==0);
 t=example;p.observeDisagreement(0,5,10,false,3,true);
 assert(!t.left&&p.discordCensored==1&&p.admissionScore[3]==0);
 t=example;p.observeDisagreement(0,3,99,false,0,true);
 assert(!t.left&&p.discordCensored==2);
 t=example; s.line[3].born=8;
 p.observeDisagreement(0,3,9,true,0,false);
 assert(!t.left&&p.discordCensored==3);
 s.line[3].born=7;t=example;
 for(int k=0;k<4;++k)p.observeDisagreement(0,5,99,false,0,true);
 assert(!t.left&&p.discordExpired==1);
 t=example;p.pairUpdatesEnabled=0;
 p.observeDisagreement(0,5,10,false,0,true);
 assert(!t.left&&p.discordBad==2&&p.admissionScore[3]==0);
 p.discordOpened=7;
 puts("Disagreement context, winner sign, validity, callback type, expiry, and no-update behavior passed.");
}
