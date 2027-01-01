from pathlib import Path
p=Path('policy.cc');s=p.read_text()
def rep(a,b):
 global s
 assert s.count(a)==1,(a,s.count(a))
 s=s.replace(a,b)
rep('int gate=0, scale=3000, incoming=0; unsigned dirty=0, occupancy=0;', '''int gate=0, scale=3000, incoming=0; unsigned dirty=0, occupancy=0;
 unsigned wbMode=1, passive=0;
 int8_t streamBalance[512]{};
 U balanceDemand=0,balanceWrite=0,pressureLow=0,pressureMid=0,pressureHigh=0,filterSkips=0;
 int queueThreshold(unsigned i) const {
  if(wbMode<3)return 12;
  return streamBalance[i]>=3?6:streamBalance[i]<=-3?24:12;
 }
 bool eligibleClean(unsigned i,int j) const {
  return !(dirty>>j&1) && (!(wbMode==2||wbMode==4)||!demandSeen[i][j]);
 }
 void updateBalance(unsigned i,unsigned type) {
  if(wbMode<3)return;
  if(type<2){streamBalance[i]=std::max(-7,int(streamBalance[i])-1);++balanceDemand;}
  else if(type==3){streamBalance[i]=std::min(7,int(streamBalance[i])+1);++balanceWrite;}
 }''')
rep('if(const char* x=getenv("RACE_FOLLOW"))','if(const char* x=getenv("WB_MODE"))wbMode=strtoul(x,nullptr,10);\n  if(const char* x=getenv("RACE_PASSIVE"))passive=strtoul(x,nullptr,10);\n  assert(wbMode<=4&&passive<=2);\n  if(const char* x=getenv("RACE_FOLLOW"))')
rep('int projectFinal(Set& s,int leader,int* scores) {','int projectFinal(unsigned i,Set& s,int leader,int* scores) {')
rep('if((dirty>>nominee&1) && occupancy>=12){','if(wbMode && (dirty>>nominee&1) && int(occupancy)>=queueThreshold(i)){')
rep('if(!(dirty>>j&1)&&(clean<0||better(j,clean,s,scores)))clean=j;','if(eligibleClean(i,j)&&(clean<0||better(j,clean,s,scores)))clean=j;')
rep('const int price=scale*(int(occupancy)-12)/24;','const int price=scale*(int(occupancy)-queueThreshold(i))/24;')
rep('projectFinal(s,incumbent,baseline)','projectFinal(i,s,incumbent,baseline)')
rep('projectFinal(s,b,scores)','projectFinal(i,s,b,scores)')
rep('bool offer=dirtyParent && (gate==1?streak[i]>=8:gate==2||((gate>=3)&&occupancy>=12));','''const int threshold=queueThreshold(i);
  if(wbMode>=3){pressureLow+=threshold==6;pressureMid+=threshold==12;pressureHigh+=threshold==24;}
  bool offer=wbMode && dirtyParent && (gate==1?streak[i]>=8:gate==2||((gate>=3)&&int(occupancy)>=threshold));''')
rep('if(gate>=7 && demandSeen[i][j])continue;','if(!eligibleClean(i,j)||(gate>=7 && demandSeen[i][j])){++filterSkips;continue;}')
rep('int price=scale*(int(occupancy)-12)/24;','int price=scale*(int(occupancy)-threshold)/24;')
rep('const bool probe=((raceMode>=2','const bool probe=!passive && ((raceMode>=2')
rep('raceAction=raceMode==6 || probe || (raceMode>=3 && raceMode<=5 &&\n             raceCredit[raceMode==3?0:raceContext]>=2) || permitted;','raceAction=passive!=2 && (raceMode==6 || probe || (raceMode>=3 && raceMode<=5 &&\n             raceCredit[raceMode==3?0:raceContext]>=2) || permitted);')
rep('p.incoming=type;\n bool full=','p.incoming=type;\n p.updateBalance(i,type);\n bool full=')
rep('fprintf(stderr,"Round27 raceFollow=', '''fprintf(stderr,"Round28 wbMode=%u passive=%u balanceDemand=%llu balanceWrite=%llu pressureLow=%llu pressureMid=%llu pressureHigh=%llu filterSkips=%llu streamBalanceBytes=%zu\\n",p.wbMode,p.passive,p.balanceDemand,p.balanceWrite,p.pressureLow,p.pressureMid,p.pressureHigh,p.filterSkips,sizeof(p.streamBalance));
 fprintf(stderr,"Round27 raceFollow=''')
p.write_text(s)
