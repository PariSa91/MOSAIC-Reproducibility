from pathlib import Path
p=Path(__file__).resolve().parent
old=p.parent/'base11'/'round11'
s=(old/'run.py').read_text().replace("D.parent/'base10'","D.parent/'base11'/'base10'")
a=s.index('configs=');b=s.index('archive=',a)
s=s[:a]+'''configs={
 'off':(0,0,0,0), 'raw':(3,16,0,0), 'gate':(3,16,1,0),
 'cap256':(3,16,0,256), 'cap1024':(3,16,0,1024), 'cap4096':(3,16,0,4096)}
codes=list(configs)
catalog=[p+'_'+g for p in parents for g in codes]
refs=['LRU','shippp','hawkeye','R11']
keys={'bwaves':'603.bwaves_s-891B.', 'gems':'459.GemsFDTD-1491B.', 'fotonik':'649.fotonik3d_s-7084B.'}
'''+s[b:]
s=s.replace(" row=dict(window=w,", " warm,roi=(500000,4400000) if w=='fresh' else (200000,2200000)\n row=dict(window=w,",1)
s=s.replace("'EXPIRY_FILLS']","'EXPIRY_FILLS','ADJUSTMENT_CAP']")
a=s.index("  if p=='R10':");b=s.index(" cmd=[",a)
s=s[:a]+'''  if p=='R11':
   pid,mode,weight,evidence,expiry,cap='11021123',3,16,2,16384,0
   lib=D.parent/'base11'/'round11'/'bin/full.so'
  else:
   pid,g=p.split('_')
   mode,weight,evidence,cap=configs[g]
   expiry=0
   lib=D/'bin/full.so'
  env.update(PRICE='40',HORIZON='1',SAMPLE='1',POLICY_LIB=str(lib),PROGRAM_ID=pid,ROUND_MODE='x',TRIAL_MODE='0',LIFE_MODE=str(mode),LIFE_WEIGHT=str(weight),LIFE_SEED=str(seed),EVIDENCE_MODE=str(evidence),EXPIRY_FILLS=str(expiry),ADJUSTMENT_CAP=str(cap))
'''+s[b:]
s=s.replace("'Round11 '))","'Round11 ','Round12 '))").replace('110013','120013')
(p/'run.py').write_text(s)
s=(old/'search.py').read_text().replace('evidence,expiry','evidence,cap').replace(" if expiry:\n  x[1]|={'entry-epoch-tag'}\n  x[3]|={'elapsed-epoch-evidence-halving'}"," if cap and cap<2048:x[5]|={'bounded-signed-adjustment'}")
s=s.replace('1101','1201').replace('1102','1202').replace('1103','1203').replace('110021','120021')
(p/'search.py').write_text(s)
