#include "policy.cc"

int main(){
 p.raceMode=8;
 for(int i=0;i<3;i++)p.voteBlock(0,1,true);
 for(int i=0;i<4;i++)p.voteBlock(0,-1,false);
 assert(!p.creditBlocks[0].permit);
 p.voteBlock(0,1,true);
 assert(p.creditBlocks[0].permit && p.creditBlocks[0].total==0);
 assert(p.blockMissUpdates==4 && p.blockVoteWeight==16);
 p.raceMode=7;
 for(int i=0;i<4;i++)p.voteBlock(1,1,true);
 for(int i=0;i<4;i++)p.voteBlock(1,-1,false);
 assert(!p.creditBlocks[1].permit && p.blockResolved==2);
 p.raceMode=8;
 // Restore the fixture bookkeeping for the native-event teardown check.
 p.blockMissUpdates=4;
 p.raceWrites=p.blockUpdates;
}
