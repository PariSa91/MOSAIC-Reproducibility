from pathlib import Path
root=Path(__file__).resolve().parent
source=(root/'parent.cc').read_text()
def transform(old,new):
    global source
    assert source.count(old)==1,old
    source=source.replace(old,new)
transform(' U leaderChanges=0, admittedChanges=0;', ''' U leaderChanges=0, admittedChanges=0;
 unsigned finalMargin=0;
 int draftShadow=-1;
 bool draftProjectedChange=false, draftFinalAdmit=false;
 U projectedFinalChanges=0, actualFinalChanges=0, sameLeaderDifferentFinal=0, changedLeaderSameFinal=0;''')
transform('  assert(requireIncumbentEvidence<=1);','''  assert(requireIncumbentEvidence<=1);
  if(const char* x=getenv("FINAL_MARGIN"))finalMargin=strtoul(x,nullptr,10);
  assert(finalMargin==0||finalMargin==3072);''')
transform(' int pick(unsigned i){', ''' // Non-mutating projection of the two downstream operators under the fixed experiment.
 int projectFinal(Set& s,int leader,int* scores) {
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
  if((dirty>>nominee&1) && occupancy>=12){
   int clean=-1;
   for(int j=0;j<16;j++)
    if(!(dirty>>j&1)&&(clean<0||better(j,clean,s,scores)))clean=j;
   const int price=scale*(int(occupancy)-12)/24;
   if(clean>=0 && std::max(0,scores[nominee]-scores[clean])<=std::max(0,price))nominee=clean;
  }
  return nominee;
 }
 int pick(unsigned i){''')
transform('  if(C==3){\n   int r=-1,x=s.line[b].key;', '''  assert(gate==4 && trialMode==0);
  draftShadow=projectFinal(s,incumbent,baseline);
  const int projected=projectFinal(s,b,scores);
  draftProjectedChange=projected!=draftShadow;
  draftFinalAdmit=draftProjectedChange;
  if(finalMargin && draftProjectedChange){
   const Line &line=s.line[draftShadow];
   const unsigned key=lifeIndex(line.key,lifeBucket(s.fills-line.born+2));
   const int gap=std::max(0,baseline[draftShadow]-baseline[projected]);
   draftFinalAdmit=gap<=int(finalMargin) && (!requireIncumbentEvidence || evidenceReady(key));
  }
  if(finalMargin && !draftFinalAdmit){
   std::copy(std::begin(baseline),std::end(baseline),std::begin(scores));
   b=incumbent;
  }
  const int expectedFinal=finalMargin && !draftFinalAdmit?draftShadow:projected;
  if(C==3){
   int r=-1,x=s.line[b].key;''')
transform('  ++choices;changed+=a!=b;choice=b;draft={};if(!N)return b;', '''  assert(b==expectedFinal);
  ++choices;changed+=a!=b;choice=b;draft={};if(!N)return b;''')
transform('   p.admittedChanges+=p.draftAdmitChange;', '''   p.admittedChanges+=p.draftAdmitChange;
   const bool finalChanged=w!=p.draftShadow;
   assert(!p.finalMargin||finalChanged==p.draftFinalAdmit);
   p.projectedFinalChanges+=p.draftProjectedChange;
   p.actualFinalChanges+=finalChanged;
   p.sameLeaderDifferentFinal+=!p.draftLeaderChange && finalChanged;
   p.changedLeaderSameFinal+=p.draftLeaderChange && !finalChanged;''')
transform(' U live=0;for(auto& set:p.gt)', ''' fprintf(stderr,"Round14 finalMargin=%u projectedFinalChanges=%llu actualFinalChanges=%llu sameLeaderDifferentFinal=%llu changedLeaderSameFinal=%llu\\n",p.finalMargin,p.projectedFinalChanges,p.actualFinalChanges,p.sameLeaderDifferentFinal,p.changedLeaderSameFinal);
 U live=0;for(auto& set:p.gt)''')
(root/'policy.cc').write_text(source)
