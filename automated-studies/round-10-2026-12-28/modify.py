from pathlib import Path

d = Path(__file__).resolve().parent
s = (d/'parent.cc').read_text()

def replace(old, new):
    global s
    assert s.count(old) == 1, old
    s = s.replace(old, new)

replace(' uint8_t life[2048];', ''' unsigned evidenceMode=0;
 uint8_t exposures[2048]{}, positives[2048]{}, pooledAge[4]{128,128,128,128};
 U evidenceAccept=0,evidenceReject=0;
 uint8_t life[2048];''')
replace('    auto &v=life[lifeIndex(l.key,bin)];int target=lifeHit[i][j]?255:0;', '''    unsigned index=lifeIndex(l.key,bin);
    auto &v=life[index];int target=lifeHit[i][j]?255:0;
    if(evidenceMode){
     if(exposures[index]<255)++exposures[index];
     if(target && positives[index]<255)++positives[index];
     int delta=target-int(pooledAge[bin]);
     int adjustment=(std::abs(delta)+15)/16;
     pooledAge[bin]=uint8_t(int(pooledAge[bin])+(delta<0?-adjustment:adjustment));
    }''')
replace('  return int(lifeWeight)*(int(life[lifeIndex(l.key,bin)])-128);','''  unsigned index=lifeIndex(l.key,bin);
  if(evidenceMode && (exposures[index]<32 || positives[index]<4))return 0;
  int center=evidenceMode==2?pooledAge[bin]:128;
  return int(lifeWeight)*(int(life[index])-center);''')
replace('  if(const char* x=getenv("LIFE_MODE"))','''  if(const char* x=getenv("EVIDENCE_MODE"))evidenceMode=atoi(x);
  assert(evidenceMode<=2);
  if(const char* x=getenv("LIFE_MODE"))''')
replace('if(full){++p.lifePredict;', '''if(full){
   if(p.evidenceMode){
    auto& set=p.sets[i];auto& line=set.line[w];
    unsigned index=p.lifeIndex(line.key,p.lifeBucket(set.fills-line.born+2));
    bool eligible=p.exposures[index]>=32 && p.positives[index]>=4;
    p.evidenceAccept+=eligible;p.evidenceReject+=!eligible;
   }
   ++p.lifePredict;''')
replace(' U live=0;for(auto& set:p.gt)', ''' fprintf(stderr,"Round10 evidenceMode=%u evidenceAccept=%llu evidenceReject=%llu evidenceBytes=%zu\\n",p.evidenceMode,p.evidenceAccept,p.evidenceReject,sizeof(p.exposures)+sizeof(p.positives)+sizeof(p.pooledAge));
 U live=0;for(auto& set:p.gt)''')
(d/'policy.cc').write_text(s)
