from pathlib import Path
p=Path('policy.cc');s=p.read_text()
def rep(a,b):
 global s
 assert s.count(a)==1,(a,s.count(a));s=s.replace(a,b)
a=s.index(' unsigned wbMode=1, passive=0;')
b=s.index(' struct Pending',a)
s=s[:a]+''' unsigned wbMode=1, passive=0;
 int8_t streamBalance[512]{}, ghostCredit[512]{};
 uint8_t epochN[512]{},epochWrites[512]{},epochClass[512]{};
 U ghostTag[512]{};
 uint8_t ghostLeft[512]{};
 U balanceDemand=0,balanceWrite=0,pressureLow=0,pressureMid=0,pressureHigh=0,filterSkips=0,pressureZero=0;
 U epochComplete=0,ghostOpened=0,ghostSkipped=0,ghostReturn=0,ghostExpire=0,ghostUpdates=0;
 int queueThreshold(unsigned i) const {
  if(wbMode<3||wbMode==12)return 12;
  if(wbMode==5)return 24;
  if(wbMode==6)return 6;
  if(wbMode==7)return 0;
  if(wbMode==10)return epochClass[i]==1?6:epochClass[i]==2?24:12;
  if(wbMode>=13)return ghostCredit[i]>=2?24:ghostCredit[i]<=-2?6:12;
  return streamBalance[i]>=3?6:streamBalance[i]<=-3?24:12;
 }
 bool eligibleClean(unsigned i,int j) const {
  return !(dirty>>j&1) && (!(wbMode==2||wbMode==4)||!demandSeen[i][j]);
 }
 void updateBalance(unsigned i,unsigned type,bool hit) {
  if(wbMode!=3&&wbMode!=4&&wbMode!=8&&wbMode!=9&&wbMode!=10)return;
  if(wbMode>=8&&hit)return;
  if(type>=2&&type!=3)return;
  if(type<2)++balanceDemand;else ++balanceWrite;
  if(wbMode==10){
   epochWrites[i]+=type==3;
   if(++epochN[i]==8){epochClass[i]=epochWrites[i]>=4?1:epochWrites[i]<=1?2:0;
     epochN[i]=epochWrites[i]=0;++epochComplete;}
  }else if(type<2){streamBalance[i]=std::max(-7,int(streamBalance[i])-1);}
  else {streamBalance[i]=std::min(7,int(streamBalance[i])+(wbMode==9?3:1));}
 }
 void observeGhost(unsigned i,U tag,bool full,unsigned type){
  if(wbMode<12||!ghostLeft[i])return;
  const bool returned=type<2 && tag==ghostTag[i];
  if(returned|| (full&&!--ghostLeft[i])){
   ghostLeft[i]=0;
   ghostReturn+=returned;ghostExpire+=!returned;
   if(wbMode>=13){
    int d=returned?(wbMode==14?2:1):-1;
    ghostCredit[i]=std::clamp(int(ghostCredit[i])+d,-4,4);++ghostUpdates;
   }
  }
 }
 void openGhost(unsigned i,U tag){
  if(wbMode<12)return;
  if(ghostLeft[i]){++ghostSkipped;return;}
  ghostTag[i]=tag;ghostLeft[i]=8;++ghostOpened;
 }
'''+s[b:]
rep('assert(wbMode<=4&&passive<=2);','assert(wbMode<=14&&wbMode!=11&&passive<=2);')
rep('if(wbMode>=3){pressureLow+=threshold==6;pressureMid+=threshold==12;pressureHigh+=threshold==24;}','if(wbMode>=3){pressureLow+=threshold==6;pressureMid+=threshold==12;pressureHigh+=threshold==24;pressureZero+=threshold==0;}')
rep('p.updateBalance(i,type);\n bool full=!hit&&p.sets[i].line[w].last;','bool full=!hit&&p.sets[i].line[w].last;\n p.updateBalance(i,type,hit);\n p.observeGhost(i,addr>>6,full,type);')
rep('p.priceAccept+=use;p.priceReject+=!use;','p.priceAccept+=use;p.priceReject+=!use;\n    if(use && !p.raceMode)p.openGhost(i,p.sets[i].line[w].tag);')
rep('fprintf(stderr,"Round28 wbMode=', '''U ghostLive=0;for(auto x:p.ghostLeft)ghostLive+=x!=0;
 assert(p.ghostOpened==p.ghostReturn+p.ghostExpire+ghostLive);
 fprintf(stderr,"Round29 pressureZero=%llu epochComplete=%llu ghostOpened=%llu ghostSkipped=%llu ghostReturn=%llu ghostExpire=%llu ghostLive=%llu ghostUpdates=%llu ghostBytes=%zu epochBytes=%zu\\n",p.pressureZero,p.epochComplete,p.ghostOpened,p.ghostSkipped,p.ghostReturn,p.ghostExpire,ghostLive,p.ghostUpdates,sizeof(p.ghostTag)+sizeof(p.ghostLeft)+sizeof(p.ghostCredit),sizeof(p.epochN)+sizeof(p.epochWrites)+sizeof(p.epochClass));
 fprintf(stderr,"Round28 wbMode=''')
p.write_text(s)
