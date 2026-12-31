#include "policy.cc"

int main(){
 int scores[16]{};
 auto& s=p.sets[0];
 for(int j=0;j<16;j++){
  s.line[j].last=j+1;
  scores[j]=100-j;
 }
 p.raceChallenger=0;assert(p.selectRival(0,0,0,scores)==0);
 p.raceChallenger=1;assert(p.selectRival(0,0,0,scores)==1);
 p.raceChallenger=2;p.demandSeen[0][1]=true;
 assert(p.selectRival(0,0,0,scores)==2);
 for(int j=1;j<16;j++)p.demandSeen[0][j]=true;
 assert(p.selectRival(0,0,0,scores)==1 && p.raceColdMissing==1);
 scores[4]=scores[1];s.line[4].last=1;
 assert(p.selectRival(0,0,0,scores)==4);
}
