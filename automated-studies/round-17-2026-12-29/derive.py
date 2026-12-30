"""Build the ghost-ticket experiment from the verified Round 16 code."""
from pathlib import Path
d=Path(__file__).resolve().parent
old=d.parent/'base16'/'round16'
text=(old/'policy.cc').read_text()
def change(a,b):
    global text
    assert text.count(a)==1,a
    text=text.replace(a,b)
change('struct Policy{','''struct LateTicket {
 U evicted=0;
 unsigned char left=0;
};
struct Policy{''')
change(' unsigned pairHorizon=4;', ''' unsigned pairHorizon=4;
 unsigned lateHorizon=0, lateMode=0;
 LateTicket late[512]{};
 U lateEligible=0, lateOpened=0, lateSuppressed=0, lateReturn=0;
 U lateNonDemand=0, lateExpired=0, lateCharged=0;
 void openLate(unsigned set,U tag){
  ++lateEligible;
  auto& slot=late[set];
  if(slot.left){++lateSuppressed;return;}
  slot={tag,(unsigned char)lateHorizon};
  ++lateOpened;
 }
 void observeLate(unsigned set,U tag,bool hit,unsigned type,bool full){
  auto& slot=late[set];
  if(!slot.left)return;
  if(tag==slot.evicted){
   assert(!hit);
   if(type<2){
    ++lateReturn;
    if(lateMode==2){
     admissionScore[0]=std::max(-7,int(admissionScore[0])-1);
     ++lateCharged;
    }
   }else ++lateNonDemand;
   slot.left=0;
  }else if(full&&!--slot.left)++lateExpired;
 }
''')
change('   if(way==t.way)++lossRetained;', '''   if(way==t.way){
    ++lossRetained;
    if(lateMode&&tag!=t.evicted)openLate(i,t.evicted);
   }''')
change('  assert(pairHorizon==4||', '''  if(const char* x=getenv("LATE_HORIZON"))lateHorizon=strtoul(x,nullptr,10);
  if(const char* x=getenv("LATE_MODE"))lateMode=strtoul(x,nullptr,10);
  assert(lateMode<=2);
  assert(lateMode==0||pairAdmission==1);
  assert(lateHorizon==0||lateHorizon==16||lateHorizon==32||lateHorizon==64);
  assert(bool(lateHorizon)==bool(lateMode));
  assert(pairHorizon==4||''')
change(' if(p.pairAdmission)p.observeDisagreement', ''' if(p.lateMode)p.observeLate(i,addr>>6,hit,type,full);
 if(p.pairAdmission)p.observeDisagreement''')
change(' U live=0;for(auto& set:p.gt)', ''' U lateLive=0;for(auto& t:p.late)lateLive+=t.left>0;
 assert(p.lateEligible==p.lateOpened+p.lateSuppressed);
 assert(p.lateOpened==p.lateReturn+p.lateNonDemand+p.lateExpired+lateLive);
 fprintf(stderr,"Round17 lateMode=%u lateHorizon=%u lateEligible=%llu lateOpened=%llu lateSuppressed=%llu lateReturn=%llu lateNonDemand=%llu lateExpired=%llu lateLive=%llu lateCharged=%llu lateBytes=%zu\\n",p.lateMode,p.lateHorizon,p.lateEligible,p.lateOpened,p.lateSuppressed,p.lateReturn,p.lateNonDemand,p.lateExpired,lateLive,p.lateCharged,sizeof(p.late));
 U live=0;for(auto& set:p.gt)''')
(d/'policy.cc').write_text(text)
s=(old/'run.py').read_text().replace("D.parent/'base15'","D.parent/'base16'/'base15'")
a=s.index('configs=');b=s.index('archive=',a)
s=s[:a]+'''configs={
 'off':(0,0,0,0,0,0,0,16,1,4,0,0), 'raw':(3,16,0,0,0,0,0,16,1,4,0,0),
 'h4':(3,16,0,0,0,0,1,16,1,4,0,0),
 **{f'g{h}':(3,16,0,0,0,0,1,16,1,4,2,h) for h in (16,32,64)}}
codes=list(configs)
catalog=[p+'_'+g for p in parents for g in codes]
ablation={f'g{h}-audit':(3,16,0,0,0,0,1,16,1,4,1,h) for h in (16,32,64)}
refs=['LRU','shippp','hawkeye','R16']
keys={'cf':'ligra_CF.com-lj.ungraph.gcc_6.3.0_O3.drop_154750M.',
      'fluidanimate':'fluidanimate.simlarge.prebuilt.drop_9500M.'}
'''+s[b:]
a=s.index(" 'development':");b=s.index(" 'fresh':",a)
s=s[:a]+''' 'development':{
  'pagerank':D.parent/'base16'/'round16/fresh/ligra_PageRankDelta.com-lj.ungraph.gcc_6.3.0_O3.drop_56500M.length_208M.champsimtrace.xz',
  'raytrace':D.parent/'base16'/'round16/fresh/parsec_2.1.raytrace.simlarge.prebuilt.drop_23750M.length_250M.champsimtrace.xz'},
'''+s[b:]
s=s.replace("if w=='fresh' or a=='astar'","if w!='training'")
s=s.replace("'PAIR_HORIZON']","'PAIR_HORIZON','LATE_MODE','LATE_HORIZON']")
s=s.replace("if p=='R15':","if p=='R16':").replace("horizon=configs['h4']","horizon,late,lateHorizon=configs['off']").replace("'base15/round15/bin/full.so'","'base16/round16/bin/full.so'")
s=s.replace("horizon={","horizon,late,lateHorizon={").replace("PAIR_HORIZON=str(horizon))","PAIR_HORIZON=str(horizon),LATE_MODE=str(late),LATE_HORIZON=str(lateHorizon))")
s=s.replace("'Round16 '))","'Round16 ','Round17 '))").replace('160011,160012','170011,170012')
(d/'run.py').write_text(s)
s=(old/'search.py').read_text().replace('update,horizon=configs','update,horizon,late,lateHorizon=configs')
s=s.replace('return (pid,mode,weight,evidence,margin,required,final,paired,probe,update)',
            'return (pid,mode,weight,paired,update,horizon if paired else 0,late,lateHorizon)')
s=s.replace('range(9)]','range(8)]').replace('zip(attrs(a),attrs(b)))/9','zip(attrs(a),attrs(b)))/8')
s=s.replace(' def nearest(b):',""" if late:
  x[1]|={'post-censor-ghost-tag'}
  x[2]|={'post-censor-demand-return',f'{lateHorizon}-ghost-fills'}
  if late==2:x[3]|={'negative-late-return-charge'}
 def nearest(b):""")
s=s.replace('1601','1701').replace('1602','1702').replace('1603','1703').replace('160021','170021')
(d/'search.py').write_text(s)
(d/'evaluate.py').write_text((old/'evaluate.py').read_text())
