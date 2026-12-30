from pathlib import Path
import sys

D=Path(__file__).resolve().parent
source=Path(sys.argv[1]) if len(sys.argv)>1 else D.parent/"round18/policy.cc"
s=source.read_text()
def add(anchor, text):
    global s
    assert s.count(anchor)==1,anchor
    s=s.replace(anchor, text+anchor)

add("struct Policy{", """struct ReuseRace {
 U victim=0, retained=0;
 unsigned char way=0, action=0, context=0, left=0;
};
""")
add(" U lossIdentity=", """ unsigned raceMode=0, raceMargin=0, raceHorizon=16;
 ReuseRace races[512]{};
 signed char raceCredit[8]{};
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
  ReuseRace& ticket=races[set];
  if(ticket.left){++raceSkipped;return;}
  unsigned kept=use?raceRival:static_cast<unsigned>(raceRival);
  // After a switch raceRival names the original nominee, otherwise the challenger.
  assert(kept!=static_cast<unsigned>(way));
  const auto& line=sets[set].line;
  ticket={line[way].tag,line[kept].tag,static_cast<unsigned char>(kept),
          static_cast<unsigned char>(use),static_cast<unsigned char>(raceContext),
          static_cast<unsigned char>(raceHorizon)};
  ++raceOpened;
 }
 void observeRace(unsigned set,int way,U tag,bool hit,unsigned type,bool full){
  auto& t=races[set];
  if(!t.left)return;
  int result=0;
  if(type<2 && !hit && tag==t.victim){++raceVictim;result=1;}
  if(type<2 && hit && way==t.way && tag==t.retained){++raceRetained;result=-1;}
  if(result){
   if(raceMode==3 || raceMode==4 || (raceMode==5 && result>0)){
    const int context=raceMode==3?0:t.context;
    auto& score=raceCredit[context];
    score=std::clamp(int(score)+(t.action?-result:result),-7,7);
    ++raceWrites;
   }
   t.left=0;
  }else if(!hit && (way==t.way || tag==t.victim)){
   ++raceCensor;t.left=0;
  }else if(full && !--t.left)++raceExpire;
 }

""")
s=s.replace("unsigned kept=use?raceRival:static_cast<unsigned>(raceRival);","const unsigned kept=static_cast<unsigned>(raceRival);")
add('  if(const char* x=getenv("EVIDENCE_MODE"))',"""  if(const char* x=getenv("RACE_MODE"))raceMode=strtoul(x,nullptr,10);
  if(const char* x=getenv("RACE_MARGIN"))raceMargin=strtoul(x,nullptr,10);
  assert(raceMode<=6);
  assert(raceMargin==0||raceMargin==768||raceMargin==3072);
  assert(bool(raceMode)==bool(raceMargin));
""")
add("  ++choices;changed+=", """  raceRival=-1;raceAction=0;
  if(raceMode){
   int oldest=0;
   for(int j=1;j<16;j++)if(s.line[j].last<s.line[oldest].last)oldest=j;
   if(oldest!=b && std::max(0,scores[b]-scores[oldest])<=int(raceMargin)){
    assert(!pairAdmission && !finalMargin && !trialMode);
    raceContext=((dirty>>b)&1)|(((dirty>>oldest)&1)<<1)|(occupancy>=12?4:0);
    const bool probe=raceMode>=2 && raceMode<=5 &&
       mix64(lifeSeed^((U(i)+1)*0x9e3779b97f4a7c15ULL)^s.fills)%ProbeModulus==0;
    raceProbes+=probe;
    raceAction=raceMode==6 || probe || (raceMode>=3 && raceMode<=5 &&
             raceCredit[raceMode==3?0:raceContext]>=2);
    raceRival=raceAction?b:oldest;
    if(raceAction)b=oldest;
    pending.chosen=b;
   }
  }
""")
add(" if(p.lateMode)p.observeLate", " if(p.raceMode)p.observeRace(i,w,addr>>6,hit,type,full);\n")
add("   p.leaderChanges+=", "   if(p.raceMode)p.openRace(i,w);\n")
# Round 14 final-admission telemetry is defined for the inherited operator.
s=s.replace("const bool finalChanged=w!=p.draftShadow;", "const bool finalChanged=(p.raceAction?p.raceRival:w)!=p.draftShadow;")
# Preserve price telemetry for the inherited actual choice prior to the new layer.
s=s.replace("bool use=d.chosen!=d.parent;", "bool use=(p.raceAction?p.raceRival:d.chosen)!=d.parent;")
add(' U lateLive=0;',""" U raceLive=0;for(auto& t:p.races)raceLive+=t.left!=0;
 assert(p.raceOffers==p.raceOpened+p.raceSkipped);
 assert(p.raceOpened==p.raceVictim+p.raceRetained+p.raceCensor+p.raceExpire+raceLive);
 fprintf(stderr,"Round19 raceMode=%u raceMargin=%u raceOffers=%llu raceChanges=%llu raceProbes=%llu raceOpened=%llu raceSkipped=%llu raceVictim=%llu raceRetained=%llu raceCensor=%llu raceExpire=%llu raceWrites=%llu raceLive=%llu raceBytes=%zu\\n",p.raceMode,p.raceMargin,p.raceOffers,p.raceChanges,p.raceProbes,p.raceOpened,p.raceSkipped,p.raceVictim,p.raceRetained,p.raceCensor,p.raceExpire,p.raceWrites,raceLive,sizeof(p.races)+sizeof(p.raceCredit));
""")
(D/"policy.cc").write_text(s)
