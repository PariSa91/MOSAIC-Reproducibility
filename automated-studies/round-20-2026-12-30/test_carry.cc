#include "policy.cc"

int main(){
 p.raceMode=4;p.raceMargin=3072;p.raceCarry=true;
 auto& set=p.sets[0];
 set.line[0].tag=100;set.line[1].tag=200;
 p.raceRival=1;p.raceContext=3;
 p.openRace(0,0);
 p.observeRace(0,2,100,false,3,true);
 assert(p.races[0].left==15 && p.races[0].writebackSeen);
 assert(p.raceCredit[3]==0 && p.raceCarryEvents==1);
 p.observeRace(0,2,100,true,0,false);
 assert(!p.races[0].left && p.raceCredit[3]==1 && p.raceCarryVictimHits==1);
 p.openRace(0,0);
 p.observeRace(0,1,100,false,3,true);
 assert(!p.races[0].left && p.raceCensor==1);
 p.openRace(0,0);
 p.observeRace(0,2,100,false,2,true);
 assert(!p.races[0].left && p.raceCensor==2);
 p.openRace(0,0);
 p.races[0].left=1;
 p.observeRace(0,2,100,false,3,true);
 assert(!p.races[0].left && p.raceExpire==1);
 p.raceCarry=false;
 p.openRace(0,0);
 p.observeRace(0,2,100,false,3,true);
 assert(!p.races[0].left && p.raceCensor==3);
}
