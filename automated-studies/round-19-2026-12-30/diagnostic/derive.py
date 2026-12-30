from pathlib import Path
p=Path(__file__).resolve().parent
s=(p.parent/"policy.cc").read_text()
s=s.replace(" U raceVictim=0,", " U raceCensorOverwrite=0,raceCensorReinsert=0,raceCensorBoth=0,raceCensorWB=0;\n U raceVictim=0,")
s=s.replace("   ++raceCensor;t.left=0;","""   const bool overwrite=way==t.way;
   const bool reinsert=tag==t.victim;
   raceCensorOverwrite+=overwrite;
   raceCensorReinsert+=reinsert;
   raceCensorBoth+=overwrite&&reinsert;
   raceCensorWB+=reinsert&&type==3;
   ++raceCensor;t.left=0;""")
q=' U lateLive=0;'
assert s.count(q)==1
s=s.replace(q,''' assert(p.raceCensor==p.raceCensorOverwrite+p.raceCensorReinsert-p.raceCensorBoth);
 fprintf(stderr,"Round19 raceCensorOverwrite=%llu raceCensorReinsert=%llu raceCensorBoth=%llu raceCensorWB=%llu\\n",p.raceCensorOverwrite,p.raceCensorReinsert,p.raceCensorBoth,p.raceCensorWB);
'''+q)
(p/"policy.cc").write_text(s)
