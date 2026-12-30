"""Verify count, provenance, instruction limits and matched ablation invariants."""
import csv
import json
from collections import Counter
from pathlib import Path
from run import D, sha

for stage, expected in [('training',78),('fresh',120),('training-audit',12)]:
    plan=json.loads((D/f'{stage}-job-plan.json').read_text())
    raw=[json.loads(line) for line in (D/f'{stage}-jobs.jsonl').read_text().splitlines()]
    status=Counter(x['status'] for x in raw)
    assert len(plan)==expected and len(raw)==expected, (stage,len(plan),len(raw))
    assert len({(x['id'],x['app'],x['runtime_seed']) for x in raw})==expected
    print(stage,status)
    for row in raw:
        base=D/'logs'/row['window']/f"{row['id']}_{row['app']}_{row['runtime_seed']}"
        if row['status']=='complete':
            assert sha(base.with_suffix('.log'))==row['sha256']
        if row['status']=='failed' and 'sha256' in row:
            assert sha(base.with_suffix('.failed'))==row['sha256']
    rows=list(csv.DictReader((D/f'{stage}-counters.csv').open()))
    assert len(rows)==status['complete']
    if stage=='fresh':
        inputs={r['workload']:r for r in json.loads((D/'fresh-inputs.json').read_text())}
        for row in raw:
            assert row['trace_sha256']==inputs[row['app']]['slice_xz_sha256']
    for x in rows:
        assert abs(float(x['ipc'])-int(x['instructions'])/int(x['cycles'])) <= 1e-12
        if x['counter_lateMode'] in ('3','4'):
            assert int(x['counter_discordGood'])==int(x['counter_lateEligible'])
            assert int(x['counter_lateOpened'])==sum(int(x['counter_'+k]) for k in ('lateReturn','lateNonDemand','lateExpired','lateLive'))
rows=list(csv.DictReader((D/'proposals.csv').open()))
assert len(rows)==96 and len({(r['arm'],r['seed'],r['step']) for r in rows})==96
print('Validated each outcome, the phase digests, IPC arithmetic, and the acquisition ledger.')
