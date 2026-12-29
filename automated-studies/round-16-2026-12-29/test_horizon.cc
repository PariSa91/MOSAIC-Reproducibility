#include "policy.cc"
int main(){
 auto& line=p.sets[0].line[1];
 line.tag=5;line.born=7;
 p.pairAdmission=1;
 auto& ticket=p.discord[0];
 for(unsigned h:{4u,8u,16u,64u}){
  ticket={9,5,7,1,0,static_cast<unsigned char>(h)};
  ++p.discordOpened;
  for(unsigned i=1;i<h;i++){
   p.observeDisagreement(0,2,22,false,0,true);
   assert(ticket.left==h-i);
  }
  p.observeDisagreement(0,2,22,false,0,true);
  assert(!ticket.left);
 }
 assert(p.discordExpired==4);
 ticket={9,5,7,1,0,16};++p.discordOpened;
 p.observeDisagreement(0,1,55,false,0,true);assert(!ticket.left&&p.lossRetained==1);
 ticket={9,5,7,1,0,16};++p.discordOpened;
 p.observeDisagreement(0,2,9,false,3,true);assert(!ticket.left&&p.lossReinsert==1);
 ticket={9,5,7,1,0,16};++p.discordOpened;
 ++line.born;
 p.observeDisagreement(0,2,99,false,0,true);assert(!ticket.left&&p.lossIdentity==1);
 puts("Horizon boundaries and three censoring paths passed.");
}
