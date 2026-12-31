#include "policy.cc"

int main(){
 p.raceMode=7;
 for(int n=0;n<5;n++)p.voteBlock(2,1);
 for(int n=0;n<2;n++)p.voteBlock(2,-1);
 assert(!p.creditBlocks[2].permit && p.creditBlocks[2].labels==7);
 p.voteBlock(2,1);
 assert(p.creditBlocks[2].permit && p.creditBlocks[2].labels==0);
 for(int n=0;n<5;n++)p.voteBlock(2,1);
 for(int n=0;n<3;n++)p.voteBlock(2,-1);
 assert(!p.creditBlocks[2].permit);
 assert(!p.creditBlocks[3].permit && p.blockChanged==2);
 p.raceMode=0; // This unit fixture directly injects votes, not native events.
}
