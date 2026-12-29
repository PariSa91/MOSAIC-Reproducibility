from pathlib import Path
p=Path(__file__).resolve().parent
old=p.parent/'base13'/'round13'
s=(old/'run.py').read_text().replace("D.parent/'base12'","D.parent/'base13'/'base12'")
a=s.index('configs=');b=s.index('archive=',a)
s=s[:a]+'''configs={
 'off':(0,0,0,0,0,0), 'raw':(3,16,0,0,0,0), 'gate':(3,16,1,0,0,0),
 'prequalified':(3,16,0,3072,1,0), 'final':(3,16,0,0,0,3072), 'qualified':(3,16,0,0,1,3072)}
codes=list(configs)
catalog=[p+'_'+g for p in parents for g in codes]
refs=['LRU','shippp','hawkeye','R13']
keys={'astar':'473.astar-42B.', 'gobmk':'445.gobmk-36B.'}
'''+s[b:]
s=s.replace("'605.mcf_s-1554B.champsimtrace.xz'","'605.mcf_s-1554B.champsimtrace.xz'") # named path kept
i=s.index(" 'development':");j=s.index(" 'fresh':",i)
s=s[:i]+''' 'development':{'mcf_s':R/'round07/fresh17/605.mcf_s-1554B.champsimtrace.xz',
                'bwaves':D.parent/'base13'/'base12'/'round12'/'fresh/603.bwaves_s-891B.champsimtrace.xz'},
'''+s[j:]
s=s.replace("if w=='fresh' else (200000,2200000)","if w=='fresh' or a=='bwaves' else (200000,2200000)")
s=s.replace("'INCUMBENT_EVIDENCE']","'INCUMBENT_EVIDENCE','FINAL_MARGIN']")
a=s.index("  if p=='R12':");b=s.index(" cmd=[",a)
s=s[:a]+'''  if p=='R13':
   pid,mode,weight,evidence,margin,required,final='11021123',3,16,0,3072,1,0
   lib=D.parent/'base13'/'round13'/'bin/full.so'
  else:
   pid,g=p.split('_')
   mode,weight,evidence,margin,required,final=configs[g]
   lib=D/'bin/full.so'
  env.update(PRICE='40',HORIZON='1',SAMPLE='1',POLICY_LIB=str(lib),PROGRAM_ID=pid,ROUND_MODE='x',TRIAL_MODE='0',LIFE_MODE=str(mode),LIFE_WEIGHT=str(weight),LIFE_SEED=str(seed),EVIDENCE_MODE=str(evidence),EXPIRY_FILLS='0',ADJUSTMENT_CAP='0',VICTIM_MARGIN=str(margin),INCUMBENT_EVIDENCE=str(required),FINAL_MARGIN=str(final))
'''+s[b:]
s=s.replace("'Round13 '))","'Round13 ','Round14 '))").replace('130011,130012','140011,140012')
(p/'run.py').write_text(s)
s=(old/'search.py').read_text().replace("mode,weight,evidence,margin,required","mode,weight,evidence,margin,required,final").replace(" if required:x[5]|={'incumbent-positive-evidence'}"," if required:x[5]|={'incumbent-positive-evidence'}\n if final:x[5]|={'final-victim-shadow-gap','no-feedback-score-restoration'}")
s=s.replace('range(6)]','range(7)]').replace('zip(attrs(a),attrs(b)))/6','zip(attrs(a),attrs(b)))/7')
s=s.replace('1301','1401').replace('1302','1402').replace('1303','1403').replace('130021','140021')
(p/'search.py').write_text(s)
