// B S K M H W J, mode M = 0 ordinary, 1 one, 2 three, 3 four.
// Ordinary signature updates and local rank adapted from Round 01.
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
using U=unsigned long long;
struct Line{U tag=0,last=0,born=0;int age=0,hits=0,key=0;};
struct Ticket{U tag;int src,left,n,pending,ways[4],keys[4];};
struct Set{Line line[16];Ticket q[32];U fills=0,lastpc=0;int pressure=0;};
struct Disagreement {
 U evicted=0, retained=0, generation=0;
 unsigned char way=0, context=0, left=0;
};
struct LateTicket {
 U evicted=0;
 unsigned char left=0;
};
struct ReuseRace {
 U victim=0, retained=0;
 unsigned char way=0, action=0, context=0, left=0;
 bool writebackSeen=false;
 bool retainedGone=false;
};
static_assert(sizeof(ReuseRace)==24, "writeback marker must fit existing slot");
struct Policy{
 Set sets[512]{};
 int B,S,K,N,H,W,J,C,ord[512]{},credit[512]{},choice=-1;bool freeze=false;
 U now=0,choices=0,opened=0,resolved=0,multi=0,changed=0,censor=0,expiry=0,lower=0,upper=0,clipped=0,read=0,writes=0,pairVictim=0,pairAlt=0,pairCensor=0,pairExpire=0,transferAbs=0;
 signed char duel[4096]{};
 U tests=0,swaps=0,trained=0,saturated=0;
 bool solo=false;
 int idx(int x,int y){return ((std::min(x,y)*2654435761u)^(std::max(x,y)*40503u))&4095;}
 void learn(int x,int y){
  if(C!=3)return;
  auto& v=duel[idx(x,y)]; int u=v+(x<y?3:-3);v=std::clamp(u,-12,12);++trained;saturated+=(u!=v);
 }
 unsigned char streak[512]{}; U fallback=0; Ticket draft{};
 // R9: resident interval reuse model. No speculative updates.
 unsigned lifeMode=0, lifeWeight=0; U lifeSeed=910013;
 unsigned evidenceMode=0, expiryFills=0, adjustmentCap=0;
 U clippedCandidates=0, clippedCommittedVictims=0;
 unsigned victimMargin=0, requireIncumbentEvidence=0;
 bool draftLeaderChange=false, draftAdmitChange=false;
 U leaderChanges=0, admittedChanges=0;
 unsigned finalMargin=0;
 unsigned pairAdmission=0, pairProbe=16, pairUpdatesEnabled=1;
 unsigned pairHorizon=4;
 unsigned lateHorizon=0, lateMode=0;
 LateTicket late[512]{};
 U lateEligible=0, lateOpened=0, lateSuppressed=0, lateReturn=0;
 U lateNonDemand=0, lateExpired=0, lateCharged=0;
 void openLate(unsigned set,U tag){
  ++lateEligible;
  auto& slot=late[set];
  if(slot.left){++lateSuppressed;return;}
  slot={tag,(unsigned char)lateHorizon};
  ++lateOpened;
 }
 void observeLate(unsigned set,U tag,bool hit,unsigned type,bool full){
  auto& slot=late[set];
  if(!slot.left)return;
  if(tag==slot.evicted){
   assert(!hit);
   if(type<2){
    ++lateReturn;
    if(lateMode==2 || lateMode==4){
     admissionScore[0]=std::max(-7,int(admissionScore[0])-1);
     ++lateCharged;
    }
   }else ++lateNonDemand;
   slot.left=0;
  }else if(full&&!--slot.left)++lateExpired;
 }

 unsigned raceMode=0, raceMargin=0, raceHorizon=16;
 bool raceCarry=false;
 unsigned raceChallenger=0;
 U raceChooserChecks=0,raceOldAgreement=0,raceGapRejected=0,raceColdMissing=0;
 int selectRival(unsigned i,int incumbent,int oldest,int* scores){
  if(raceChallenger==0)return oldest;
  auto& s=sets[i];
  int best=-1,cold=-1;
  for(int j=0;j<16;j++){
   if(j==incumbent)continue;
   if(best<0||better(j,best,s,scores))best=j;
   if(!demandSeen[i][j] &&
      (cold<0||better(j,cold,s,scores)))cold=j;
  }
  if(raceChallenger==1)return best;
  raceColdMissing+=cold<0;
  return cold<0?best:cold;
 }
 U raceCarryEvents=0,raceCarryTickets=0,raceCarryLabels=0,raceCarryVictimHits=0,raceCarryWrites=0;
 ReuseRace races[512][2]{};
 unsigned raceSlots=1, raceFollow=0, racePool=0;
 U raceDisplaced=0,raceStaleLabels=0,raceStaleWrites=0,raceStaleAbstain=0,racePoolUpdates=0,racePoolPermit=0;
 signed char followScores[8]{},followGlobal=0;
 unsigned char followSamples[8]{},followGlobalSamples=0;
 bool followPermit(unsigned c) const{
   if(followSamples[c]>=8)return followScores[c]>=6;
   return followGlobalSamples>=16 && followGlobal>=10 && followScores[c]>=0;
 }
 void updateFollow(unsigned c,int direction){
   followScores[c]=std::clamp(int(followScores[c])+direction,-15,15);
   followGlobal=std::clamp(int(followGlobal)+direction,-15,15);
   if(followSamples[c]<255)++followSamples[c];
   if(followGlobalSamples<255)++followGlobalSamples;
   ++racePoolUpdates;
 }

 U raceIdentityReject=0,raceCapacityReject=0,raceSecondOpen=0;
 signed char raceCredit[8]{};
 struct CreditBlock {
  unsigned char labels=0, challenger=0, total=0;
  bool permit=false;
 };
 CreditBlock creditBlocks[8]{};
 U blockUpdates=0, blockResolved=0, blockPermitted=0, blockChanged=0;
 U blockMissUpdates=0,blockVoteWeight=0,blockCostExtra=0;
 U timedLabels=0,timedService=0,timedIsolated=0;
 U fillService=0,fillIsolated=0;
 U fillHead=0, fillHeadOnly=0, headLabels=0, headOnlyLabels=0;
 U headLabelCycles=0, headOnlyLabelCycles=0;
 bool fillTimed=false;
 void voteBlock(unsigned context,int direction,bool miss=false){
  assert(direction==1||direction==-1);
  auto& block=creditBlocks[context];
  ++blockUpdates;
  unsigned weight=raceMode==8 && miss?3:1;
  if(miss&&fillTimed){
   assert(fillIsolated<=fillService);
   ++timedLabels;
   assert(fillHeadOnly<=fillHead && fillHead<=fillService);
   headLabels+=fillHead!=0;
   headOnlyLabels+=fillHeadOnly!=0;
   headLabelCycles+=fillHead;
   headOnlyLabelCycles+=fillHeadOnly;
   if(raceMode==11)weight+=(fillHead>=16)+(fillHead>=64);
   if(raceMode==12)weight+=(fillHeadOnly>=16)+(fillHeadOnly>=64);
   timedService+=fillService;
   timedIsolated+=fillIsolated;
   if(raceMode==9)weight+=(fillService>=64)+(fillService>=128);
   if(raceMode==10)weight+=(fillIsolated>=32)+(fillIsolated>=64);
  }
  blockCostExtra+=weight-1;
  blockVoteWeight+=weight;
  blockMissUpdates+=miss;
  block.challenger+=direction==1?weight:0;
  block.total+=weight;
  if(++block.labels<8)return;
  ++blockResolved;
  const bool permit=4*block.challenger>=3*block.total;
  blockPermitted+=permit;
  blockChanged+=permit!=block.permit;
  block={0,0,0,permit};
 }
 int raceRival=-1;
 unsigned raceContext=0, raceAction=0;
 U raceOffers=0,raceChanges=0,raceProbes=0,raceOpened=0,raceSkipped=0;
 U raceVictim=0,raceRetained=0,raceCensor=0,raceExpire=0,raceWrites=0;
 static constexpr unsigned ProbeModulus=16;

