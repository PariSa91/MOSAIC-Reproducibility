from pathlib import Path

root = Path(__file__).resolve().parent
code = (root.parent / "base14/round14/policy.cc").read_text()

def replace(old, new):
    global code
    assert code.count(old) == 1, old
    code = code.replace(old, new)

replace("struct Policy{", """struct Disagreement {
 U evicted=0, retained=0, generation=0;
 unsigned char way=0, context=0, left=0;
};
struct Policy{""")
replace(" unsigned finalMargin=0;", """ unsigned finalMargin=0;
 unsigned pairAdmission=0, pairProbe=16, pairUpdatesEnabled=1;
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
  if(kept.born!=t.generation||kept.tag!=t.retained){t.left=0;++discordCensored;return;}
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
   t.left=0;
  }else if(!hit&&(way==t.way||tag==t.evicted)){
   ++discordCensored;t.left=0;
  }else if(full&&!--t.left){
   ++discordExpired;
  }
 }
""")
replace("  assert(finalMargin==0||finalMargin==3072);", """  assert(finalMargin==0||finalMargin==3072);
  if(const char* x=getenv("PAIR_ADMISSION"))pairAdmission=strtoul(x,nullptr,10);
  if(const char* x=getenv("PAIR_PROBE"))pairProbe=strtoul(x,nullptr,10);
  if(const char* x=getenv("PAIR_UPDATE"))pairUpdatesEnabled=strtoul(x,nullptr,10);
  assert(pairAdmission<=3 && (pairProbe==0||pairProbe==16) && pairUpdatesEnabled<=1);
  assert(!pairAdmission||(!finalMargin&&!victimMargin));
""".replace("  assert(!pairAdmission||(!finalMargin&&!victimMargin));\n",""))
replace("  if(finalMargin && !draftFinalAdmit){", """  discordVeto=false;discordProbe=false;
  if(pairAdmission && draftProjectedChange){
   const int gap=std::max(0,baseline[draftShadow]-baseline[projected]);
   discordContext=pairContext(s.line[draftShadow],gap);
   const int threshold=pairAdmission==3?-1:-2;
   discordVeto=admissionScore[discordContext]<=threshold;
   discordProbe=discordVeto&&pairProbe&&
    (mix64(lifeSeed^((U(i)+1)*0x9e3779b97f4a7c15ULL)^s.fills)%pairProbe==0);
   draftFinalAdmit=!discordVeto||discordProbe;
  }
  if((finalMargin||pairAdmission) && !draftFinalAdmit){""")
replace("const int expectedFinal=finalMargin && !draftFinalAdmit?draftShadow:projected;",
        "const int expectedFinal=(finalMargin||pairAdmission) && !draftFinalAdmit?draftShadow:projected;")
replace(" bool hadTrial=p.trial.left!=0;", """ if(p.pairAdmission)p.observeDisagreement(i,w,addr>>6,hit,type,full);
 bool hadTrial=p.trial.left!=0;""")
replace("   assert(!p.finalMargin||finalChanged==p.draftFinalAdmit);", """   assert(!(p.finalMargin||p.pairAdmission)||finalChanged==p.draftFinalAdmit);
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
              (unsigned char)p.draftShadow,p.discordContext,4};
      ++p.discordOpened;
     }
    }
   }
""")
replace(' U live=0;for(auto& set:p.gt)', ''' U discordLive=0;for(auto& t:p.discord)discordLive+=t.left>0;
 assert(p.discordOpened==p.discordGood+p.discordBad+p.discordExpired+p.discordCensored+discordLive);
 fprintf(stderr,"Round15 pairAdmission=%u pairProbe=%u pairUpdates=%u discordProposals=%llu discordReject=%llu discordProbes=%llu discordOpened=%llu discordSuppressed=%llu discordGood=%llu discordBad=%llu discordExpired=%llu discordCensored=%llu discordLive=%llu discordBytes=%zu\\n",p.pairAdmission,p.pairProbe,p.pairUpdatesEnabled,p.discordProposals,p.discordReject,p.discordProbes,p.discordOpened,p.discordSuppressed,p.discordGood,p.discordBad,p.discordExpired,p.discordCensored,discordLive,sizeof(p.discord)+sizeof(p.admissionScore));
 U live=0;for(auto& set:p.gt)''')
(root / "policy.cc").write_text(code)
