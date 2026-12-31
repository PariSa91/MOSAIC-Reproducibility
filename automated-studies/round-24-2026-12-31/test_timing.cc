#include "policy.cc"
int main(){
 p.raceMode=9;
 typed_timing(160,4,true);
 for(int i=0;i<4;i++)p.voteBlock(0,1,true);
 for(int i=0;i<4;i++)p.voteBlock(0,-1,false);
 assert(p.creditBlocks[0].permit);
 p.raceMode=10;
 for(int i=0;i<4;i++)p.voteBlock(1,1,true);
 for(int i=0;i<4;i++)p.voteBlock(1,-1,false);
 assert(!p.creditBlocks[1].permit);
 assert(p.timedService==1280 && p.timedIsolated==32 && p.blockCostExtra==8);
 p.raceWrites=p.blockUpdates;
}
