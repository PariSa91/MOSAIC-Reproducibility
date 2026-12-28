#include "policy.cc"
int main(){
 p.init("00000010",'x');p.lifeMode=3;p.lifeWeight=64;
 auto &s=p.sets[0];s.fills=16;
 for(int j=0;j<16;j++)s.line[j]=Line{static_cast<U>(j+1),1,1,0,0,j};
 while((p.mix64(p.lifeSeed ^ s.fills)&3)!=0)++p.lifeSeed;
 p.lifeHit[0][0]=true;
 p.lifeClose(0);
 assert(p.lifeObservations==16&&p.lifePositives==1&&p.lifeUpdates==16&&p.lifeSampled==1);
 assert(p.life[p.lifeIndex(0,3)]==136&&p.life[p.lifeIndex(1,3)]==120);
 assert(!p.lifeHit[0][0]&&p.lifePenalty(0,s.line[0])==512);
 p.lifeMode=0;assert(p.lifePenalty(0,s.line[0])==0);
}
