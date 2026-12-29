from pathlib import Path
p=Path(__file__).resolve().parent
old=p.parent/'base12'/'round12'
s=(old/'run.py').read_text().replace("D.parent/'base11'","D.parent/'base12'/'base11'")
a=s.index('configs=');b=s.index('archive=',a)
s=s[:a]+'''configs={
 'off':(0,0,0,0,0), 'raw':(3,16,0,0,0), 'gate':(3,16,1,0,0),
 'margin768':(3,16,0,768,0), 'margin3072':(3,16,0,3072,0), 'qualified':(3,16,0,3072,1)}
codes=list(configs)
catalog=[p+'_'+g for p in parents for g in codes]
refs=['LRU','shippp','hawkeye','R12']
keys={'radii':'ligra_Radii.com-lj.ungraph.gcc_6.3.0_O3.drop_750M.', 'shortcut':'ligra_Components-Shortcut.com-lj.ungraph.gcc_6.3.0_O3.drop_750M.', 'sphinx':'482.sphinx3-1522B.'}
'''+s[b:]
s=s.replace("'ADJUSTMENT_CAP']","'ADJUSTMENT_CAP','VICTIM_MARGIN','INCUMBENT_EVIDENCE']")
a=s.index("  if p=='R11':");b=s.index(" cmd=[",a)
s=s[:a]+'''  if p=='R12':
   pid,mode,weight,evidence,margin,required='11021123',3,16,0,0,0
   lib=D.parent/'base12'/'round12'/'bin/full.so'
  else:
   pid,g=p.split('_')
   mode,weight,evidence,margin,required=configs[g]
   lib=D/'bin/full.so'
  env.update(PRICE='40',HORIZON='1',SAMPLE='1',POLICY_LIB=str(lib),PROGRAM_ID=pid,ROUND_MODE='x',TRIAL_MODE='0',LIFE_MODE=str(mode),LIFE_WEIGHT=str(weight),LIFE_SEED=str(seed),EVIDENCE_MODE=str(evidence),EXPIRY_FILLS='0',ADJUSTMENT_CAP='0',VICTIM_MARGIN=str(margin),INCUMBENT_EVIDENCE=str(required))
'''+s[b:]
s=s.replace("'Round12 '))","'Round12 ','Round13 '))")
s=s.replace("[('training',p,a,120013) for p in refs+catalog for a in sources['training']]","[('training',p,a,sd) for p in refs+catalog for a in sources['training'] for sd in (130011,130012)]")
(p/'run.py').write_text(s)
s=(old/'search.py').read_text().replace("mode,weight,evidence,cap","mode,weight,evidence,margin,required").replace(" if cap and cap<2048:x[5]|={'bounded-signed-adjustment'}", " if margin:x[5]|={'victim-change-gap','no-feedback-score-restoration'}\n if required:x[5]|={'incumbent-positive-evidence'}")
s=s.replace('range(5)]','range(6)]').replace('zip(attrs(a),attrs(b)))/5','zip(attrs(a),attrs(b)))/6')
s=s.replace("pivot(index='id',columns='app',values='ipc')","pivot(index='id',columns=['app','runtime_seed'],values='ipc')").replace("sum(axis=1)<3","sum(axis=1)<6")
s=s.replace('1201','1301').replace('1202','1302').replace('1203','1303').replace('120021','130021')
(p/'search.py').write_text(s)