 void openRace(unsigned set,int way){
  if(raceRival<0)return;
  ++raceOffers;
  const bool use=raceAction!=0;
  raceChanges+=use;
  
  const unsigned kept=static_cast<unsigned>(raceRival);
  // After a switch raceRival names the original nominee, otherwise the challenger.
  assert(kept!=static_cast<unsigned>(way));
  const auto& line=sets[set].line;
  ReuseRace* free=nullptr;
  for(unsigned j=0;j<raceSlots;j++){
   auto& t=races[set][j];
   if(!t.left){if(!free)free=&t;continue;}
   if(t.victim==line[way].tag || t.victim==line[kept].tag ||
      t.retained==line[way].tag || t.retained==line[kept].tag){
    ++raceIdentityReject;++raceSkipped;return;
   }
  }
  if(!free){++raceCapacityReject;++raceSkipped;return;}
  raceSecondOpen+=free==&races[set][1];
  *free={line[way].tag,line[kept].tag,static_cast<unsigned char>(kept),
          static_cast<unsigned char>(use),static_cast<unsigned char>(raceContext),
          static_cast<unsigned char>(raceHorizon)};
  ++raceOpened;
 }
 void observeRace(unsigned set,int way,U tag,bool hit,unsigned type,bool full){
  for(unsigned slot=0;slot<raceSlots;slot++){
  auto& t=races[set][slot];
  if(!t.left)continue;
  if(raceFollow){
   bool demand=type<2;
   int result=demand?(tag==t.victim?1:tag==t.retained?-1:0):0;
   if(result){
    raceVictim+=result>0;raceRetained+=result<0;
    const bool stale=t.retainedGone;
    raceStaleLabels+=stale;
    // A later first demand is only a relative-order surrogate once the retained copy is gone.
    if(stale && raceFollow==1){++raceStaleAbstain;}
    else if(raceMode>=7){
     // Discount mode assigns a stale label weight one even when a matching head-load timing is present.
     bool wasTimed=fillTimed;
     if(stale&&raceFollow==3)fillTimed=false;
     const int direction=t.action?-result:result;
     voteBlock(t.context,direction,!hit);
     fillTimed=wasTimed;
     if(racePool)updateFollow(t.context,direction);
     ++raceWrites;raceStaleWrites+=stale;
    }
    t.left=0;continue;
   }
   if(full && way==t.way && !t.retainedGone){t.retainedGone=true;++raceDisplaced;}
   if(!hit && tag==t.victim && type==3 && !t.writebackSeen){
     t.writebackSeen=true;++raceCarryEvents;++raceCarryTickets;
   }
   if(full&&!--t.left)++raceExpire;
   continue;
  }
  int result=0;
  if(type<2 && (!hit || (raceCarry && t.writebackSeen)) && tag==t.victim){
   ++raceVictim;result=1;
   raceCarryVictimHits+=hit;
  }
  if(type<2 && hit && way==t.way && tag==t.retained){++raceRetained;result=-1;}
  if(result){
   raceCarryLabels+=t.writebackSeen;
   if(raceMode>=7){
    voteBlock(t.context,t.action?-result:result,!hit);
    ++raceWrites;
    raceCarryWrites+=t.writebackSeen;
   }
   if(raceMode==3 || raceMode==4 || (raceMode==5 && result>0)){
    const int context=raceMode==3?0:t.context;
    auto& score=raceCredit[context];
    score=std::clamp(int(score)+(t.action?-result:result),-7,7);
    ++raceWrites;
    raceCarryWrites+=t.writebackSeen;
   }
   t.left=0;
  }else if(!hit && raceCarry && tag==t.victim && type==3 && way!=t.way){
   ++raceCarryEvents;
   raceCarryTickets+=!t.writebackSeen;
   t.writebackSeen=true;
   if(full && !--t.left)++raceExpire;
  }else if(!hit && (way==t.way || tag==t.victim)){
   ++raceCensor;t.left=0;
  }else if(full && !--t.left)++raceExpire;
  }
 }

 U lossIdentity=0, lossRetained=0, lossReinsert=0;
 int8_t admissionScore[32]{};
 Disagreement discord[512]{};
 unsigned char discordContext=0;
 bool discordVeto=false, discordProbe=false;
 U discordProposals=0, discordReject=0, discordProbes=0, discordOpened=0;
 U discordSuppressed=0, discordGood=0, discordBad=0, discordCensored=0, discordExpired=0;
 unsigned pairContext(const Line &leader,int gap) const {
  if(pairAdmission==1)return 0;
  unsigned context=(occupancy>=12?2:0)+(gap>=768?1:0);
  if(pairAdmission==3)context+=4*(leader.key&7);
  return context;
 }
 void observeDisagreement(unsigned i,int way,U tag,bool hit,unsigned type,bool full) {
  auto& t=discord[i];
  if(!t.left)return;
  const auto& kept=sets[i].line[t.way];
  if(kept.born!=t.generation||kept.tag!=t.retained){t.left=0;++discordCensored;++lossIdentity;return;}
  int delta=0;
  if(type<2){
   if(!hit&&tag==t.evicted)delta=-1;
   if(hit&&way==t.way&&tag==t.retained)delta=1;
  }
  if(delta){
   discordGood+=delta>0;discordBad+=delta<0;
   if(pairUpdatesEnabled){
    auto& score=admissionScore[t.context];
    score=std::clamp(int(score)+delta,-7,7);
   }
   if(delta>0 && lateMode>=3)openLate(i,t.evicted);
   t.left=0;
  }else if(!hit&&(way==t.way||tag==t.evicted)){
   ++discordCensored;
   if(way==t.way){
    ++lossRetained;
    if(lateMode&&lateMode<=2&&tag!=t.evicted)openLate(i,t.evicted);
   }
   else ++lossReinsert;
   t.left=0;
  }else if(full&&!--t.left){
   ++discordExpired;
  }
 }

