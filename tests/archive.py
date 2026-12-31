"""Exercise the local library through the public HTTP API and a real restart."""
from pathlib import Path
import json
import sys
import tempfile

from backend import backend, check


def plan(server):
    value = server.call('prepare', document=server.fetch('/example.json').decode())
    check(value.get('snapshot_id'), value.get('error'))
    value['settings']['optimization'] = dict(mode='manual', islands=1, workers=1,
                                              rounds=0, passes=32, samples=2, seed=1)
    return value


def resource_limits(app):
    prefs = dict(udp=18433, http=18432, locale='en', animation=False, archive=False,
                 auto_trial_limit=16, event_limit=500)
    with backend(app, preferences=prefs) as server:
        server.connect()
        for automatic, expected in [(True, 16), (False, 32)]:
            p = plan(server)
            if automatic:
                p['settings']['optimization']['mode'] = 'auto'
            job = server.job('compile', snapshot_id=p['snapshot_id'], settings=p['settings'])
            profile = job['summary']['profile']
            check(profile['allocation']['budget'] == expected and profile['attempts'] <= expected,
                  'Automatic trial cap was ignored or changed a manual search')
            check(profile['config']['event_limit'] == 500, 'Event limit not copied into the job')


def across_upgrades(app, folder):
    state = folder / '同一用户'
    first, second = folder / 'old', folder / 'new'
    for p in (state, first, second):
        p.mkdir()
    home = state / 'Library/Application Support' if sys.platform == 'darwin' else state
    library = home / 'FactoryCC/FCC-history'
    with backend(app, state_home=state, cwd=first) as server:
        server.connect()
        check(not server.call('history')['entries'] and not library.exists(), 'Created an empty library')
        p = plan(server)
        key = server.job('compile', snapshot_id=p['snapshot_id'], settings=p['settings'])['history_id']
        code = (library / key / 'blueprint.txt').read_bytes()
        check(not (first / 'FCC-history').exists(), 'History depends on the launch directory')
    with backend(app, '--history-dir', 'portable', state_home=state, cwd=second) as server:
        server.connect()
        check(not server.call('history')['entries'], 'Command line override was ignored')
        p = plan(server)
        temp = server.job('compile', snapshot_id=p['snapshot_id'], settings=p['settings'])['history_id']
        check((second / 'portable' / temp / 'record.json').is_file(), 'Wrong temporary folder')
    with backend(app, state_home=state, cwd=second) as server:
        server.connect()
        check([e['id'] for e in server.call('history')['entries']] == [key] and
              server.call('history_view', id=key)['code'].encode() == code,
              'Changing directory or using --history-dir hid an existing library')


def exercise(app, folder):
    root = folder / '我的蓝图'
    with backend(app, '--history-dir', root) as server:
        check(b'blueprintLibrary' in server.fetch('/history.js'), 'Missing library client')
        check(not server.call('history')['ok'], 'Missing web session accepted')
        server.connect()
        check(server.call('history')['entries'] == [] and not root.exists(), 'Eager filesystem write')
        p = plan(server)
        args = dict(snapshot_id=p['snapshot_id'], settings=p['settings'])
        search = p['settings']['optimization']
        search['max_area'] = 1
        check(server.job('compile', **args)['state'] == 'rejected' and not root.exists(),
              'Rejected plan created a record')
        del search['max_area']
        job = server.job('compile', **args)
        key = job['history_id']
        rid = job['result_id']
        code = server.call('blueprint', result_id=rid)['code']
        drawing = server.call('view', result_id=rid)['layout']
        check((root / key / 'blueprint.txt').read_bytes() == code.encode(), 'Different blueprint on disk')
        check(server.job('verify', result_id=rid)['state'] == 'done', 'Verification failed')
        plan(server)
        entries = server.call('history')['entries']
        check(len(entries) == 1 and entries[0]['id'] == key and entries[0]['source'] == 'web',
              'Verification, download or reimport changed archive membership')

    # An older terminal profile predates updates, font selection and retention.
    # Reading the library must depend on its own schema, not the writer's build.
    meta = root / key / 'record.json'
    record = json.loads(meta.read_bytes())
    check(record.pop('compile_ms') > 0, 'Missing measured compilation time')
    record.update(version='0.2.9-813d53', build='0.2.9-813d534c4774f88c')
    meta.write_text(json.dumps(record), encoding='utf-8')
    before = meta.read_bytes()
    legacy = dict(udp=18433, http=18432, animation=False, archive=True, locale='en')
    with backend(app, '--history-dir', root, preferences=legacy) as server:
        server.connect()
        entry = server.call('history_view', id=key)
        check(entry['record']['build'] == record['build'] and meta.read_bytes() == before,
              'Viewing an older record rewrote its provenance')
        check(entry['code'] == code and entry['record']['signature'] == job['summary']['sig'],
              'Wrong result after restart')
        check(entry['plan']['steps'] == p['steps'] and entry['layout']['entities'] == drawing['entities'],
              'Archived diagrams do not match the compilation')
        check(not server.call('history_view', id='../' + key)['ok'], 'Invalid ID accepted')
        meta.write_text(json.dumps(dict(record, schema='factorycc.history.v999')), encoding='utf-8')
        check(not server.call('history_view', id=key)['ok'] and server.call('history')['skipped'] == 1,
              'Future history version accepted')
        meta.write_bytes(before)
        (root / key / 'preview.json').write_text('{}', encoding='utf-8')
        check(not server.call('history_view', id=key)['ok'], 'Damaged preview accepted')
        (root / key / 'record.json').write_text('{}', encoding='utf-8')
        index = server.call('history')
        check(index['skipped'] == 1 and not index['entries'], 'Bad record poisoned library')

    blocked = folder / 'file'
    blocked.write_bytes(b'untouched')
    with backend(app, '--history-dir', blocked) as server:
        server.connect()
        p = plan(server)
        job = server.job('compile', snapshot_id=p['snapshot_id'], settings=p['settings'])
        check(job.get('history_error') and not job.get('history_id') and blocked.read_bytes() == b'untouched',
              'Archive failure was not isolated')
        check(server.call('blueprint', result_id=job['result_id'])['code'].startswith('0'),
              'Archive failure blocked delivery')

    library = folder / '有限历史'
    prefs = dict(udp=18433, http=18432, locale='en', animation=False, archive=True,
                 history_dir=str(library), history_limit=1, open_browser=False,
                 notifications=False, idle_minutes=0, theme='amber', log_level='verbose')
    with backend(app, preferences=prefs) as server:
        server.connect()
        def publish():
            p = plan(server)
            result = server.job('compile', snapshot_id=p['snapshot_id'], settings=p['settings'])
            return library / result['history_id']

        personal = publish() / 'notes.txt'
        personal.write_bytes(b'personal')
        older = publish()
        latest = publish()
        check(not older.exists() and (latest / 'blueprint.txt').is_file(), 'Wrong retention order')
        check(personal.read_bytes() == b'personal' and (personal.parent / 'record.json').is_file(),
              'Retention changed a folder containing personal files')


if __name__ == '__main__':
    resource_limits(sys.argv[1])
    with tempfile.TemporaryDirectory(prefix='fcc-history-') as temp:
        across_upgrades(sys.argv[1], Path(temp))
        exercise(sys.argv[1], Path(temp))
