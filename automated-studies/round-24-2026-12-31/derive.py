from pathlib import Path
import sys
D=Path(__file__).resolve().parent
s=Path(sys.argv[1]).read_text()
def patch(a,b):
    global s
    assert s.count(a)==1,a
    s=s.replace(a,b)
patch("U blockMissUpdates=0,blockVoteWeight=0;",
"""U blockMissUpdates=0,blockVoteWeight=0,blockCostExtra=0;
 U timedLabels=0,timedService=0,timedIsolated=0;
 U fillService=0,fillIsolated=0;
 bool fillTimed=false;""")
patch("  const unsigned weight=raceMode==8 && miss?3:1;",
"""  unsigned weight=raceMode==8 && miss?3:1;
  if(miss&&fillTimed){
   assert(fillIsolated<=fillService);
   ++timedLabels;
   timedService+=fillService;
   timedIsolated+=fillIsolated;
   if(raceMode==9)weight+=(fillService>=64)+(fillService>=128);
   if(raceMode==10)weight+=(fillIsolated>=32)+(fillIsolated>=64);
  }
  blockCostExtra+=weight-1;""")
patch("if(raceMode==7||raceMode==8){","if(raceMode>=7){")
patch("assert(raceMode<=8);","assert(raceMode<=10);")
patch("||raceMode==7||raceMode==8) &&","||raceMode>=7) &&")
patch("((raceMode==7||raceMode==8) && creditBlocks[raceContext].permit)",
      "(raceMode>=7 && creditBlocks[raceContext].permit)")
patch("if(p.raceMode==7||p.raceMode==8)assert(p.blockUpdates==p.raceWrites);",
"""if(p.raceMode>=7)assert(p.blockUpdates==p.raceWrites);
 assert(p.timedLabels<=p.blockMissUpdates && p.timedIsolated<=p.timedService);
 fprintf(stderr,"Round24 timedLabels=%llu timedService=%llu timedIsolated=%llu blockCostExtra=%llu\\n",p.timedLabels,p.timedService,p.timedIsolated,p.blockCostExtra);""")
patch("assert(p.blockVoteWeight==p.blockUpdates+(p.raceMode==8?2*p.blockMissUpdates:0));",
      "assert(p.blockVoteWeight==p.blockUpdates+p.blockCostExtra);")
patch('extern "C" void typed_touch(','''extern "C" void typed_timing(U service,U isolated,bool valid){
 p.fillService=service;p.fillIsolated=isolated;p.fillTimed=valid;
}
extern "C" void typed_touch(''')
(D/"policy.cc").write_text(s)
