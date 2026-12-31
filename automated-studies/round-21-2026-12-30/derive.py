from pathlib import Path
import sys
D=Path(__file__).resolve().parent
parent=Path(sys.argv[1]) if len(sys.argv)>1 else D.parent/"round20/policy.cc"
s=parent.read_text()
def replace(a,b):
    global s
    assert s.count(a)==1,a
    s=s.replace(a,b)
replace(" bool raceCarry=false;", """ bool raceCarry=false;
 unsigned raceChallenger=0;
 U raceChooserChecks=0,raceOldAgreement=0,raceGapRejected=0,raceColdMissing=0;
 int selectRival(unsigned i,int incumbent,int oldest,const int* scores){
  if(raceChallenger==0)return oldest;
  auto& s=sets[i];
  int best=-1,cold=-1;
  for(int j=0;j<16;j++){
   if(j==incumbent)continue;
   if(best<0||better(j,best,s,const_cast<int*>(scores)))best=j;
   if(!demandSeen[i][j] &&
      (cold<0||better(j,cold,s,const_cast<int*>(scores))))cold=j;
  }
  if(raceChallenger==1)return best;
  raceColdMissing+=cold<0;
  return cold<0?best:cold;
 }""".replace('const int* scores','int* scores').replace('const_cast<int*>(scores)','scores'))
replace('  assert(raceMode<=6);',"""  if(const char* x=getenv("RACE_CHALLENGER"))raceChallenger=strtoul(x,nullptr,10);
  assert(raceChallenger<=2);
  assert(raceMode<=6);""")
replace("assert(raceMargin==0||raceMargin==768||raceMargin==3072);","assert(raceMargin==0||raceMargin==768||raceMargin==3072||raceMargin==6144);")
a=s.index("    assert(!pairAdmission",s.index("  raceRival=-1;raceAction=0;"))
b=s.index("    pending.chosen=b;",a)
s=s[:a]+s[a:b].replace("oldest","rival")+s[b:]
replace("   if(oldest!=b && std::max(0,scores[b]-scores[oldest])<=int(raceMargin)){",
"""   ++raceChooserChecks;
   raceOldAgreement+=oldest==b;
   const int rival=selectRival(i,b,oldest,scores);
   const int gap=std::max(0,scores[b]-scores[rival]);
   raceGapRejected+=rival!=b&&gap>int(raceMargin);
   if(rival!=b && gap<=int(raceMargin)){""")
replace(" U lateLive=0;", """ assert(p.raceChooserChecks>=p.raceOffers+p.raceGapRejected);
 fprintf(stderr,"Round21 raceChallenger=%u raceChooserChecks=%llu raceOldAgreement=%llu raceGapRejected=%llu raceColdMissing=%llu\\n",p.raceChallenger,p.raceChooserChecks,p.raceOldAgreement,p.raceGapRejected,p.raceColdMissing);
 U lateLive=0;""")
(D/"policy.cc").write_text(s)
