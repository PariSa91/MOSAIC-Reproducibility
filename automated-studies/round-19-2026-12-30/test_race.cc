#include "policy.cc"
int main(){
 p.raceMode=4;p.raceMargin=768;
 auto& set=p.sets[0];
 set.line[0].tag=100;set.line[1].tag=200;
 p.raceRival=1;p.raceContext=3;
 p.openRace(0,0);
 p.observeRace(0,2,100,false,0,true);
 assert(p.raceCredit[3]==1 && p.raceVictim==1);
 p.raceRival=0;p.raceAction=1;
 p.openRace(0,1);
 p.observeRace(0,0,100,true,1,false);
 assert(p.raceCredit[3]==2 && p.raceRetained==1);
 p.openRace(0,1);
 p.observeRace(0,2,200,false,3,true);
 assert(p.raceCensor==1 && p.raceCredit[3]==2);
 p.openRace(0,1);
 for(unsigned n=0;n<p.raceHorizon;n++)p.observeRace(0,2,300,false,0,true);
 assert(p.raceExpire==1);
 p.raceMode=5;p.openRace(0,1);
 p.observeRace(0,0,100,true,0,false);
 assert(p.raceCredit[3]==2);
}