 int draftShadow=-1;
 bool draftProjectedChange=false, draftFinalAdmit=false;
 U projectedFinalChanges=0, actualFinalChanges=0, sameLeaderDifferentFinal=0, changedLeaderSameFinal=0;
 bool admitVictimChange(bool changed,int scoreGap,bool qualified) const {
  return changed && scoreGap<=int(victimMargin) && (!requireIncumbentEvidence || qualified);
 }
 int boundAdjustment(int score)const {
  if(!adjustmentCap)return score;
  const int limit=int(adjustmentCap);
  return std::clamp(score,-limit,limit);
 }
 uint32_t evidenceEpoch[2048]{};
 U ageUpdates=0, qualificationExpired=0;
 uint32_t epoch()const{return expiryFills?uint32_t(lifeIntervals/expiryFills):0;}
 unsigned evidenceShift(unsigned index)const {
   return expiryFills?std::min(8u,epoch()-evidenceEpoch[index]):0;
 }
 bool evidenceReady(unsigned index)const {
   unsigned shift=evidenceShift(index);
   return (exposures[index]>>shift)>=32 && (positives[index]>>shift)>=4;
 }
 void ageEvidence(unsigned index) {
   unsigned shift=evidenceShift(index);
   if(!shift)return;
   exposures[index]>>=shift;
   positives[index]>>=shift;
   evidenceEpoch[index]=epoch();
   ++ageUpdates;
 }
 uint8_t exposures[2048]{}, positives[2048]{}, pooledAge[4]{128,128,128,128};
 U evidenceAccept=0,evidenceReject=0;
 uint8_t life[2048]; bool lifeHit[512][16]{};
 U lifeIntervals=0, lifeSampled=0, lifeObservations=0, lifePositives=0, lifeUpdates=0, lifePredict=0, lifeNonneutral=0;
 U lifeByAge[4]{}, lifePositiveAge[4]{};
 static unsigned lifeBucket(U age){return age<=1?0:age<=3?1:age<=7?2:3;}
 unsigned lifeIndex(unsigned key,unsigned bin)const{return lifeMode==1?key:lifeMode==2?bin:4*key+bin;}
 void lifeClose(unsigned i){
  if(!lifeMode)return;
  auto &s=sets[i];++lifeIntervals;
  bool sample=(mix64(lifeSeed ^ (U(i)*0x9e3779b97f4a7c15ULL) ^ s.fills)&3)==0;
  lifeSampled+=sample;
  for(unsigned j=0;j<16;j++){
   if(sample){
    const Line &l=s.line[j];assert(l.last && s.fills>=l.born);
    unsigned bin=lifeBucket(s.fills-l.born+1);
    unsigned index=lifeIndex(l.key,bin);
    auto &v=life[index];int target=lifeHit[i][j]?255:0;
    if(evidenceMode || requireIncumbentEvidence){
     ageEvidence(index);
     if(exposures[index]<255)++exposures[index];
     if(target && positives[index]<255)++positives[index];
     int delta=target-int(pooledAge[bin]);
     int adjustment=(std::abs(delta)+15)/16;
     pooledAge[bin]=uint8_t(int(pooledAge[bin])+(delta<0?-adjustment:adjustment));
    }
    int d=target-int(v),step=(std::abs(d)+15)/16;
    if(d){v=uint8_t(int(v)+(d>0?step:-step));++lifeUpdates;}
    ++lifeObservations;lifePositives+=lifeHit[i][j];++lifeByAge[bin];lifePositiveAge[bin]+=lifeHit[i][j];
   }
   lifeHit[i][j]=false;
  }
 }
 int rawLifePenalty(unsigned i,const Line &l)const{
  if(!lifeMode)return 0;
  auto &s=sets[i]; unsigned bin=lifeBucket(s.fills-l.born+2);
  unsigned index=lifeIndex(l.key,bin);
  if(evidenceMode && !evidenceReady(index))return 0;
  int center=evidenceMode==2?pooledAge[bin]:128;
  return int(lifeWeight)*(int(life[index])-center);
 }
 int gate=0, scale=3000, incoming=0; unsigned dirty=0, occupancy=0;
 unsigned wbMode=1, passive=0;
 int8_t streamBalance[512]{}, ghostCredit[512]{};
 uint8_t epochN[512]{},epochWrites[512]{},epochClass[512]{};
 U ghostTag[512]{};
 uint8_t ghostLeft[512]{}, ghostEpoch[512]{};
 U balanceDemand=0,balanceWrite=0,pressureLow=0,pressureMid=0,pressureHigh=0,filterSkips=0,pressureZero=0;
 U epochComplete=0,ghostOpened=0,ghostSkipped=0,ghostReturn=0,ghostExpire=0,ghostUpdates=0;
 U earlyReturns=0,lateReturns=0,ghostAbstain=0,ghostDecay=0;
 unsigned ghostHorizon() const {return wbMode==15||wbMode==16?32:wbMode>=17?128:8;}
 bool ghostObserveOnly() const {return wbMode==12||wbMode==15||wbMode==17||wbMode==21;}
 int queueThreshold(unsigned i) const {
  if(wbMode<3||ghostObserveOnly())return 12;
  if(wbMode==5)return 24;
  if(wbMode==6)return 6;
  if(wbMode==7)return 0;
  if(wbMode==10)return epochClass[i]==1?6:epochClass[i]==2?24:12;
  if(wbMode>=13)return ghostCredit[i]>=2?24:ghostCredit[i]<=-2?6:12;
  return streamBalance[i]>=3?6:streamBalance[i]<=-3?24:12;
 }
 bool eligibleClean(unsigned i,int j) const {
  return !(dirty>>j&1) && (!(wbMode==2||wbMode==4)||!demandSeen[i][j]);
 }
 void updateBalance(unsigned i,unsigned type,bool hit) {
  if(wbMode!=3&&wbMode!=4&&wbMode!=8&&wbMode!=9&&wbMode!=10)return;
  if(wbMode>=8&&hit)return;
  if(type>=2&&type!=3)return;
  if(type<2)++balanceDemand;else ++balanceWrite;
  if(wbMode==10){
   epochWrites[i]+=type==3;
   if(++epochN[i]==8){epochClass[i]=epochWrites[i]>=4?1:epochWrites[i]<=1?2:0;
     epochN[i]=epochWrites[i]=0;++epochComplete;}
  }else if(type<2){streamBalance[i]=std::max(-7,int(streamBalance[i])-1);}
  else {streamBalance[i]=std::min(7,int(streamBalance[i])+(wbMode==9?3:1));}
 }
 void observeGhost(unsigned i,U tag,bool full,unsigned type){
  if(wbMode<12)return;
  if((wbMode==19||wbMode==20)&&full&&++ghostEpoch[i]==64){
   ghostEpoch[i]=0;if(ghostCredit[i]>0){--ghostCredit[i];++ghostDecay;}
  }
  if(!ghostLeft[i])return;
  const bool returned=type<2 && tag==ghostTag[i];
  if(returned|| (full&&!--ghostLeft[i])){
   const bool early=returned && ghostHorizon()-ghostLeft[i]<8;
   earlyReturns+=early;lateReturns+=returned&&!early;
   ghostLeft[i]=0;
   ghostReturn+=returned;ghostExpire+=!returned;
   if(wbMode==13||wbMode==14){
    int d=returned?(wbMode==14?2:1):-1;
    ghostCredit[i]=std::clamp(int(ghostCredit[i])+d,-4,4);++ghostUpdates;
   }else if(!ghostObserveOnly()){
    if(returned&&(wbMode==16||wbMode==18||early)){
     ghostCredit[i]=std::min(4,int(ghostCredit[i])+2);++ghostUpdates;
    }else ++ghostAbstain;
   }
  }
 }
 void openGhost(unsigned i,U tag){
  if(wbMode<12)return;
  if(ghostLeft[i]){++ghostSkipped;return;}
  ghostTag[i]=tag;ghostLeft[i]=ghostHorizon();++ghostOpened;
 }
 struct Pending { int set=-1, parent=-1, alt=-1, chosen=-1, ctx=0; bool eligible=false; } pending;
 int8_t priceCredit[8]{};
 U probe=0, commits=0, committedDirty=0, priceOffers=0, priceAccept=0, priceReject=0, pressureSum=0, pressureBins[4]{}, fullPressure=0, priceCensored=0, regretPlus=0, regretMinus=0, regretUpdates=0, sameNominee=0, noClean=0, noncommitHits=0;
 struct GateTicket { U victim=0, retained=0, generation=0; unsigned char way=0,left=0,ctx=0; int8_t direction=0; };
 GateTicket gt[512][4]{}; unsigned char samplePhase[512]{}; bool demandSeen[512][16]{};
 unsigned horizon=1, sample=1;
 U ticketOpened=0,ticketSkipped=0,ticketOverflow=0,ticketExpired=0,ticketRetainedEvicted=0,ticketReinserted=0,ticketGeneration=0,ticketScans=0,probationNoCold=0;
 // R8: single global randomized intervention, estimates in units of 1/4 queue slots.
 int trialMode=0; U trialSeed=900013;
 struct Trial{U tag=0; unsigned left=0,ctx=0,action=0,sum=0; bool returned=false;} trial;
 struct Estimate { unsigned n=0,q=0,d=0; };
 Estimate opt[8][2]{};
 U trialStart=0,trialEnd=0,trialReturn=0,trialQ=0,trialAdjust=0,trialOverride=0,trialChosen[2]{},trialCompleted[2]{},trialSuppressed=0;
 bool draftTrial=false,draftForced=false;
 static U mix64(U z){ z=(z^(z>>30))*0xbf58476d1ce4e5b9ULL; z=(z^(z>>27))*0x94d049bb133111ebULL; return z^(z>>31); }
 int correction(int ctx)const{
  const auto &x=opt[ctx][0],&y=opt[ctx][1]; // 0=dirty parent; 1=clean alternative
  if(!x.n||!y.n)return 0;
  int delta=0;
  if(trialMode==2||trialMode==4)delta+=25*(int(x.q)-int(y.q));
  if(trialMode==3||trialMode==4)delta+=25*(int(x.d)-int(y.d));
  return std::clamp(delta,-4000,4000);
 }
 void advanceTrial(U tag, unsigned type, bool full){
  if(!trial.left)return;
  if(type<2&&tag==trial.tag)trial.returned=true;
  if(!full)return;
  trial.sum+=std::min(48u,occupancy);
  if(--trial.left)return;
  auto &e=opt[trial.ctx][trial.action];
  unsigned q=(trial.sum+2)/4,d=trial.returned?192:0;
  e.q=e.n?(7*e.q+q+4)/8:q; e.d=e.n?(7*e.d+d+4)/8:d;
  ++e.n;++trialEnd; ++trialCompleted[trial.action];trialReturn+=trial.returned;trialQ+=trial.sum;
 }
 bool adaptive_price() const {return gate==5||gate==6||gate==8;}
 U gateChecks=0,gateOverrides=0,gateResolved=0,gateCensor=0,gateAgainst=0,gateFor=0,dirtyVictims=0,cleanAvailable=0,wbHits=0;

