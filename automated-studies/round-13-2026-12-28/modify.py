from pathlib import Path
root=Path(__file__).resolve().parent
source=(root/'parent.cc').read_text()
def transform(old,new):
    global source
    assert source.count(old)==1,old
    source=source.replace(old,new)
transform(' U clippedCandidates=0, clippedCommittedVictims=0;', ''' U clippedCandidates=0, clippedCommittedVictims=0;
 unsigned victimMargin=0, requireIncumbentEvidence=0;
 bool draftLeaderChange=false, draftAdmitChange=false;
 U leaderChanges=0, admittedChanges=0;
 bool admitVictimChange(bool changed,int scoreGap,bool qualified) const {
  return changed && scoreGap<=int(victimMargin) && (!requireIncumbentEvidence || qualified);
 }''')
transform('    if(evidenceMode){','    if(evidenceMode || requireIncumbentEvidence){')
transform('  assert(evidenceMode<=2);','''  assert(evidenceMode<=2);
  if(const char* x=getenv("VICTIM_MARGIN"))victimMargin=strtoul(x,nullptr,10);
  if(const char* x=getenv("INCUMBENT_EVIDENCE"))requireIncumbentEvidence=strtoul(x,nullptr,10);
  assert(victimMargin==0||victimMargin==768||victimMargin==3072);
  assert(requireIncumbentEvidence<=1);''')
transform('  Set& s=sets[i];int normal[16],scores[16],a=0,b=0;', '  Set& s=sets[i];int normal[16],scores[16],baseline[16],a=0,b=0,incumbent=0;')
transform('   normal[j]=r*96-91*4*u;scores[j]=r*96-91*mix-adjustment;', '''   normal[j]=r*96-91*4*u;baseline[j]=r*96-91*mix;
   scores[j]=baseline[j]-adjustment;
   if(better(j,incumbent,s,baseline))incumbent=j;''')
transform('  if(C==3){\n   int r=-1,x=s.line[b].key;', '''  draftLeaderChange=incumbent!=b;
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
  if(C==3){
   int r=-1,x=s.line[b].key;''')
transform('   auto& d=p.pending;assert(d.set==int(i)&&d.chosen==w);++p.commits;', '''   auto& d=p.pending;assert(d.set==int(i)&&d.chosen==w);++p.commits;
   p.leaderChanges+=p.draftLeaderChange;
   p.admittedChanges+=p.draftAdmitChange;''')
transform(' U live=0;for(auto& set:p.gt)', ''' fprintf(stderr,"Round13 victimMargin=%u incumbentEvidence=%u leaderChanges=%llu admittedChanges=%llu\\n",p.victimMargin,p.requireIncumbentEvidence,p.leaderChanges,p.admittedChanges);
 U live=0;for(auto& set:p.gt)''')
(root/'policy.cc').write_text(source)
