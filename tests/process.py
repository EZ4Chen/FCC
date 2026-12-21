"""Exercise POSIX process lifetime without launching a game or measuring a factory."""
import json
import os
from pathlib import Path
import sys
import tempfile

from backend import backend, check


def exercise(app, workspace):
    python = workspace / '.venv/bin/python'
    python.parent.mkdir(parents=True)
    python.symlink_to(sys.executable)
    for name in ('FactoryCC/tools/measure_closed.py', 'FactoryBench/evaluator/blueprint.py'):
        marker = workspace / name
        marker.parent.mkdir(parents=True)
        marker.touch()
    (workspace / 'FactoryCC/__main__.py').write_text('''
import json, os, sys, time
from pathlib import Path
assert sys.argv[1:3] == ['tool', 'measure_closed']
folder = Path(sys.argv[3])
assert json.loads((folder / 'request.json').read_bytes())['code'].startswith('0')
assert os.getpgrp() == os.getpid()
Path('started').write_text(json.dumps([os.getpid(), str(folder)]))
time.sleep(5)
''')
    with backend(app, '--fb', workspace, '--fb-timeout', '1', terminate=True) as server:
        server.connect()
        plan = server.call('prepare', document=server.fetch('/example.json').decode())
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
        check(server.call('health')['ok'], 'Backend stopped with the worker')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='FCC 测试 ') as tmp:
        exercise(sys.argv[1], Path(tmp))
