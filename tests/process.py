"""Exercise the native CLI contract and process lifetime without launching a game."""
import json
import os
from pathlib import Path
import sys
import tempfile

from backend import backend, check


def exercise(app, workspace):
    worker = workspace / 'FactoryBench'
    worker.write_text('''#!/usr/bin/env python3
import hashlib, json, os, sys, time
from pathlib import Path
assert len(sys.argv) == 3 and sys.argv[1] == 'verify'
folder = Path(sys.argv[2])
raw = (folder / 'request.json').read_bytes()
data = json.loads(raw)
assert data['schema'] == 'factorybench.acceptance.v1' and data['assessment']['mode'] == 'warm'
assert data['identity']['blueprint_digest'] == hashlib.sha256(data['blueprint'].encode()).hexdigest()
assert data['production']['targets'] and data['equipment']['installed'] and data['boundary']['ports']
assert data['environment']['map_seed'] == 1
assert os.getpgrp() == os.getpid()
if Path('stale').exists():
    report = dict(schema='factorybench.report.v1', identity=data['identity'], mode='warm',
                  request_digest='0' * 64, verdict='passed', passed=True, windows=[{}, {}, {}])
    (folder / 'report.json').write_text(json.dumps(report))
    sys.exit(0)
Path('started').write_text(json.dumps([os.getpid(), str(folder)]))
time.sleep(5)
''')
    worker.chmod(0o700)
    with backend(app, '--fb', workspace, '--fb-timeout', '1', terminate=True) as server:
        server.connect()
        snapshot = json.loads(server.fetch('/example.json'))
        base = snapshot['mods']['base']
        snapshot['hardware']['bench_environment'] = {
            'game_version': base, 'mods': {'base': base}, 'map_seed': 1,
            'force': {'technologies': {}}, 'settings': {}}
        plan = server.call('prepare', document=json.dumps(snapshot))
        settings = plan['settings']
        settings['fixed_machines'] = True
        settings['optimization'] = dict(mode='manual', workers=1, islands=1, rounds=0, passes=32, samples=2, seed=1)
        job = server.job('compile', snapshot_id=plan['snapshot_id'], settings=settings)
        check(job['state'] == 'done', job.get('error'))
        result = server.job('verify', accept='warm', result_id=job['result_id'])
        check(result.get('diagnostic', {}).get('code') == 'FB_TIMEOUT', result.get('error'))
        pid, folder = json.loads((workspace / 'started').read_bytes())
        check(not Path(folder).exists(), 'Measurement temporary files leaked')
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            pass
        else:
            raise AssertionError('Child still alive after timeout')
        (workspace / 'stale').touch()
        stale = server.job('verify', accept='warm', result_id=job['result_id'])
        check('does not match the request' in stale.get('error', ''), stale.get('error'))
        check(server.call('health')['ok'], 'Backend stopped with the worker')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='FCC 测试 ') as tmp:
        exercise(sys.argv[1], Path(tmp))
