from pathlib import Path
root=Path(__file__).resolve().parent
source=(root/'parent.cc').read_text()

def change(old,new):
    global source
    assert source.count(old)==1,old
    source=source.replace(old,new)

change(' unsigned evidenceMode=0, expiryFills=0;', ''' unsigned evidenceMode=0, expiryFills=0, adjustmentCap=0;
 U clippedCandidates=0, clippedCommittedVictims=0;
 int boundAdjustment(int score)const {
  if(!adjustmentCap)return score;
  const int limit=int(adjustmentCap);
  return std::clamp(score,-limit,limit);
 }''')
change(' int lifePenalty(unsigned i,const Line &l)const{',' int rawLifePenalty(unsigned i,const Line &l)const{')
change('  assert(evidenceMode<=2);','''  assert(evidenceMode<=2);
  if(const char* x=getenv("ADJUSTMENT_CAP"))adjustmentCap=strtoul(x,nullptr,10);
  assert(adjustmentCap==0 || adjustmentCap==256 || adjustmentCap==1024 || adjustmentCap==4096);''')
change('   normal[j]=r*96-91*4*u;scores[j]=r*96-91*mix-lifePenalty(i,l);','''   const int raw=rawLifePenalty(i,l), adjustment=boundAdjustment(raw);
   clippedCandidates+=raw!=adjustment;
   normal[j]=r*96-91*4*u;scores[j]=r*96-91*mix-adjustment;''')
change('   ++p.lifePredict;p.lifeNonneutral+=p.lifePenalty(i,p.sets[i].line[w])!=0;p.lifeClose(i);}', '''   const int raw=p.rawLifePenalty(i,p.sets[i].line[w]), effective=p.boundAdjustment(raw);
   ++p.lifePredict;p.lifeNonneutral+=effective!=0;
   p.clippedCommittedVictims+=raw!=effective;
   p.lifeClose(i);
  }''')
change(' U live=0;for(auto& set:p.gt)', ''' fprintf(stderr,"Round12 adjustmentCap=%u clippedCandidates=%llu clippedCommittedVictims=%llu capBytes=%zu\\n",p.adjustmentCap,p.clippedCandidates,p.clippedCommittedVictims,sizeof(p.adjustmentCap));
 U live=0;for(auto& set:p.gt)''')
(root/'policy.cc').write_text(source)
