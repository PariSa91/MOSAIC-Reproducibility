from pathlib import Path
p=Path('policy.cc');s=p.read_text()
def rep(a,b):
 global s
 assert s.count(a)==1,(a,s.count(a));s=s.replace(a,b)
rep('uint8_t ghostLeft[512]{};','uint8_t ghostLeft[512]{}, ghostEpoch[512]{};')
rep(' U epochComplete=0,ghostOpened=0,ghostSkipped=0,ghostReturn=0,ghostExpire=0,ghostUpdates=0;', ' U epochComplete=0,ghostOpened=0,ghostSkipped=0,ghostReturn=0,ghostExpire=0,ghostUpdates=0;\n U earlyReturns=0,lateReturns=0,ghostAbstain=0,ghostDecay=0;\n unsigned ghostHorizon() const {return wbMode==15||wbMode==16?32:wbMode>=17?128:8;}\n bool ghostObserveOnly() const {return wbMode==12||wbMode==15||wbMode==17||wbMode==21;}')
rep('if(wbMode<3||wbMode==12)return 12;','if(wbMode<3||ghostObserveOnly())return 12;')
rep('  if(wbMode<12||!ghostLeft[i])return;', '''  if(wbMode<12)return;
  if((wbMode==19||wbMode==20)&&full&&++ghostEpoch[i]==64){
   ghostEpoch[i]=0;if(ghostCredit[i]>0){--ghostCredit[i];++ghostDecay;}
  }
  if(!ghostLeft[i])return;''')
rep('   ghostLeft[i]=0;\n   ghostReturn+=returned;ghostExpire+=!returned;\n   if(wbMode>=13){\n    int d=returned?(wbMode==14?2:1):-1;\n    ghostCredit[i]=std::clamp(int(ghostCredit[i])+d,-4,4);++ghostUpdates;\n   }', '''   const bool early=returned && ghostHorizon()-ghostLeft[i]<8;
   earlyReturns+=early;lateReturns+=returned&&!early;
   ghostLeft[i]=0;
   ghostReturn+=returned;ghostExpire+=!returned;
   if(wbMode==13||wbMode==14){
    int d=returned?(wbMode==14?2:1):-1;
    ghostCredit[i]=std::clamp(int(ghostCredit[i])+d,-4,4);++ghostUpdates;
   }else if(!ghostObserveOnly()){
    if(returned&&(wbMode==16||wbMode==18||early)){
     ghostCredit[i]=std::min(4,int(ghostCredit[i])+2);++ghostUpdates;
    }else ++ghostAbstain;
   }''')
rep('ghostLeft[i]=8;++ghostOpened;','ghostLeft[i]=ghostHorizon();++ghostOpened;')
rep('assert(wbMode<=14&&wbMode!=11&&passive<=2);','assert(wbMode<=21&&wbMode!=11&&passive<=2);')
rep(' fprintf(stderr,"Round29 pressureZero=', ''' assert(p.ghostReturn==p.earlyReturns+p.lateReturns);
 fprintf(stderr,"Round30 earlyReturns=%llu lateReturns=%llu ghostAbstain=%llu ghostDecay=%llu ghostEpochBytes=%zu\\n",p.earlyReturns,p.lateReturns,p.ghostAbstain,p.ghostDecay,sizeof(p.ghostEpoch));
 fprintf(stderr,"Round29 pressureZero=''')
p.write_text(s)
