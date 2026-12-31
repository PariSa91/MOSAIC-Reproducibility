from pathlib import Path
import sys
D=Path(__file__).resolve().parent
src=Path(sys.argv[1]) if len(sys.argv)>1 else D.parent/"round22/policy.cc"
s=src.read_text()
def patch(a,b):
    global s
    assert s.count(a)==1,a
    s=s.replace(a,b)
patch("unsigned char labels=0, challenger=0;","unsigned char labels=0, challenger=0, total=0;")
patch("void voteBlock(unsigned context,int direction){",
"""U blockMissUpdates=0,blockVoteWeight=0;
 void voteBlock(unsigned context,int direction,bool miss=false){""")
patch("  block.challenger+=direction==1;",
"""  const unsigned weight=raceMode==8 && miss?3:1;
  blockVoteWeight+=weight;
  blockMissUpdates+=miss;
  block.challenger+=direction==1?weight:0;
  block.total+=weight;""")
patch("const bool permit=block.challenger>=6;","const bool permit=4*block.challenger>=3*block.total;")
patch("block={0,0,permit};","block={0,0,0,permit};")
patch("   if(raceMode==7){\n    voteBlock(t.context,t.action?-result:result);",
"""   if(raceMode==7||raceMode==8){
    voteBlock(t.context,t.action?-result:result,!hit);""")
patch("assert(raceMode<=7);","assert(raceMode<=8);")
patch("||raceMode==7) &&","||raceMode==7||raceMode==8) &&")
patch("(raceMode==7 && creditBlocks[raceContext].permit)","((raceMode==7||raceMode==8) && creditBlocks[raceContext].permit)")
patch("if(p.raceMode==7)assert(p.blockUpdates==p.raceWrites);",
"""if(p.raceMode==7||p.raceMode==8)assert(p.blockUpdates==p.raceWrites);
 assert(p.blockVoteWeight==p.blockUpdates+(p.raceMode==8?2*p.blockMissUpdates:0));
 fprintf(stderr,"Round23 blockMissUpdates=%llu blockVoteWeight=%llu\\n",p.blockMissUpdates,p.blockVoteWeight);""")
(D/"policy.cc").write_text(s)
