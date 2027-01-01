from pathlib import Path
import json
p=Path('run.py');s=p.read_text()
s=s.replace('prev26=history/"round26"','prev27=history/"round27"')
s=s.replace('refs=["LRU","shippp","hawkeye","R26","R26best"]','refs=["LRU","shippp","hawkeye","R27","R27best"]')
s=s.replace('r27-', 'r28-').replace('Round27 ', 'Round27 \',\'Round28 ')
s=s.replace("'RACE_POOL']","'RACE_POOL','WB_MODE','RACE_PASSIVE']")
s=s.replace('old26LRU','old27LRU').replace('old26runnerblock','old27coldprobe').replace('old26','old27').replace('R26best','R27best').replace('R26','R27').replace('prev26','prev27')
s=s.replace('if p not in ("R27","old27","native"):', 'if p not in ("R27","old27"):')
a=s.index('   mode,margin,horizon,slots,challenger,follow,pool=')
b=s.index(' cmd=[',a)
s=s[:a]+'''   mode,margin,horizon,slots,challenger,follow,pool,wb,life,passive=([2,3072,64,2,2,0,0,1,3,0] if p in ("R27best","old27coldprobe") else spec[p])
   env.update(WB_MODE=str(wb),LIFE_MODE=str(life),RACE_PASSIVE=str(passive))
   if mode:
    env.update(RACE_MODE=str(mode),RACE_MARGIN=str(margin),RACE_CARRY="1",
               RACE_DEADLINE=str(horizon),RACE_CHALLENGER=str(challenger),RACE_SLOTS=str(slots),RACE_FOLLOW=str(follow),RACE_POOL=str(pool))
'''+s[b:]
s=s.replace('2700','2800').replace('old27coldprobe","runnerblock"','old27coldprobe","coldprobe"')
# robust exact job ID for failure even prior to started record
s=s.replace("r=dict(window=j[0],id=j[1],app=j[2],runtime_seed=j[3],status='failed',error=repr(e))","r=dict(run_id=runid(j),attempt=1,window=j[0],id=j[1],app=j[2],runtime_seed=j[3],status='failed',error=repr(e))")
s=s.replace('Nominate before confirmation','Nominate before diagnostic')
p.write_text(s)
p=Path('search.py');s=p.read_text().replace('270','280')
s=s.replace('mode,margin,horizon,slots,challenger,follow,pool=spec[candidate]','mode,margin,horizon,slots,challenger,follow,pool,wb,life,passive=spec[candidate]')
s=s.replace('return (kind,m,slots,horizon,margin,follow,pool)','return (kind,m,slots,horizon,margin,follow,pool,wb,life,passive)')
s=s.replace('kind,mode,slots,horizon,margin,follow,pool=attrs(candidate)','kind,mode,slots,horizon,margin,follow,pool,wb,life,passive=attrs(candidate)')
s=s.replace(',"lifetime","write-queue"','')
s=s.replace('    if kind!="native":','    if life: tags|={"lifetime","resident-interval"}\n    if wb: tags|={"write-queue","dirty-cost","clean-victim"}\n    if wb in (2,4): tags|={"demand-hit-bit"}\n    if wb in (3,4): tags|={"per-set-stream-balance","contextual-threshold"}\n    if passive: tags|={"passive-observation","no-forced-probe"}\n    if kind!="native":')
s=s.replace('REFERENCE={','REFERENCE={\n    "DRAM-aware replacement": {"dirty-cost","clean-victim","write-queue","row-buffer","recency-frequency"},')
p.write_text(s)
p=Path('report.py');s=p.read_text().replace('R26','R27').replace('2701','2801').replace('old26','old27').replace('old27runnerblock','old27coldprobe').replace('"runnerblock"','"coldprobe"').replace("'runnerblock')]:","'coldprobe')]:")
a=s.index('pairs=[');b=s.index('\nabl=',a)
s=s[:a]+'''pairs=[('native','no_life'),('no_queue','neither'),('native','no_queue'),('no_life','neither'),('cold_filter','native'),('pressure','native'),('pressure_cold','pressure'),('pressure_no_life','no_life'),('runner_passive','runner_observer'),('runner_passive','runnerprobe'),('cold_passive','coldprobe'),('runner_pool_passive','runner_passive')]'''+s[b:]
s=s.replace("'followStateBytes']","'followStateBytes','committedDirty','priceOffers','priceAccept','pressureLow','pressureMid','pressureHigh','filterSkips','balanceDemand','balanceWrite','streamBalanceBytes']")
s=s.replace("'racePoolPermit']:","'racePoolPermit','committedDirty','priceOffers','priceAccept','pressureLow','pressureMid','pressureHigh','filterSkips','balanceDemand','balanceWrite']:")
s=s.replace("'racePoolPermit']:", "'racePoolPermit','committedDirty','priceOffers','priceAccept','pressureLow','pressureMid','pressureHigh','filterSkips','balanceDemand','balanceWrite']:")
s=s.replace("if 'order' in n", "if 'pressure' in n or 'passive' in n")
s=s.replace("[a['raceWrites'] or 0 for a in aa]","[a['priceAccept'] or 0 for a in aa]").replace("Resolved comparison labels (warmup + ROI)","Queue-rule clean-victim acceptances (warmup + ROI)")
s=s.replace("old27coldprobe','runnerblock", "old27coldprobe','coldprobe")
p.write_text(s)
p=Path('config.json'); c=json.loads(Path('../history/round27/config.json').read_text())
for k in ['search_seeds','training_seeds','fresh_execution_seeds','parity_seed']:
 c[k]=[x+100 if k=='search_seeds' else x+10000 for x in c[k]] if isinstance(c[k],list) else c[k]+10000
c['diagnostic_role']='all windows reused; no independent confirmation'
c['wb_mode']=[0,1,2,3,4];c['passive']=[0,1,2];c['life_mode']=[0,3]
p.write_text(json.dumps(c,indent=2)+'\n')
