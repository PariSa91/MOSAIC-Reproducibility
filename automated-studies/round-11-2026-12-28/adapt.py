from pathlib import Path
p=Path(__file__).resolve().parent
old=p.parent/'base10'/'round10'
s=(old/'run.py').read_text().replace("D.parent/'r09'","D.parent/'base10'/'r09'")
i=s.index('configs=');j=s.index('def sha(',i)
s=s[:i]+'''configs={
 'off':(0,0,0,0), 'raw':(3,16,0,0), 'gate':(3,16,1,0),
 'expire4':(3,16,1,4096), 'expire16':(3,16,1,16384),
 'centerexpire':(3,16,2,16384), 'center':(3,16,2,0)}
codes=list(configs)[:-1]
catalog=[p+'_'+g for p in parents for g in codes]
refs=['LRU','shippp','hawkeye','R10']
keys={'bc':'ligra_BC.com-lj.ungraph.gcc_6.3.0_O3.drop_500M.', 'bfscc':'ligra_BFSCC.com-lj.ungraph.gcc_6.3.0_O3.drop_750M.', 'leslie':'437.leslie3d-271B.'}
archive=json.loads((D/'athena.json').read_text())['files']
sources={
 'training':{
  'mcf':R/'r02/round02/W2/traces/429.mcf-22B.champsimtrace.xz',
  'canneal':R/'round07/fresh/parsec_2.1.canneal.simlarge.prebuilt.drop_5000M.length_15M.champsimtrace.xz',
  'cactu_s3477':D.parent/'base10'/'r09'/'round08/fresh/607.cactuBSSN_s-3477B.champsimtrace.xz'},
 'development':{'mcf_s':R/'round07/fresh17/605.mcf_s-1554B.champsimtrace.xz'},
 'fresh':{a:D/'fresh'/next(x['key'] for x in archive if k in x['key']) for a,k in keys.items()}}
warm=200000;roi=2200000
'''+s[j:]
a=s.index(" elif p=='R5winner':");b=s.index(" cmd=[",a)
s=s[:a]+''' else:
  exe=R/'round06/repair-bin/sim512'
  if p=='R10':
   pid,mode,weight,evidence,expiry='11021123',3,16,0,0
   lib=D.parent/'base10'/'round10'/'bin/full.so'
  else:
   pid,g=p.split('_')
   mode,weight,evidence,expiry=configs[g]
   lib=D/'bin/full.so'
  env.update(PRICE='40',HORIZON='1',SAMPLE='1',POLICY_LIB=str(lib),PROGRAM_ID=pid,ROUND_MODE='x',TRIAL_MODE='0',LIFE_MODE=str(mode),LIFE_WEIGHT=str(weight),LIFE_SEED=str(seed),EVIDENCE_MODE=str(evidence),EXPIRY_FILLS=str(expiry))
'''+s[b:]
s=s.replace("'EVIDENCE_MODE']","'EVIDENCE_MODE','EXPIRY_FILLS']").replace("'Round10 '))","'Round10 ','Round11 '))")
s=s.replace("100013","110013").replace("['fresh','reused','development']","['fresh','development']")
(p/'run.py').write_text(s)
s=(old/'search.py').read_text().replace('mode,weight,evidence=configs[g]','mode,weight,evidence,expiry=configs[g]').replace(
 'return (pid,mode,weight,evidence,mode in (1,3),mode in (2,3))','return (pid,mode,weight,evidence,expiry)')
s=s.replace('/6\ndef screen','/5\ndef screen').replace(" if evidence==2:x[5]|={'pooled-age-residual'}"," if evidence==2:x[5]|={'pooled-age-residual'}\n if expiry:\n  x[1]|={'entry-epoch-tag'}\n  x[3]|={'elapsed-epoch-evidence-halving'}")
s=s.replace('for p in catalog)) for i in range(6)','for p in catalog)) for i in range(5)')
s=s.replace('1001','1101').replace('1002','1102').replace('1003','1103').replace('100021','110021').replace('range(14)','range(9)').replace('hist][:5]','hist][:4]').replace('for code in codes:','for code in configs:')
(p/'search.py').write_text(s)
