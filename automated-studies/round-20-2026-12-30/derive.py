from pathlib import Path
import sys
D=Path(__file__).resolve().parent
parent=Path(sys.argv[1]) if len(sys.argv)>1 else D.parent/"round19/policy.cc"
s=parent.read_text()
def replace(a,b):
    global s
    assert s.count(a)==1,a
    s=s.replace(a,b)
replace(" unsigned char way=0, action=0, context=0, left=0;", """ unsigned char way=0, action=0, context=0, left=0;
 bool writebackSeen=false;""")
replace("struct Policy{", """static_assert(sizeof(ReuseRace)==24, "writeback marker must fit existing slot");
struct Policy{""")
replace(" unsigned raceMode=0, raceMargin=0, raceHorizon=16;", """ unsigned raceMode=0, raceMargin=0, raceHorizon=16;
 bool raceCarry=false;
 U raceCarryEvents=0,raceCarryTickets=0,raceCarryLabels=0,raceCarryVictimHits=0,raceCarryWrites=0;""")
replace("  if(type<2 && !hit && tag==t.victim){++raceVictim;result=1;}", """  if(type<2 && (!hit || (raceCarry && t.writebackSeen)) && tag==t.victim){
   ++raceVictim;result=1;
   raceCarryVictimHits+=hit;
  }""")
replace("  if(result){\n   if(raceMode", """  if(result){
   raceCarryLabels+=t.writebackSeen;
   if(raceMode""")
replace("    ++raceWrites;", """    ++raceWrites;
    raceCarryWrites+=t.writebackSeen;""")
replace("  }else if(!hit && (way==t.way || tag==t.victim)){", """  }else if(!hit && raceCarry && tag==t.victim && type==3 && way!=t.way){
   ++raceCarryEvents;
   raceCarryTickets+=!t.writebackSeen;
   t.writebackSeen=true;
   if(full && !--t.left)++raceExpire;
  }else if(!hit && (way==t.way || tag==t.victim)){""")
replace('  assert(raceMode<=6);',"""  if(const char* x=getenv("RACE_CARRY"))raceCarry=atoi(x)!=0;
  if(const char* x=getenv("RACE_DEADLINE"))raceHorizon=strtoul(x,nullptr,10);
  assert(raceHorizon==16||raceHorizon==64);
  assert(!raceCarry||raceMode!=0);
  assert(raceMode<=6);""")
replace(" U lateLive=0;", """ assert(p.raceCarryVictimHits<=p.raceCarryLabels);
 assert(p.raceCarryLabels<=p.raceCarryTickets && p.raceCarryTickets<=p.raceCarryEvents);
 assert(p.raceCarryWrites<=p.raceCarryLabels);
 fprintf(stderr,"Round20 raceCarry=%u raceDeadline=%u raceCarryEvents=%llu raceCarryTickets=%llu raceCarryLabels=%llu raceCarryVictimHits=%llu raceCarryWrites=%llu\\n",p.raceCarry,p.raceHorizon,p.raceCarryEvents,p.raceCarryTickets,p.raceCarryLabels,p.raceCarryVictimHits,p.raceCarryWrites);
 U lateLive=0;""")
(D/"policy.cc").write_text(s)
