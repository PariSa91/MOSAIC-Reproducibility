from pathlib import Path

s=Path('../r09/round09/run.py').read_text()
s=s.replace("D.parent/'recovered'","D.parent/'r09'/'recovered'")
s=s.replace("codes=['g00','g116','g164','g216','g264','g316','g364','u364','u00']", """configs={'off':(0,0,0),'rawj16':(3,16,0),'gatej16':(3,16,1),'gatej64':(3,64,1),'center16':(3,16,2),'center64':(3,64,2),'rawa16':(2,16,0),'gatea16':(2,16,1),'gatea64':(2,64,1)}
codes=list(configs)""")
s=s.replace("refs=['LRU','shippp','hawkeye','R7','R5winner','R8']","refs=['LRU','shippp','hawkeye','R8','R9']")
s=s.replace(" 'fresh':{"," 'reused':{")
s=s.replace("warm=200000;roi=2200000",'''sources['fresh']={a:D/'fresh'/p.name for a,p in sources['reused'].items()}
warm=200000;roi=2200000''')
s=s.replace("'LIFE_WEIGHT','LIFE_SEED']", "'LIFE_WEIGHT','LIFE_SEED','EVIDENCE_MODE']")
a=s.index(" else:\n  exe=R/'round06/repair-bin/sim512';pid")
b=s.index(" cmd=[",a)
s=s[:a]+''' else:
  exe=R/'round06/repair-bin/sim512'
  if p=='R9':
   pid,mode,weight,evidence='11021123',3,16,0
   lib=D.parent/'r09'/'round09'/'bin/full.so'
  else:
   pid,g=p.split('_')
   mode,weight,evidence=configs[g]
   lib=D/'bin/full.so'
  env.update(PRICE='40',HORIZON='1',SAMPLE='1',POLICY_LIB=str(lib),PROGRAM_ID=pid,ROUND_MODE='x',TRIAL_MODE='0',LIFE_MODE=str(mode),LIFE_WEIGHT=str(weight),LIFE_SEED=str(seed),EVIDENCE_MODE=str(evidence))
'''+s[b:]
s=s.replace("'Round08 ','Round09 '", "'Round08 ','Round09 ','Round10 '")
s=s.replace("910013","100013").replace("['fresh','development']","['fresh','reused','development']")
s=s.replace("D.parent/'round08", "D.parent/'r09'/'round08")
for prefix in ('481','462','607'):
 s=s.replace("D/'fresh/"+prefix, "D.parent/'r09'/'round09'/'fresh/"+prefix)
Path('run.py').write_text(s)