 void init(const char* id,char mode){
  assert(strlen(id)==8);
  if(const char* x=getenv("RACE_MODE"))raceMode=strtoul(x,nullptr,10);
  if(const char* x=getenv("RACE_MARGIN"))raceMargin=strtoul(x,nullptr,10);
  if(const char* x=getenv("RACE_CARRY"))raceCarry=atoi(x)!=0;
  if(const char* x=getenv("RACE_DEADLINE"))raceHorizon=strtoul(x,nullptr,10);
  assert(raceHorizon==16||raceHorizon==64);
  if(const char* x=getenv("RACE_SLOTS"))raceSlots=strtoul(x,nullptr,10);
  assert(raceSlots==1||raceSlots==2);
  if(const char* x=getenv("WB_MODE"))wbMode=strtoul(x,nullptr,10);
  if(const char* x=getenv("RACE_PASSIVE"))passive=strtoul(x,nullptr,10);
  assert(wbMode<=21&&wbMode!=11&&passive<=2);
  if(const char* x=getenv("RACE_FOLLOW"))raceFollow=strtoul(x,nullptr,10);
  if(const char* x=getenv("RACE_POOL"))racePool=strtoul(x,nullptr,10);
  assert(raceFollow<=3 && racePool<=1 && (!racePool||raceFollow>=2));
  assert(!raceCarry||raceMode!=0);
  if(const char* x=getenv("RACE_CHALLENGER"))raceChallenger=strtoul(x,nullptr,10);
  assert(raceChallenger<=2);
  assert(raceMode<=12);
  assert(raceMargin==0||raceMargin==768||raceMargin==3072||raceMargin==6144);
  assert(bool(raceMode)==bool(raceMargin));
  if(const char* x=getenv("EVIDENCE_MODE"))evidenceMode=atoi(x);
  assert(evidenceMode<=2);
  if(const char* x=getenv("VICTIM_MARGIN"))victimMargin=strtoul(x,nullptr,10);
  if(const char* x=getenv("INCUMBENT_EVIDENCE"))requireIncumbentEvidence=strtoul(x,nullptr,10);
  assert(victimMargin==0||victimMargin==768||victimMargin==3072);
  assert(requireIncumbentEvidence<=1);
  if(const char* x=getenv("FINAL_MARGIN"))finalMargin=strtoul(x,nullptr,10);
  assert(finalMargin==0||finalMargin==3072);
  if(const char* x=getenv("PAIR_ADMISSION"))pairAdmission=strtoul(x,nullptr,10);
  if(const char* x=getenv("PAIR_PROBE"))pairProbe=strtoul(x,nullptr,10);
  if(const char* x=getenv("PAIR_UPDATE"))pairUpdatesEnabled=strtoul(x,nullptr,10);
  if(const char* x=getenv("PAIR_HORIZON"))pairHorizon=strtoul(x,nullptr,10);
  if(const char* x=getenv("LATE_HORIZON"))lateHorizon=strtoul(x,nullptr,10);
  if(const char* x=getenv("LATE_MODE"))lateMode=strtoul(x,nullptr,10);
  assert(lateMode<=4);
  assert(lateMode==0||pairAdmission==1);
  assert(lateHorizon==0||lateHorizon==4||lateHorizon==16||lateHorizon==32||lateHorizon==64);
  assert(bool(lateHorizon)==bool(lateMode));
  assert(pairHorizon==4||pairHorizon==8||pairHorizon==16||pairHorizon==64);
  assert(pairAdmission<=3 && (pairProbe==0||pairProbe==16) && pairUpdatesEnabled<=1);

  if(const char* x=getenv("ADJUSTMENT_CAP"))adjustmentCap=strtoul(x,nullptr,10);
  assert(adjustmentCap==0 || adjustmentCap==256 || adjustmentCap==1024 || adjustmentCap==4096);
  if(const char* x=getenv("EXPIRY_FILLS"))expiryFills=strtoul(x,nullptr,10);
  assert(expiryFills==0 || expiryFills==4096 || expiryFills==16384);
  if(const char* x=getenv("LIFE_MODE"))lifeMode=atoi(x);
  if(const char* x=getenv("LIFE_WEIGHT"))lifeWeight=atoi(x);
  if(const char* x=getenv("LIFE_SEED"))lifeSeed=strtoull(x,nullptr,10);
  assert(lifeMode<=3 && (lifeWeight==0||lifeWeight==16||lifeWeight==64));
  std::fill(std::begin(life),std::end(life),uint8_t(128));
 const char* g=getenv("PRICE"); if(g){assert(strlen(g)==2); gate=g[0]-48;scale=g[1]=='0'?3000:9000;assert(gate>=0&&gate<=8);}
 const char* h=getenv("HORIZON");if(h)horizon=atoi(h);assert(horizon==1||horizon==8||horizon==32);
 const char* q=getenv("SAMPLE");if(q)sample=atoi(q);assert(sample==1||sample==4);
 const char* tm=getenv("TRIAL_MODE");if(tm)trialMode=atoi(tm);
 const char* ts=getenv("TRIAL_SEED");if(ts)trialSeed=strtoull(ts,nullptr,10);
 assert(trialMode>=0&&trialMode<=4);assert(!trialMode||gate==4);
 for(unsigned i=0;i<512;i++)samplePhase[i]=i%4;
  B=id[0]-48;S=id[1]-48;K=id[2]-48;N=std::array<int,4>{0,1,3,4}.at(id[3]-48);
  H=std::array<int,4>{1,4,16,32}.at(id[4]-48);W=id[5]-48;J=1+3*(id[6]-48);
  C=id[7]-48;assert(C>=0&&C<=3&&K<=5);if(mode=='s')N=1;
  if(mode=='o')N=0;
  solo=mode=='d';freeze=mode=='z'||solo;assert(B<=2&&S<=2&&K<=5&&W<=2&&J<=7);
 }
 static int fold(U x){x^=x>>32;x^=x>>16;x^=x>>9;return x&511;}
 static bool better(int u,int v,Set& s,int* scores){
  return scores[u]>scores[v]||(scores[u]==scores[v]&&s.line[u].last<s.line[v].last);
 }
 // Non-mutating projection of the two downstream operators under the fixed experiment.
 int projectFinal(unsigned i,Set& s,int leader,int* scores) {
  int nominee=leader;
  if(C==3){
   const int signature=s.line[nominee].key;
   int rival=-1;
   for(int j=0;j<16;j++)
    if(s.line[j].key!=signature&&(rival<0||better(j,rival,s,scores)))rival=j;
   if(rival>=0 && scores[nominee]-scores[rival]<=2880) {
    const int other=s.line[rival].key;
    if((signature<other?1:-1)*duel[idx(signature,other)]>=6)nominee=rival;
   }
  }
  if(wbMode && (dirty>>nominee&1) && int(occupancy)>=queueThreshold(i)){
   int clean=-1;
   for(int j=0;j<16;j++)
    if(eligibleClean(i,j)&&(clean<0||better(j,clean,s,scores)))clean=j;
   const int price=scale*(int(occupancy)-queueThreshold(i))/24;
   if(clean>=0 && std::max(0,scores[nominee]-scores[clean])<=std::max(0,price))nominee=clean;
  }
  return nominee;
 }
 int pick(unsigned i){
  Set& s=sets[i];int normal[16],scores[16],baseline[16],a=0,b=0,incumbent=0;
  for(int j=0;j<16;j++){
   const Line& l=s.line[j];assert(l.last);int r=0;
   if(!B){for(auto& e:s.line)r+=(e.last>l.last);r*=14;}
   else r=B==1?l.age*30:(7+l.age-l.hits)*15; // max 210
   int u=ord[l.key]*12,v=freeze?0:credit[l.key]; // max 36
   int mix=!N?4*u:!S?4*v:W==0?2*(u+v):W==1?u+3*v:4*(l.hits?u:v);
   const int raw=rawLifePenalty(i,l), adjustment=boundAdjustment(raw);
   clippedCandidates+=raw!=adjustment;
   normal[j]=r*96-91*4*u;baseline[j]=r*96-91*mix;
   scores[j]=baseline[j]-adjustment;
   if(better(j,incumbent,s,baseline))incumbent=j;
   if(better(j,a,s,normal))a=j;
   if(better(j,b,s,scores))b=j;
  }
  draftLeaderChange=incumbent!=b;
  draftAdmitChange=draftLeaderChange;
  if(victimMargin){
   const Line &line=s.line[incumbent];
   const unsigned index=lifeIndex(line.key,lifeBucket(s.fills-line.born+2));
   draftAdmitChange=admitVictimChange(draftLeaderChange,baseline[incumbent]-baseline[b],evidenceReady(index));
   if(!draftAdmitChange){
    std::copy(std::begin(baseline),std::end(baseline),std::begin(scores));
    b=incumbent;
   }
  }
  assert(gate==4 && trialMode==0);
  draftShadow=projectFinal(i,s,incumbent,baseline);
  const int projected=projectFinal(i,s,b,scores);
  draftProjectedChange=projected!=draftShadow;
  draftFinalAdmit=draftProjectedChange;
  if(finalMargin && draftProjectedChange){
   const Line &line=s.line[draftShadow];
   const unsigned key=lifeIndex(line.key,lifeBucket(s.fills-line.born+2));
   const int gap=std::max(0,baseline[draftShadow]-baseline[projected]);
   draftFinalAdmit=gap<=int(finalMargin) && (!requireIncumbentEvidence || evidenceReady(key));
  }
  discordVeto=false;discordProbe=false;
  if(pairAdmission && draftProjectedChange){
   const int gap=std::max(0,baseline[draftShadow]-baseline[projected]);
   discordContext=pairContext(s.line[draftShadow],gap);
   const int threshold=pairAdmission==3?-1:-2;
   discordVeto=admissionScore[discordContext]<=threshold;
   discordProbe=discordVeto&&pairProbe&&
    (mix64(lifeSeed^((U(i)+1)*0x9e3779b97f4a7c15ULL)^s.fills)%pairProbe==0);
   draftFinalAdmit=!discordVeto||discordProbe;
  }
  if((finalMargin||pairAdmission) && !draftFinalAdmit){
   std::copy(std::begin(baseline),std::end(baseline),std::begin(scores));
   b=incumbent;
  }
  const int expectedFinal=(finalMargin||pairAdmission) && !draftFinalAdmit?draftShadow:projected;
  if(C==3){
   int r=-1,x=s.line[b].key;
   for(int j=0;j<16;j++) if(s.line[j].key!=x&&(r<0||better(j,r,s,scores)))r=j;
   if(r>=0 && scores[b]-scores[r]<=2880){
    int y=s.line[r].key; ++tests;
    if((x<y?1:-1)*duel[idx(x,y)]>=6){b=r;++swaps;}
   }
  }
  int parent=b, alternative=-1; ++probe;
  int bin=std::min(3,int(occupancy/12));
  int ctx=bin+4*(incoming==3);
  pending={int(i),parent,-1,parent,ctx,false}; draftTrial=false;draftForced=false;
  bool dirtyParent=(dirty>>parent)&1;
  const int threshold=queueThreshold(i);
  if(wbMode>=3){pressureLow+=threshold==6;pressureMid+=threshold==12;pressureHigh+=threshold==24;pressureZero+=threshold==0;}
  bool offer=wbMode && dirtyParent && (gate==1?streak[i]>=8:gate==2||((gate>=3)&&int(occupancy)>=threshold));
  if(offer){
    for(int j=0;j<16;j++)if(!(dirty>>j&1)){
      if(!eligibleClean(i,j)||(gate>=7 && demandSeen[i][j])){++filterSkips;continue;}
      if(alternative<0||((gate==1||gate==3||gate==5||gate>=7)?s.line[j].born>s.line[alternative].born:better(j,alternative,s,scores)))alternative=j;
    }
    if(alternative>=0 && alternative!=parent){
      int margin=std::max(0,scores[parent]-scores[alternative]);
      int price=scale*(int(occupancy)-threshold)/24;
      if(adaptive_price()) price+=500*priceCredit[ctx];
      if(trialMode>=2)price+=correction(ctx);
      bool use=gate<=2||margin<=std::max(0,price);
      // Deterministic selection in probes; all experimental mutation deferred to commit.
      if(trialMode && !trial.left && priceOffers%16==0){
       bool proposed=(mix64(trialSeed+priceOffers*0x9e3779b97f4a7c15ULL)&1)!=0;
       draftTrial=true; draftForced=proposed!=use; use=proposed;
      }
      if(use)b=alternative;
      pending={int(i),parent,alternative,b,ctx,true};
    }
  }
  assert(b==expectedFinal);
  raceRival=-1;raceAction=0;
  if(raceMode){
   int oldest=0;
   for(int j=1;j<16;j++)if(s.line[j].last<s.line[oldest].last)oldest=j;
   ++raceChooserChecks;
   raceOldAgreement+=oldest==b;
   const int rival=selectRival(i,b,oldest,scores);
   const int gap=std::max(0,scores[b]-scores[rival]);
   raceGapRejected+=rival!=b&&gap>int(raceMargin);
   if(rival!=b && gap<=int(raceMargin)){
    assert(!pairAdmission && !finalMargin && !trialMode);
    raceContext=((dirty>>b)&1)|(((dirty>>rival)&1)<<1)|(occupancy>=12?4:0);
    const bool probe=!passive && ((raceMode>=2 && raceMode<=5)||raceMode>=7) &&
       mix64(lifeSeed^((U(i)+1)*0x9e3779b97f4a7c15ULL)^s.fills)%ProbeModulus==0;
    raceProbes+=probe;
    const bool permitted=raceMode>=7 && (racePool?followPermit(raceContext):creditBlocks[raceContext].permit);
    racePoolPermit+=racePool&&permitted;
    raceAction=passive!=2 && (raceMode==6 || probe || (raceMode>=3 && raceMode<=5 &&
             raceCredit[raceMode==3?0:raceContext]>=2) || permitted);
    raceRival=raceAction?b:rival;
    if(raceAction)b=rival;
    pending.chosen=b;
   }
  }
  ++choices;changed+=a!=b;choice=b;draft={};if(!N)return b;
  draft.src=s.line[b].key;draft.tag=s.line[b].tag;
  for(int k=0;k<N;k++){
   int w=-1;
   for(int j=0;j<16;j++){
    int key=s.line[j].key;if(key==draft.src)continue;
    bool seen=false;for(int m=0;m<k;m++)seen|=draft.keys[m]==key;
    if(!seen&&(w<0||better(j,w,s,scores)))w=j;
   }
   if(w<0)break;
   draft.keys[k]=s.line[w].key;draft.ways[k]=w;draft.n++;
  }
  draft.pending=(1<<draft.n)-1;draft.left=H;return b;
 }
 void pay(int k,int d){if(freeze)return;int u=credit[k]+d;credit[k]=std::clamp(u,-36,36);clipped+=credit[k]!=u;++writes;transferAbs+=std::abs(d);}
 void pair_settle(Set& s,U tag,int way,bool hit){
  for(int t=0;t<H;t++){
   auto& r=s.q[t];if(!r.left)continue;read++;
   bool back=tag==r.tag;int payunit=12/r.n;assert(r.n==1||r.n==2||r.n==3||r.n==4);
   if(C==2&&r.left*2<=H)payunit=std::max(1,payunit/2);
   int nsettled=0;
   for(int j=0;j<r.n;j++)if(r.pending>>j&1){
    if(back){learn(r.src,r.keys[j]);pay(r.src,payunit);pay(r.keys[j],-payunit);r.pending^=1<<j;++pairVictim;++nsettled;}
    else if(r.ways[j]==way){
      if(hit){learn(r.keys[j],r.src);pay(r.src,-payunit);pay(r.keys[j],payunit);++pairAlt;++nsettled;}
      else ++pairCensor;
      r.pending^=1<<j;
    }
   }
   multi+=nsettled>1;
   if(!r.pending){r.left=0;++resolved;if(back)++lower;else ++upper;}
   else if(!hit&&!--r.left){++expiry;pairExpire+=__builtin_popcount((unsigned)r.pending);}
  }
 }
 void settle(Set& s,U tag,int way,bool hit){
  if(!N)return;
  if(C){pair_settle(s,tag,way,hit);return;}
  for(int t=0;t<H;t++){
   auto& r=s.q[t];if(!r.left)continue;read++;
   bool back=tag==r.tag;
   if(!back)for(int j=0;j<r.n;j++)if((r.pending>>j&1)&&r.ways[j]==way){
    if(hit)r.pending^=1<<j;
    else {r.left=0;++censor;}
   }
   if(!r.left)continue;
   if(back||!r.pending){
    int mask=back?r.pending:(1<<r.n)-1;int count=__builtin_popcount(mask);assert(count>0&&12%count==0);
    int d=back?12:-12;pay(r.src,d);
    for(int j=0;j<r.n;j++)if(mask>>j&1)pay(r.keys[j],-d/count);
    ++resolved;multi+=count>1;lower+=back;upper+=!back;r.left=0;
   }else if(!hit&&!--r.left)++expiry;
  }
 }
 void touch(unsigned i,int w,U addr,U pc,bool hit){
  Set& s=sets[i];Line& l=s.line[w];U tag=addr>>6;
  streak[i]=hit?(incoming<2?0:streak[i]):std::min(32,1+streak[i]);
  settle(s,tag,w,hit);
  auto bump=[&](int d){int& a=ord[l.key];a=std::clamp(a+d,-3,3);};
  if(hit){
   assert(l.last&&l.tag==tag);
   if(S==1)bump(1);
   if(S==2&&!l.hits)bump(s.fills-l.born<=16?1:-1);
   l.hits=std::min(l.hits+1,7);l.age=0;s.pressure=std::max(0,s.pressure-1);
  }else{
   if(l.last){
    assert(w==choice);
    if(draft.n){auto& r=s.q[s.fills%H];assert(!r.left);r=draft;++opened;}
    if(S&&!l.hits)bump(-1);
   }
   choice=-1;
   U page=addr>>12;
   int key=fold(K==0?pc:K==1?page:K==2?pc*131+page:K==3?pc*131+s.lastpc:K==4?pc*131+(s.pressure>>2)*83:page*131+(s.pressure>>2)*83);
   for(auto& o:s.line)o.age=std::min(7,o.age+1);
   l=Line{tag,0,++s.fills,J,0,key};s.lastpc=pc;s.pressure=std::min(15,s.pressure+1);
  }
  l.last=++now;
 }
} p;
extern "C" void pilot_init(int n,int ways){assert(n==512&&ways==16);p.init(getenv("PROGRAM_ID"),getenv("ROUND_MODE")?getenv("ROUND_MODE")[0]:'x');}
extern "C" int pilot_pick(unsigned i){return p.pick(i);}
static void feedback(unsigned i,int w,U addr,unsigned type,bool fill){
 if(!p.adaptive_price())return;
 auto &s=p.sets[i];U tag=addr>>6;
 for(auto& t:p.gt[i]){
  if(!t.left)continue;
  ++p.ticketScans;
  if(s.line[t.way].born!=t.generation||s.line[t.way].tag!=t.retained){++p.ticketGeneration;t.left=0;continue;}
  int d=0;
  if(type<2){if(tag==t.victim)d=-t.direction;else if(tag==t.retained)d=t.direction;}
  if(d){
   auto& q=p.priceCredit[t.ctx]; int step=(t.ctx%4>=2?2:1);
   q=std::clamp(int(q)+d*step,-7,7); ++p.regretUpdates;p.regretPlus+=d>0;p.regretMinus+=d<0;t.left=0;
  }else if(fill){
   if(w==t.way){++p.ticketRetainedEvicted;t.left=0;}
   else if(tag==t.victim){++p.ticketReinserted;t.left=0;}
   else if(!--t.left)++p.ticketExpired;
  }
 }
}
static void open_ticket(unsigned i,int w,int retain,int ctx,bool use){
 auto& s=p.sets[i];
 unsigned phase=p.samplePhase[i]++;
 if(phase%p.sample){++p.ticketSkipped;return;}
 for(auto& t:p.gt[i])if(!t.left){
  t={s.line[w].tag,s.line[retain].tag,s.line[retain].born,(unsigned char)retain,(unsigned char)p.horizon,(unsigned char)ctx,(int8_t)(use?1:-1)};
  ++p.ticketOpened;return;
 }
 ++p.ticketOverflow;
}
extern "C" int typed_pick(unsigned i,U address,unsigned type,unsigned mask,unsigned q){
 (void)address;p.incoming=type;p.dirty=mask;p.occupancy=q;return p.pick(i);
}
extern "C" void typed_head_timing(U head,U headOnly){
 p.fillHead=head;p.fillHeadOnly=headOnly;
}
extern "C" void typed_timing(U service,U isolated,bool valid){
 p.fillService=service;p.fillIsolated=isolated;p.fillTimed=valid;
}
extern "C" void typed_touch(unsigned i,int w,U addr,U ip,bool hit,unsigned type){
 p.incoming=type;
 bool full=!hit&&p.sets[i].line[w].last;
 p.updateBalance(i,type,hit);
 p.observeGhost(i,addr>>6,full,type);
 if(p.raceMode)p.observeRace(i,w,addr>>6,hit,type,full);
 if(p.lateMode)p.observeLate(i,addr>>6,hit,type,full);
 if(p.pairAdmission)p.observeDisagreement(i,w,addr>>6,hit,type,full);
 bool hadTrial=p.trial.left!=0;
 if(p.lifeMode){
  if(hit && type<2)p.lifeHit[i][w]=true;
  if(full){
   if(p.evidenceMode){
    auto& set=p.sets[i];auto& line=set.line[w];
    unsigned index=p.lifeIndex(line.key,p.lifeBucket(set.fills-line.born+2));
    bool eligible=p.evidenceReady(index);
    p.qualificationExpired+=!eligible && p.exposures[index]>=32 && p.positives[index]>=4;
    p.evidenceAccept+=eligible;p.evidenceReject+=!eligible;
   }
   const int raw=p.rawLifePenalty(i,p.sets[i].line[w]), effective=p.boundAdjustment(raw);
   ++p.lifePredict;p.lifeNonneutral+=effective!=0;
   p.clippedCommittedVictims+=raw!=effective;
   p.lifeClose(i);
  }
 }
 if(p.trialMode)p.advanceTrial(addr>>6,type,full);
 if(hit){feedback(i,w,addr,type,false);if(type<2)p.demandSeen[i][w]=true;if(type==3){++p.wbHits;return;}}
 else{
  feedback(i,w,addr,type,true);p.demandSeen[i][w]=false;
  if(p.sets[i].line[w].last){
   auto& d=p.pending;assert(d.set==int(i)&&d.chosen==w);++p.commits;
   if(p.raceMode)p.openRace(i,w);
   p.leaderChanges+=p.draftLeaderChange;
   p.admittedChanges+=p.draftAdmitChange;
   const bool finalChanged=(p.raceAction?p.raceRival:w)!=p.draftShadow;
   assert(!(p.finalMargin||p.pairAdmission)||finalChanged==p.draftFinalAdmit);
   if(p.pairAdmission && p.draftProjectedChange){
    ++p.discordProposals;
    p.discordReject+=p.discordVeto&&!p.discordProbe;
    p.discordProbes+=p.discordProbe;
    if(finalChanged){
     auto& ticket=p.discord[i];
     if(ticket.left)++p.discordSuppressed;
     else{
      const auto& set=p.sets[i];
      const auto& retained=set.line[p.draftShadow];
      assert(w!=p.draftShadow && retained.last);
      ticket={set.line[w].tag, retained.tag, retained.born,
              (unsigned char)p.draftShadow,p.discordContext,(unsigned char)p.pairHorizon};
      ++p.discordOpened;
     }
    }
   }

   p.projectedFinalChanges+=p.draftProjectedChange;
   p.actualFinalChanges+=finalChanged;
   p.sameLeaderDifferentFinal+=!p.draftLeaderChange && finalChanged;
   p.changedLeaderSameFinal+=p.draftLeaderChange && !finalChanged;
   p.committedDirty+=(p.dirty>>w)&1;p.pressureSum+=p.occupancy;
   ++p.pressureBins[std::min(3u,p.occupancy/12)];p.fullPressure+=p.occupancy>=48;
   if(d.eligible){
    ++p.priceOffers;bool use=(p.raceAction?p.raceRival:d.chosen)!=d.parent;p.priceAccept+=use;p.priceReject+=!use;
    if(use && !p.raceMode)p.openGhost(i,p.sets[i].line[w].tag);
    if(p.trialMode){
     p.trialAdjust+=p.correction(d.ctx)!=0;
     if(p.draftTrial){
      assert(!hadTrial&&!p.trial.left);
      p.trial={p.sets[i].line[w].tag,16,(unsigned)d.ctx,(unsigned)use,0,false};
      ++p.trialStart;++p.trialChosen[use];p.trialOverride+=p.draftForced;
     }else if(hadTrial&&(p.priceOffers-1)%16==0)++p.trialSuppressed;
    }
    if(p.adaptive_price())open_ticket(i,w,use?d.parent:d.alt,d.ctx,use);
   }else{
    bool dirty=(p.dirty>>d.parent)&1;p.sameNominee+=!dirty;p.noClean+=dirty&&p.dirty==65535;p.probationNoCold+=p.gate>=7&&dirty&&p.dirty!=65535&&p.occupancy>=12;
   }
  }
  p.pending={}; if(p.lifeMode)p.lifeHit[i][w]=false;
 }
 p.touch(i,w,addr,ip,hit);
}
extern "C" void pilot_touch(unsigned i,int w,U addr,U ip,bool hit){p.touch(i,w,addr,ip,hit);}
#ifdef TRAIN
struct Rec{uint64_t addr,ip,old,id;uint32_t set,way,kind,op;};
static_assert(sizeof(Rec)==48);
static std::vector<Rec> trace[2];
extern "C" int load(int t,const char* name){
 FILE* f=fopen(name,"rb");assert(f);Rec r;trace[t].clear();int n=0;
 while(fread(&r,sizeof r,1,f)==1){
  if(!r.op)continue;
  assert(r.op<=2&&r.kind<4&&r.set==((r.addr>>6)&511));trace[t].push_back(r);n+=r.kind<2;
 }
 assert(feof(f)&&!ferror(f));fclose(f);return n;
}
extern "C" int replay(int t,const char* id,int off,U* info){
 std::fill_n(reinterpret_cast<unsigned char*>(&p),sizeof(p),0);p.choice=-1;p.init(id,off?char(off):char(120));int hits=0;
 for(auto& r:trace[t]){
  auto& s=p.sets[r.set];int i=0;
  while(i<16&&s.line[i].last&&s.line[i].tag!=(r.addr>>6))++i;
  bool h=i<16&&s.line[i].last;
  if(i==16)i=p.pick(r.set);
  if(!strcmp(id,"00000010"))assert(h==(r.op==2)&&unsigned(i)==r.way);
  hits+=h&&r.kind<2;
  if(!h||r.kind!=3)p.touch(r.set,i,r.addr,r.ip,h);
 }
 U values[]={p.choices,p.opened,p.resolved,p.multi,p.changed,p.censor,p.expiry,p.lower,p.upper,p.clipped,p.read,p.writes,p.pairVictim,p.pairAlt,p.pairCensor,p.pairExpire,p.transferAbs,p.tests,p.swaps,p.trained,p.saturated};std::copy(values,values+21,info);return hits;
}
#else
__attribute__((destructor)) static void report(){
 fprintf(stderr,"Round05 choices=%llu opened=%llu resolved=%llu multi=%llu changed=%llu censored=%llu expired=%llu victimFirst=%llu allFirst=%llu clipped=%llu scans=%llu writes=%llu pairVictim=%llu pairAlt=%llu pairCensor=%llu pairExpire=%llu transferAbs=%llu tests=%llu swaps=%llu trained=%llu saturated=%llu fallback=%llu bytes=%zu\n",p.choices,p.opened,p.resolved,p.multi,p.changed,p.censor,p.expiry,p.lower,p.upper,p.clipped,p.read,p.writes,p.pairVictim,p.pairAlt,p.pairCensor,p.pairExpire,p.transferAbs,p.tests,p.swaps,p.trained,p.saturated,p.fallback,sizeof(p));
 fprintf(stderr,"Round06 probes=%llu commits=%llu committedDirty=%llu offers=%llu accept=%llu reject=%llu pressureSum=%llu q0=%llu q1=%llu q2=%llu q3=%llu fullPressure=%llu regretUpdates=%llu regretPlus=%llu regretMinus=%llu censored=%llu sameNominee=%llu noClean=%llu bytes=%zu\n",p.probe,p.commits,p.committedDirty,p.priceOffers,p.priceAccept,p.priceReject,p.pressureSum,p.pressureBins[0],p.pressureBins[1],p.pressureBins[2],p.pressureBins[3],p.fullPressure,p.regretUpdates,p.regretPlus,p.regretMinus,p.priceCensored,p.sameNominee,p.noClean,sizeof(p));
 for(int c=0;c<8;c++)fprintf(stderr,"Round06 credit%d=%d\n",c,p.priceCredit[c]);
 fprintf(stderr,"Round08 trialMode=%d trialSeed=%llu trialStart=%llu trialEnd=%llu trialLive=%d trialReturn=%llu trialQ=%llu trialAdjust=%llu trialOverride=%llu dirtyTrial=%llu cleanTrial=%llu dirtyComplete=%llu cleanComplete=%llu trialSuppressed=%llu bytes=%zu\n",p.trialMode,p.trialSeed,p.trialStart,p.trialEnd,p.trial.left!=0,p.trialReturn,p.trialQ,p.trialAdjust,p.trialOverride,p.trialChosen[0],p.trialChosen[1],p.trialCompleted[0],p.trialCompleted[1],p.trialSuppressed,sizeof(p));
 for(int c=0;c<8;c++)for(int a=0;a<2;a++)fprintf(stderr,"Round08 n%d_%d=%u q%d_%d=%u d%d_%d=%u\n",c,a,p.opt[c][a].n,c,a,p.opt[c][a].q,c,a,p.opt[c][a].d);
 fprintf(stderr,"Round09 lifeMode=%u lifeWeight=%u lifeSeed=%llu lifeIntervals=%llu lifeSampled=%llu lifeObservations=%llu lifePositives=%llu lifeUpdates=%llu lifePredict=%llu lifeNonneutral=%llu bytes=%zu\n",p.lifeMode,p.lifeWeight,p.lifeSeed,p.lifeIntervals,p.lifeSampled,p.lifeObservations,p.lifePositives,p.lifeUpdates,p.lifePredict,p.lifeNonneutral,sizeof(p));
 for(unsigned i=0;i<4;i++)fprintf(stderr,"Round09 lifeAge%u=%llu lifePositiveAge%u=%llu\n",i,p.lifeByAge[i],i,p.lifePositiveAge[i]);
 fprintf(stderr,"Round10 evidenceMode=%u evidenceAccept=%llu evidenceReject=%llu evidenceBytes=%zu\n",p.evidenceMode,p.evidenceAccept,p.evidenceReject,sizeof(p.exposures)+sizeof(p.positives)+sizeof(p.pooledAge));
 fprintf(stderr,"Round11 expiryFills=%u ageUpdates=%llu qualificationExpired=%llu epochBytes=%zu\n",p.expiryFills,p.ageUpdates,p.qualificationExpired,sizeof(p.evidenceEpoch));
 fprintf(stderr,"Round12 adjustmentCap=%u clippedCandidates=%llu clippedCommittedVictims=%llu capBytes=%zu\n",p.adjustmentCap,p.clippedCandidates,p.clippedCommittedVictims,sizeof(p.adjustmentCap));
 fprintf(stderr,"Round13 victimMargin=%u incumbentEvidence=%u leaderChanges=%llu admittedChanges=%llu\n",p.victimMargin,p.requireIncumbentEvidence,p.leaderChanges,p.admittedChanges);
 fprintf(stderr,"Round14 finalMargin=%u projectedFinalChanges=%llu actualFinalChanges=%llu sameLeaderDifferentFinal=%llu changedLeaderSameFinal=%llu\n",p.finalMargin,p.projectedFinalChanges,p.actualFinalChanges,p.sameLeaderDifferentFinal,p.changedLeaderSameFinal);
 U discordLive=0;for(auto& t:p.discord)discordLive+=t.left>0;
 assert(p.discordOpened==p.discordGood+p.discordBad+p.discordExpired+p.discordCensored+discordLive);
 fprintf(stderr,"Round15 pairAdmission=%u pairProbe=%u pairUpdates=%u discordProposals=%llu discordReject=%llu discordProbes=%llu discordOpened=%llu discordSuppressed=%llu discordGood=%llu discordBad=%llu discordExpired=%llu discordCensored=%llu discordLive=%llu discordBytes=%zu\n",p.pairAdmission,p.pairProbe,p.pairUpdatesEnabled,p.discordProposals,p.discordReject,p.discordProbes,p.discordOpened,p.discordSuppressed,p.discordGood,p.discordBad,p.discordExpired,p.discordCensored,discordLive,sizeof(p.discord)+sizeof(p.admissionScore));
 assert(p.discordCensored==p.lossIdentity+p.lossRetained+p.lossReinsert);
 fprintf(stderr,"Round16 pairHorizon=%u lossIdentity=%llu lossRetained=%llu lossReinsert=%llu\n",p.pairHorizon,p.lossIdentity,p.lossRetained,p.lossReinsert);
 U raceLive=0;for(auto& set:p.races)for(auto& t:set)raceLive+=t.left!=0;
 assert(p.raceOffers==p.raceOpened+p.raceSkipped);
 assert(p.raceStaleWrites+p.raceStaleAbstain<=p.raceStaleLabels);
 if(p.racePool)assert(p.racePoolUpdates==p.raceWrites);
 U ghostLive=0;for(auto x:p.ghostLeft)ghostLive+=x!=0;
 assert(p.ghostOpened==p.ghostReturn+p.ghostExpire+ghostLive);
 assert(p.ghostReturn==p.earlyReturns+p.lateReturns);
 fprintf(stderr,"Round30 earlyReturns=%llu lateReturns=%llu ghostAbstain=%llu ghostDecay=%llu ghostEpochBytes=%zu\n",p.earlyReturns,p.lateReturns,p.ghostAbstain,p.ghostDecay,sizeof(p.ghostEpoch));
 fprintf(stderr,"Round29 pressureZero=%llu epochComplete=%llu ghostOpened=%llu ghostSkipped=%llu ghostReturn=%llu ghostExpire=%llu ghostLive=%llu ghostUpdates=%llu ghostBytes=%zu epochBytes=%zu\n",p.pressureZero,p.epochComplete,p.ghostOpened,p.ghostSkipped,p.ghostReturn,p.ghostExpire,ghostLive,p.ghostUpdates,sizeof(p.ghostTag)+sizeof(p.ghostLeft)+sizeof(p.ghostCredit),sizeof(p.epochN)+sizeof(p.epochWrites)+sizeof(p.epochClass));
 fprintf(stderr,"Round28 wbMode=%u passive=%u balanceDemand=%llu balanceWrite=%llu pressureLow=%llu pressureMid=%llu pressureHigh=%llu filterSkips=%llu streamBalanceBytes=%zu\n",p.wbMode,p.passive,p.balanceDemand,p.balanceWrite,p.pressureLow,p.pressureMid,p.pressureHigh,p.filterSkips,sizeof(p.streamBalance));
 fprintf(stderr,"Round27 raceFollow=%u racePool=%u raceDisplaced=%llu raceStaleLabels=%llu raceStaleWrites=%llu raceStaleAbstain=%llu racePoolUpdates=%llu racePoolPermit=%llu followStateBytes=%zu\n",p.raceFollow,p.racePool,p.raceDisplaced,p.raceStaleLabels,p.raceStaleWrites,p.raceStaleAbstain,p.racePoolUpdates,p.racePoolPermit,sizeof(p.followScores)+sizeof(p.followSamples)+sizeof(p.followGlobal)+sizeof(p.followGlobalSamples));
 assert(p.raceSkipped==p.raceIdentityReject+p.raceCapacityReject);
 fprintf(stderr,"Round26 raceSlots=%u raceIdentityReject=%llu raceCapacityReject=%llu raceSecondOpen=%llu activeTicketBytes=%zu\n",p.raceSlots,p.raceIdentityReject,p.raceCapacityReject,p.raceSecondOpen,p.raceSlots*512*sizeof(ReuseRace));
 assert(p.raceOpened==p.raceVictim+p.raceRetained+p.raceCensor+p.raceExpire+raceLive);
 fprintf(stderr,"Round19 raceMode=%u raceMargin=%u raceOffers=%llu raceChanges=%llu raceProbes=%llu raceOpened=%llu raceSkipped=%llu raceVictim=%llu raceRetained=%llu raceCensor=%llu raceExpire=%llu raceWrites=%llu raceLive=%llu raceBytes=%zu\n",p.raceMode,p.raceMargin,p.raceOffers,p.raceChanges,p.raceProbes,p.raceOpened,p.raceSkipped,p.raceVictim,p.raceRetained,p.raceCensor,p.raceExpire,p.raceWrites,raceLive,sizeof(p.races)+sizeof(p.raceCredit));
 assert(p.raceCarryVictimHits<=p.raceCarryLabels);
 assert(p.raceCarryLabels<=p.raceCarryTickets && p.raceCarryTickets<=p.raceCarryEvents);
 assert(p.raceCarryWrites<=p.raceCarryLabels);
 fprintf(stderr,"Round20 raceCarry=%u raceDeadline=%u raceCarryEvents=%llu raceCarryTickets=%llu raceCarryLabels=%llu raceCarryVictimHits=%llu raceCarryWrites=%llu\n",p.raceCarry,p.raceHorizon,p.raceCarryEvents,p.raceCarryTickets,p.raceCarryLabels,p.raceCarryVictimHits,p.raceCarryWrites);
 assert(p.raceChooserChecks>=p.raceOffers+p.raceGapRejected);
 fprintf(stderr,"Round21 raceChallenger=%u raceChooserChecks=%llu raceOldAgreement=%llu raceGapRejected=%llu raceColdMissing=%llu\n",p.raceChallenger,p.raceChooserChecks,p.raceOldAgreement,p.raceGapRejected,p.raceColdMissing);
 assert(p.blockPermitted<=p.blockResolved && p.blockChanged<=p.blockResolved);
 if(p.raceMode>=7)assert(p.blockUpdates==p.raceWrites);
 assert(p.timedLabels<=p.blockMissUpdates && p.timedIsolated<=p.timedService);
 fprintf(stderr,"Round25 headLabels=%llu headOnlyLabels=%llu headLabelCycles=%llu headOnlyLabelCycles=%llu\n",
         p.headLabels,p.headOnlyLabels,p.headLabelCycles,p.headOnlyLabelCycles);
 fprintf(stderr,"Round24 timedLabels=%llu timedService=%llu timedIsolated=%llu blockCostExtra=%llu\n",p.timedLabels,p.timedService,p.timedIsolated,p.blockCostExtra);
 assert(p.blockVoteWeight==p.blockUpdates+p.blockCostExtra);
 fprintf(stderr,"Round23 blockMissUpdates=%llu blockVoteWeight=%llu\n",p.blockMissUpdates,p.blockVoteWeight);
 fprintf(stderr,"Round22 blockUpdates=%llu blockResolved=%llu blockPermitted=%llu blockChanged=%llu blockBytes=%zu\n",p.blockUpdates,p.blockResolved,p.blockPermitted,p.blockChanged,sizeof(p.creditBlocks));
 U lateLive=0;for(auto& t:p.late)lateLive+=t.left>0;
 assert(p.lateEligible==p.lateOpened+p.lateSuppressed);
 assert(p.lateOpened==p.lateReturn+p.lateNonDemand+p.lateExpired+lateLive);
 fprintf(stderr,"Round17 lateMode=%u lateHorizon=%u lateEligible=%llu lateOpened=%llu lateSuppressed=%llu lateReturn=%llu lateNonDemand=%llu lateExpired=%llu lateLive=%llu lateCharged=%llu lateBytes=%zu\n",p.lateMode,p.lateHorizon,p.lateEligible,p.lateOpened,p.lateSuppressed,p.lateReturn,p.lateNonDemand,p.lateExpired,lateLive,p.lateCharged,sizeof(p.late));
 U live=0;for(auto& set:p.gt)for(auto& t:set)live+=t.left!=0;
 fprintf(stderr,"Round07 ticketOpened=%llu ticketSkipped=%llu ticketOverflow=%llu ticketExpired=%llu ticketRetainedEvicted=%llu ticketReinserted=%llu ticketGeneration=%llu ticketScans=%llu ticketLive=%llu probationNoCold=%llu horizon=%u sample=%u bytes=%zu\n",p.ticketOpened,p.ticketSkipped,p.ticketOverflow,p.ticketExpired,p.ticketRetainedEvicted,p.ticketReinserted,p.ticketGeneration,p.ticketScans,live,p.probationNoCold,p.horizon,p.sample,sizeof(p));
}
#endif
