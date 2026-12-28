from pathlib import Path
s=Path('../r09/round09/search.py').read_text()
i=s.index(' return (pid,g')
j=s.index('keys=',i)
s=s[:i]+''' mode,weight,evidence=configs[g]
 return (pid,mode,weight,evidence,mode in (1,3),mode in (2,3))
'''+s[j:]
i=s.index(" if g[0]=='g':");j=s.index(' def nearest',i)
s=s[:i]+''' mode,weight,evidence=configs[g]
 x[4]|={'dirty-mask','dram-write-queue-occupancy'}
 x[5]|={'clean-first','dirty-victim-condition','score-deficit','queue-price'}
 if mode:
  x[1]|={'resident-interval-hit-bit','resident-interval-ewma-table'}
  x[2]|={'sampled-set-fill-exposure','demand-hit-interval-outcome'}
  x[3]|={'bounded-binary-ewma'}
  x[5]|={'predicted-resident-hit-score'}
  if mode==3:x[4]|={'signature-conditioned-resident-event'}
  if mode in (2,3):x[4]|={'fill-age-conditioned-resident-event'}
  if evidence:
   x[1]|={'saturating-exposure-count','saturating-positive-count'}
   x[5]|={'minimum-exposure-gate','minimum-positive-outcome-gate'}
  if evidence==2:x[5]|={'pooled-age-residual'}
'''+s[j:]
s=s.replace('9101','1001').replace('9102','1002').replace('9103','1003').replace('100021','100021').replace('910021','100021').replace('"_u00"','"_off"')
i=s.index("    base,g=p.split('_');");j=s.index(" for name,rows",i)
s=s[:i]+'''    base,g=p.split('_')
    for code in codes:
     noms.append(dict(seed=seed,runtime_seed=rt,arm=code,id=base+'_'+code,step=j,score=''))
'''+s[j:]
Path('search.py').write_text(s)
