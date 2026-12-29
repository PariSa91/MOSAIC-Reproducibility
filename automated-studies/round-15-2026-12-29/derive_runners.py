from pathlib import Path
p=Path(__file__).resolve().parent
old=p.parent/'base14'/'round14'
s=(old/'run.py').read_text().replace("D.parent/'base13'","D.parent/'base14'/'base13'")
a=s.index('configs=');b=s.index('archive=',a)
s=s[:a]+'''configs={
 'off':(0,0,0,0,0,0,0,16,1), 'raw':(3,16,0,0,0,0,0,16,1),
 'qualified':(3,16,0,0,1,3072,0,16,1), 'pooled':(3,16,0,0,0,0,1,16,1),
 'queue_gap':(3,16,0,0,0,0,2,16,1), 'signature':(3,16,0,0,0,0,3,16,1)}
codes=list(configs)
catalog=[p+'_'+g for p in parents for g in codes]
ablation={
 'pooled-noprobe':(3,16,0,0,0,0,1,0,1), 'pooled-noupdate':(3,16,0,0,0,0,1,16,0)}
refs=['LRU','shippp','hawkeye','R14']
keys={'wrf':'481.wrf-1254B.', 'streamcluster':'streamcluster.simlarge.prebuilt.drop_4750M.'}
'''+s[b:]
a=s.index(" 'development':");b=s.index(" 'fresh':",a)
s=s[:a]+''' 'development':{'mcf_s':R/'round07/fresh17/605.mcf_s-1554B.champsimtrace.xz',
                 'astar':D.parent/'base14/round14/fresh/473.astar-42B.champsimtrace.xz'},
'''+s[b:]
s=s.replace("warm,roi=(500000,4400000) if w=='fresh' or a=='bwaves' else (200000,2200000)",
"warm,roi=(1000000,8800000) if w=='fresh' else (500000,4400000) if a=='astar' else (200000,2200000)")
s=s.replace("'FINAL_MARGIN']","'FINAL_MARGIN','PAIR_ADMISSION','PAIR_PROBE','PAIR_UPDATE']")
a=s.index("  if p=='R13':");b=s.index(" cmd=[",a)
s=s[:a]+'''  if p=='R14':
   pid='11021123'
   mode,weight,evidence,margin,required,final,paired,probe,update=configs['off']
   lib=D.parent/'base14/round14/bin/full.so'
  else:
   pid,g=p.split('_',1)
   mode,weight,evidence,margin,required,final,paired,probe,update={**configs,**ablation}[g]
   lib=D/'bin/full.so'
  env.update(PRICE='40',HORIZON='1',SAMPLE='1',POLICY_LIB=str(lib),PROGRAM_ID=pid,ROUND_MODE='x',TRIAL_MODE='0',LIFE_MODE=str(mode),LIFE_WEIGHT=str(weight),LIFE_SEED=str(seed),EVIDENCE_MODE=str(evidence),EXPIRY_FILLS='0',ADJUSTMENT_CAP='0',VICTIM_MARGIN=str(margin),INCUMBENT_EVIDENCE=str(required),FINAL_MARGIN=str(final),PAIR_ADMISSION=str(paired),PAIR_PROBE=str(probe),PAIR_UPDATE=str(update))
'''+s[b:]
s=s.replace("timeout=180","timeout=350").replace("'Round14 '))","'Round14 ','Round15 '))").replace('140011,140012','150011,150012')
(p/'run.py').write_text(s)
s=(old/'search.py').read_text()
s=s.replace("mode,weight,evidence,margin,required,final","mode,weight,evidence,margin,required,final,paired,probe,update")
s=s.replace("return (pid,mode,weight,evidence,margin,required,final)", "return (pid,mode,weight,evidence,margin,required,final,paired)")
s=s.replace("range(7)]","range(8)]").replace("zip(attrs(a),attrs(b)))/7","zip(attrs(a),attrs(b)))/8")
s=s.replace(" def nearest(b):",''' if paired:
  x[1]|={'final-victim-disagreement-ticket','signed-admission-history'}
  x[2]|={'first-demand-outcome','retained-generation-validation','four-fill-censor'}
  x[3]|={'bounded-signed-counter'}
  x[5]|={'final-victim-veto','deterministic-exploration','no-feedback-score-restoration'}
  if paired>1:x[4]|={'writeback-occupancy','victim-gap-bucket'}
  if paired==3:x[4]|={'retained-signature'}
 def nearest(b):''').replace('1401','1501').replace('1402','1502').replace('1403','1503').replace('140021','150021')
s=s.replace("base,g=p.split('_')","base,g=p.split('_',1)").replace("pid,g=p.split('_')","pid,g=p.split('_',1)").replace("for code in configs:","for code in [*configs,*ablation]:")
(p/'search.py').write_text(s)
s=(old/'evaluate.py').read_text()
s=s[:s.index("    cli.add_argument")]+'''    cli.add_argument('cohort',choices=['development','fresh'])
    cohort=cli.parse_args().cohort
    run([job for job in plan() if job[0]==cohort],cohort)
'''
(p/'evaluate.py').write_text(s)
