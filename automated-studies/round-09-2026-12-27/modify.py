from pathlib import Path
s=Path('parent.cc').read_text()
def repl(a,b):
 global s
 assert s.count(a)==1, a
 s=s.replace(a,b)
repl(' int gate=0, scale=3000, incoming=0;', ''' // R9: resident interval reuse model. No speculative updates.
 unsigned lifeMode=0, lifeWeight=0; U lifeSeed=910013;
 uint8_t life[2048]; bool lifeHit[512][16]{};
 U lifeIntervals=0, lifeSampled=0, lifeObservations=0, lifePositives=0, lifeUpdates=0, lifePredict=0, lifeNonneutral=0;
 U lifeByAge[4]{}, lifePositiveAge[4]{};
 static unsigned lifeBucket(U age){return age<=1?0:age<=3?1:age<=7?2:3;}
 unsigned lifeIndex(unsigned key,unsigned bin)const{return lifeMode==1?key:lifeMode==2?bin:4*key+bin;}
 void lifeClose(unsigned i){
  if(!lifeMode)return;
  auto &s=sets[i];++lifeIntervals;
  bool sample=(mix64(lifeSeed ^ (U(i)*0x9e3779b97f4a7c15ULL) ^ s.fills)&3)==0;
  lifeSampled+=sample;
  for(unsigned j=0;j<16;j++){
   if(sample){
    const Line &l=s.line[j];assert(l.last && s.fills>=l.born);
    unsigned bin=lifeBucket(s.fills-l.born+1);
    auto &v=life[lifeIndex(l.key,bin)];int target=lifeHit[i][j]?255:0;
    int d=target-int(v),step=(std::abs(d)+15)/16;
    if(d){v=uint8_t(int(v)+(d>0?step:-step));++lifeUpdates;}
    ++lifeObservations;lifePositives+=lifeHit[i][j];++lifeByAge[bin];lifePositiveAge[bin]+=lifeHit[i][j];
   }
   lifeHit[i][j]=false;
  }
 }
 int lifePenalty(unsigned i,const Line &l)const{
  if(!lifeMode)return 0;
  auto &s=sets[i]; unsigned bin=lifeBucket(s.fills-l.born+2);
  return int(lifeWeight)*(int(life[lifeIndex(l.key,bin)])-128);
 }
 int gate=0, scale=3000, incoming=0;''')
repl('  assert(strlen(id)==8);','''  assert(strlen(id)==8);
  if(const char* x=getenv("LIFE_MODE"))lifeMode=atoi(x);
  if(const char* x=getenv("LIFE_WEIGHT"))lifeWeight=atoi(x);
  if(const char* x=getenv("LIFE_SEED"))lifeSeed=strtoull(x,nullptr,10);
  assert(lifeMode<=3 && (lifeWeight==0||lifeWeight==16||lifeWeight==64));
  std::fill(std::begin(life),std::end(life),uint8_t(128));''')
repl('normal[j]=r*96-91*4*u;scores[j]=r*96-91*mix;', 'normal[j]=r*96-91*4*u;scores[j]=r*96-91*mix-lifePenalty(i,l);')
# counters for prediction only on actual committed full fills, not pick
repl('bool hadTrial=p.trial.left!=0;','''bool hadTrial=p.trial.left!=0;
 if(p.lifeMode){
  if(hit && type<2)p.lifeHit[i][w]=true;
  if(full){++p.lifePredict;p.lifeNonneutral+=p.lifePenalty(i,p.sets[i].line[w])!=0;p.lifeClose(i);}
 }''')
repl('  p.pending={};','  p.pending={}; if(p.lifeMode)p.lifeHit[i][w]=false;')
repl(' U live=0;for(auto& set:p.gt)',''' fprintf(stderr,"Round09 lifeMode=%u lifeWeight=%u lifeSeed=%llu lifeIntervals=%llu lifeSampled=%llu lifeObservations=%llu lifePositives=%llu lifeUpdates=%llu lifePredict=%llu lifeNonneutral=%llu bytes=%zu\\n",p.lifeMode,p.lifeWeight,p.lifeSeed,p.lifeIntervals,p.lifeSampled,p.lifeObservations,p.lifePositives,p.lifeUpdates,p.lifePredict,p.lifeNonneutral,sizeof(p));
 for(unsigned i=0;i<4;i++)fprintf(stderr,"Round09 lifeAge%u=%llu lifePositiveAge%u=%llu\\n",i,p.lifeByAge[i],i,p.lifePositiveAge[i]);
 U live=0;for(auto& set:p.gt)''')
Path('policy.cc').write_text(s)
