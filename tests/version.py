"""Client identity, locale and search outcome contract on the packaged server."""
import json
from pathlib import Path
import subprocess
import sys

from backend import backend, check


def check_font(server):
    folder = Path(server.env['LOCALAPPDATA']) / '字体 12px'
    command = [server.app, '--export-font', folder]
    for _ in range(2):
        subprocess.run(command, env=server.env, capture_output=True, check=True, timeout=5)
    font = (folder / 'fusion-pixel-12px-monospaced-zh_hans.ttf').read_bytes()
    profile = folder / 'wezterm.lua'
    check(font.startswith(b'\x00\x01\x00\x00') and b'Fusion Pixel 12px Mono zh-Hans' in profile.read_bytes()
          and b'OPEN FONT LICENSE' in (folder / 'LICENSE-pixel.txt').read_bytes(), 'Incomplete pixel font export')
    profile.write_bytes(b'-- personal profile')
    conflict = subprocess.run(command, env=server.env, capture_output=True, timeout=5)
    check(conflict.returncode and profile.read_bytes() == b'-- personal profile', 'Local profile overwritten')


def exercise(server, info):
    check_font(server)
    build = info['build']
    prefix = info['release'] + '-'
    token = build.removeprefix(prefix)
    check(build.startswith(prefix) and len(token) == 16 and all(c in '0123456789abcdef' for c in token),
          'Unexpected pairing key')
    if info['version'] == info['release']:
        check(token == info['commit'][:16], 'Release does not identify its commit')
    else:
        check(info['version'] == prefix + token[:6], 'Unexpected development label')
    check(server.build == build and server.version['FactoryCC'] == info['version'], 'Wrong binary')
    check(f"build:'{build}'".encode() in server.fetch('/app.js'), 'Stale web client')
    check(b'navigator.language' in server.fetch('/locale.js'), 'Missing browser locale')

    for language in ('en-US', 'zh-CN', 'en-GB', 'zh-TW', 'en', 'zh'):
        reply = server.call('hello', language, web_version=build, api=server.api+1)
        english = language.startswith('en')
        check(not reply['ok'] and reply['kind'] == 'api' and
              reply['error'].startswith('API mismatch') == english and
              (reply['diagnostic']['stage'] == 'Connecting to the compiler') == english,
              f'Incorrect build diagnostic for {language}')
    check(server.api == info['api'], 'Wrong API published by the CLI')
    other = build[:-1] + ('1' if build[-1] == '0' else '0')
    for wrong in ({}, dict(web_version=info['release'], api=server.api), dict(web_version=other),
                  dict(mod_version=build, api=server.api), dict(web_version=build, api=server.api, requires=['unknown'])):
        refused = server.call('hello', **wrong)
        check(not refused['ok'] and not refused.get('session') and refused['diagnostic']['compiler']['build'] == build,
              'A missing, incompatible or wrong-transport client was admitted or misdiagnosed')
    compatible = server.call('hello', web_version=other, api=server.api, requires=['history', 'view'])
    check(compatible['ok'] and compatible['session'] and compatible['build'] == build,
          'A different build implementing the same API was refused')
    hello = server.connect()
    health = server.call('health')
    check(health['build'] == build and health['commit'] == info['commit'], 'Service identity mismatch')
    example = server.fetch('/example.json').decode()
    unknown = server.call('prepare', document=json.dumps(dict(json.loads(example), schema_version=999)))
    check(unknown.get('kind') == 'rejected' and unknown['diagnostic']['code'] == 'SNAPSHOT_VERSION' and
          not unknown.get('snapshot_id'), 'Unrecognized snapshot schema interpreted as a valid plan')
    unsupported = server.call('prepare', document=json.dumps(dict(json.loads(example), logistics='fixed')))
    check(unsupported['kind'] == 'rejected' and unsupported['outcome'] == 'unsupported' and
          unsupported['diagnostic']['title'] == 'Not yet supported', 'Unsupported plan reported as a failure')
    bad = server.call('prepare', document='{')
    check(bad['outcome'] == 'failed' and bad['diagnostic']['code'] == 'INVALID_JSON', 'Malformed plan accepted')
    plan = server.call('prepare', document=example)
    check(plan.get('snapshot_id'), plan.get('error'))
    settings = plan['settings']
    settings['fixed_machines'] = True
    search = settings['optimization'] = dict(mode='manual', islands=1, workers=1, rounds=0,
                                             passes=32, samples=2, seed=1, max_area=1)

    def expect(state, outcome):
        job = server.job('compile', snapshot_id=plan['snapshot_id'], settings=settings)
        check(job['state'] == state and job['outcome'] == outcome and
              (state == 'done') == bool(job.get('result_id')) and
              (state == 'done' or (job['diagnostic']['outcome'] == outcome and job['diagnostic']['title'])),
              f'Expected {state} / {outcome}, got {job["state"]} / {job["outcome"]} {job.get("error")}')
        return job

    limit = expect('rejected', 'infeasible')['diagnostic']
    check(limit['code'] == 'AREA_LIMIT' and limit['context']['attempts'] == 0, 'Site limit did not stop search')
    del search['max_area']
    search['passes'] = 1
    partial = expect('done', 'success')
    profile = server.call('view', result_id=partial['result_id'])['profile']
    branches = profile['branches']
    check(profile['attempts'] == 1 and branches['partial_delivery'] and branches['budget_limited']
          and branches['incomplete'] and not branches['sampled'], 'Partial sample counted as a closed branch')
    verified = server.job('verify', result_id=partial['result_id'])
    check(verified['state'] == 'done' and verified['summary']['sig'] == partial['summary']['sig'],
          'Budget-limited solution did not replay')
    # Exclude the sole installation while retaining a site above the proven lower bound.
    search['max_area'] = partial['summary']['body_area'] - 1
    exhausted = expect('exhausted', 'search_exhausted')
    check(exhausted['diagnostic']['context']['attempts'] == 1, 'Search did not use its single trial')
    del search['max_area']
    search['passes'] = 32
    expect('done', 'success')

    # Both example lines use machines supplied before their crafting tech.
    supplied = json.loads(example)
    machine = 'assembling-machine-2'
    supplied['hardware']['locked'][machine] = True
    del supplied['construction']['processes']['craft/' + machine]
    plan = server.call('prepare', document=json.dumps(supplied))
    check(plan.get('snapshot_id'), plan.get('error'))
    job = expect('done', 'success')
    items = job['summary']['construction']['items']
    check(any(i['name'] == machine and i['count'] == 10 for i in items), 'Planned machines changed')
    code = server.call('blueprint', result_id=job['result_id'])['code']
    replay = server.job('verify', result_id=job['result_id'])
    check(code and replay['state'] == 'done' and
          server.call('blueprint', result_id=replay['result_id'])['code'] == code, 'Blueprint replay changed')

    supplied['recipes']['iron-gear-wheel']['enabled'] = False
    locked = server.call('prepare', document=json.dumps(supplied))
    check(locked.get('diagnostic', {}).get('code') == 'RECIPE_LOCKED', 'Locked production recipe accepted')
    check(server.call('disconnect')['ok'], 'Could not disconnect')
    expired = server.call('prepare', document=example)
    check(not expired['ok'] and expired['kind'] == 'session', 'Expired session still usable')
    check(server.connect()['session'] != hello['session'], 'Session reused')


if __name__ == '__main__':
    with backend(sys.argv[1]) as client:
        exercise(client, json.loads(Path(sys.argv[2]).read_bytes()))
