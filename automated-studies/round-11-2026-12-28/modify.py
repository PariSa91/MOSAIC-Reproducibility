from pathlib import Path
root=Path(__file__).resolve().parent
source=(root/'parent.cc').read_text()
def change(old,new):
    global source
    assert source.count(old)==1,old
    source=source.replace(old,new)

change(' unsigned evidenceMode=0;', ''' unsigned evidenceMode=0, expiryFills=0;
 uint32_t evidenceEpoch[2048]{};
 U ageUpdates=0, qualificationExpired=0;
 uint32_t epoch()const{return expiryFills?uint32_t(lifeIntervals/expiryFills):0;}
 unsigned evidenceShift(unsigned index)const {
   return expiryFills?std::min(8u,epoch()-evidenceEpoch[index]):0;
 }
 bool evidenceReady(unsigned index)const {
   unsigned shift=evidenceShift(index);
   return (exposures[index]>>shift)>=32 && (positives[index]>>shift)>=4;
 }
 void ageEvidence(unsigned index) {
   unsigned shift=evidenceShift(index);
   if(!shift)return;
   exposures[index]>>=shift;
   positives[index]>>=shift;
   evidenceEpoch[index]=epoch();
   ++ageUpdates;
 }''')
change('    if(evidenceMode){','    if(evidenceMode){\n     ageEvidence(index);')
change('if(evidenceMode && (exposures[index]<32 || positives[index]<4))return 0;',
       'if(evidenceMode && !evidenceReady(index))return 0;')
change('  assert(evidenceMode<=2);','''  assert(evidenceMode<=2);
  if(const char* x=getenv("EXPIRY_FILLS"))expiryFills=strtoul(x,nullptr,10);
  assert(expiryFills==0 || expiryFills==4096 || expiryFills==16384);''')
change('    bool eligible=p.exposures[index]>=32 && p.positives[index]>=4;', '''    bool eligible=p.evidenceReady(index);
    p.qualificationExpired+=!eligible && p.exposures[index]>=32 && p.positives[index]>=4;''')
change(' U live=0;for(auto& set:p.gt)', ''' fprintf(stderr,"Round11 expiryFills=%u ageUpdates=%llu qualificationExpired=%llu epochBytes=%zu\\n",p.expiryFills,p.ageUpdates,p.qualificationExpired,sizeof(p.evidenceEpoch));
 U live=0;for(auto& set:p.gt)''')
(root/'policy.cc').write_text(source)
