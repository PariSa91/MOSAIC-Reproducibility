from pathlib import Path
import sys
D=Path(__file__).resolve().parent
parent=Path(sys.argv[1]) if len(sys.argv)>1 else D.parent/"parent21/round21/policy.cc"
s=parent.read_text()
def patch(a,b):
    global s
    assert s.count(a)==1,a
    s=s.replace(a,b)
patch(" signed char raceCredit[8]{};", """ signed char raceCredit[8]{};
 struct CreditBlock {
  unsigned char labels=0, challenger=0;
  bool permit=false;
 };
 CreditBlock creditBlocks[8]{};
 U blockUpdates=0, blockResolved=0, blockPermitted=0, blockChanged=0;
 void voteBlock(unsigned context,int direction){
  assert(direction==1||direction==-1);
  auto& block=creditBlocks[context];
  ++blockUpdates;
  block.challenger+=direction==1;
  if(++block.labels<8)return;
  ++blockResolved;
  const bool permit=block.challenger>=6;
  blockPermitted+=permit;
  blockChanged+=permit!=block.permit;
  block={0,0,permit};
 }""")
patch("   if(raceMode==3 || raceMode==4 || (raceMode==5 && result>0)){", """   if(raceMode==7){
    voteBlock(t.context,t.action?-result:result);
    ++raceWrites;
    raceCarryWrites+=t.writebackSeen;
   }
   if(raceMode==3 || raceMode==4 || (raceMode==5 && result>0)){""")
patch("  assert(raceMode<=6);","  assert(raceMode<=7);")
patch("const bool probe=raceMode>=2 && raceMode<=5 &&",
      "const bool probe=((raceMode>=2 && raceMode<=5)||raceMode==7) &&")
patch("raceCredit[raceMode==3?0:raceContext]>=2);",
      "raceCredit[raceMode==3?0:raceContext]>=2) || (raceMode==7 && creditBlocks[raceContext].permit);")
patch(" U lateLive=0;", """ assert(p.blockPermitted<=p.blockResolved && p.blockChanged<=p.blockResolved);
 if(p.raceMode==7)assert(p.blockUpdates==p.raceWrites);
 fprintf(stderr,"Round22 blockUpdates=%llu blockResolved=%llu blockPermitted=%llu blockChanged=%llu blockBytes=%zu\\n",p.blockUpdates,p.blockResolved,p.blockPermitted,p.blockChanged,sizeof(p.creditBlocks));
 U lateLive=0;""")
(D/"policy.cc").write_text(s)
