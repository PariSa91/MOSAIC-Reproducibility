"""Port Round 15 without altering its archived source."""
from pathlib import Path
D=Path(__file__).resolve().parent
old=D.parent/'base15'/'round15'
src=(old/'policy.cc').read_text()

def change(a,b):
    global src
    assert src.count(a)==1,a
    src=src.replace(a,b)

change(" unsigned pairAdmission=0, pairProbe=16, pairUpdatesEnabled=1;",""" unsigned pairAdmission=0, pairProbe=16, pairUpdatesEnabled=1;
 unsigned pairHorizon=4;
 U lossIdentity=0, lossRetained=0, lossReinsert=0;""")
change('  assert(pairAdmission<=3 &&', '''  if(const char* x=getenv("PAIR_HORIZON"))pairHorizon=strtoul(x,nullptr,10);
  assert(pairHorizon==4||pairHorizon==8||pairHorizon==16||pairHorizon==64);
  assert(pairAdmission<=3 &&''')
change('if(kept.born!=t.generation||kept.tag!=t.retained){t.left=0;++discordCensored;return;}',
       'if(kept.born!=t.generation||kept.tag!=t.retained){t.left=0;++discordCensored;++lossIdentity;return;}')
change('   ++discordCensored;t.left=0;', '''   ++discordCensored;
   if(way==t.way)++lossRetained;
   else ++lossReinsert;
   t.left=0;''')
change('(unsigned char)p.draftShadow,p.discordContext,4};',
       '(unsigned char)p.draftShadow,p.discordContext,(unsigned char)p.pairHorizon};')
change(' U live=0;for(auto& set:p.gt)', ''' assert(p.discordCensored==p.lossIdentity+p.lossRetained+p.lossReinsert);
 fprintf(stderr,"Round16 pairHorizon=%u lossIdentity=%llu lossRetained=%llu lossReinsert=%llu\\n",p.pairHorizon,p.lossIdentity,p.lossRetained,p.lossReinsert);
 U live=0;for(auto& set:p.gt)''')
(D/'policy.cc').write_text(src)

s=(old/'run.py').read_text().replace("D.parent/'base14'","D.parent/'base15'/'base14'")
s=s.replace("'base14/round14/fresh/","'base15/base14/round14/fresh/").replace("'base14/round14/bin/full.so'","'base15/round15/bin/full.so'")
a=s.index('configs=');b=s.index('archive=',a)
s=s[:a]+'''configs={
 'off':(0,0,0,0,0,0,0,16,1,4), 'raw':(3,16,0,0,0,0,0,16,1,4),
 **{f'h{h}':(3,16,0,0,0,0,1,16,1,h) for h in (4,8,16,64)}}
codes=list(configs)
catalog=[p+'_'+g for p in parents for g in codes]
ablation={f'h{h}-noupdate':(3,16,0,0,0,0,1,16,0,h) for h in (4,16,64)}
refs=['LRU','shippp','hawkeye','R15']
keys={'pagerank':'ligra_PageRankDelta.com-lj.ungraph.gcc_6.3.0_O3.drop_56500M.',
      'raytrace':'raytrace.simlarge.prebuilt.drop_23750M.'}
'''+s[b:]
s=s.replace("warm,roi=(1000000,8800000) if w=='fresh' else (500000,4400000) if a=='astar' else (200000,2200000)",
            "warm,roi=(500000,4400000) if w=='fresh' or a=='astar' else (200000,2200000)")
s=s.replace("'PAIR_UPDATE']","'PAIR_UPDATE','PAIR_HORIZON']")
s=s.replace("if p=='R14':","if p=='R15':").replace("paired,probe,update=configs['off']","paired,probe,update,horizon=configs['h4']").replace("D.parent/'base15'/'base14'/'round14'/'bin/full.so'","D.parent/'base15'/'round15'/'bin/full.so'")
s=s.replace('paired,probe,update={','paired,probe,update,horizon={').replace('PAIR_UPDATE=str(update))','PAIR_UPDATE=str(update),PAIR_HORIZON=str(horizon))')
s=s.replace("'Round15 '))","'Round15 ','Round16 '))").replace('150011,150012','160011,160012')
(D/'run.py').write_text(s)
s=(old/'search.py').read_text().replace('paired,probe,update=configs','paired,probe,update,horizon=configs')
s=s.replace('required,final,paired)','required,final,paired,horizon if paired else 0)')
s=s.replace('range(8)]','range(9)]').replace('zip(attrs(a),attrs(b)))/8','zip(attrs(a),attrs(b)))/9')
s=s.replace("'four-fill-censor'","f'{horizon}-fill-censor'").replace('1501','1601').replace('1502','1602').replace('1503','1603').replace('150021','160021')
(D/'search.py').write_text(s)
(D/'evaluate.py').write_text((old/'evaluate.py').read_text())
