"""Fixed-budget regression and independent replay through the player's HTTP API."""
import argparse
import json
import os
from unittest.mock import patch
from pathlib import Path

from backend import ROOT, backend, check, digest

HISTORY = ROOT / 'tests/history'


def save(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes((json.dumps(value, ensure_ascii=False, indent=2) + '\n').encode())


def failed(stage, reply):
    return dict(stage=stage, outcome=reply['outcome'], code=reply['diagnostic']['code'], error=reply['error'])


def measure(server, case, fixture, designs):
    doc = dict(case['document'], hardware=fixture['hardware'])
    if case.get('priced'):
        doc['construction'] = fixture['construction']
    plan = server.call('prepare', document=json.dumps(doc, separators=(',', ':')))
    if not plan.get('snapshot_id'):
        return failed('prepare', plan)
    settings = plan['settings']
    # The immutable historical inputs predate the manufacturing model.
    pinned = dict(case['settings'])
    if case.get('priced'):
        pinned = dict(space_preference='balanced', tile_work=0, inventory_recovery=1,
                      production_horizon=3600) | pinned
    for name, value in settings.items():
        check(name in pinned or value == 0, f'Unpinned backend setting {name}')
    settings.update(pinned)
    job = server.job('compile', snapshot_id=plan['snapshot_id'], settings=settings)
    if job['state'] != 'done':
        return failed('compile', job)
    summary = job['summary']
    view = server.call('view', result_id=job['result_id'])
    profile, layout = view['profile'], view['layout']
    code = server.call('blueprint', result_id=job['result_id'])['code']
    check(code and summary['construction']['items'] and summary['body_area'] and profile['attempts'],
          'Incomplete blueprint, bill of materials, area or search measurements')
    replay = server.job('verify', result_id=job['result_id'])
    verified = (replay['state'] == 'done' and replay['summary']['sig'] == summary['sig'] and
                server.call('blueprint', result_id=replay['result_id'])['code'] == code)
    bill = {item['name'] + '@' + item['quality']: item['count'] for item in summary['construction']['items']}
    identity = dict(signature=summary['sig'], blueprint_hash=digest(code.encode()))
    if verified:
        designs[case['name']] = dict(**identity, document=view['document'])
    return dict(**identity, stage='verify', outcome=job['outcome'], verified=verified, area=summary['body_area'],
                span=summary['body_span'], entities=summary['entities'], bill=bill,
                variable_us=summary['construction']['variable_us'] if case.get('priced') else None,
                attempts=profile['attempts'], valid=profile['valid'], unique=profile['unique_layouts'],
                logical_expansions=profile.get('logical_route_expansions'),
                round_limits=[r['limits'] for r in profile.get('allocation', {}).get('rounds', [])],
                routes=profile['routes'], expansions=profile['route_expansions'], total_ms=profile['total_ms'],
                bounded_routes=profile['bounded'], bounded_layouts=profile['proven_skips'],
                direct=sum(bool(p.get('direct')) for p in layout.get('paths', [])),
                shared=sum(bool(group) for group in layout.get('feed_shares', [])))


def accepted(row, case):
    if case['expect'] != 'success':
        return row['outcome'] == 'infeasible' and row.get('code') == case['expect']
    return (row['outcome'] == 'success' and row.get('verified') and row['attempts'] <= case['budget'] and
            ('max_area' not in case or row['area'] <= case['max_area']) and
            ('max_variable_us' not in case or row['variable_us'] <= case['max_variable_us']))


def compare(row, old):
    change = {}
    if row['outcome'] != old['outcome'] or row.get('code') != old.get('code'):
        for key in ('outcome', 'code'):
            change[key] = [old.get(key), row.get(key)]
    if row.get('verified') and old.get('verified'):
        for key in ('area', 'entities', 'variable_us', 'attempts', 'valid', 'unique', 'routes',
                    'expansions', 'total_ms', 'direct', 'shared'):
            if row.get(key) is not None and old.get(key) is not None:
                change[key] = round(row[key] - old[key], 3)
        before, after = old['bill'], row['bill']
        change['bill'] = {k: after.get(k, 0) - before.get(k, 0) for k in sorted(before.keys() | after.keys())
                          if before.get(k, 0) != after.get(k, 0)}
    return change


def replay_designs(server, paths, fixture, checksum):
    expected = {case['name'] for case in fixture['cases'] if case['expect'] == 'success'}
    for path in paths:
        data = json.loads(path.read_bytes())
        check(data['fixture'] == checksum and set(data['cases']) == expected, f'Wrong replay set in {path}')
        for name, case in data['cases'].items():
            reply = server.call('prepare', document=case['document'])
            check('restored' in reply, f'{path} {name}: {reply.get("error", "not restored")}')
            saved = reply['restored']
            check(saved['assessment']['passed'] and saved['summary']['sig'] == case['signature'],
                  f'{path} {name}: assessment or physical signature changed')
            code = server.call('blueprint', result_id=saved['result_id'])['code']
            check(digest(code.encode()) == case['blueprint_hash'], f'{path} {name}: blueprint changed')
        print(f'{data["platform"]} -> {server.version["Platform"]}: {len(expected)} designs verified')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--app', required=True, type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--report', type=Path)
    mode.add_argument('--replay', nargs='+', type=Path)
    parser.add_argument('--designs', type=Path)
    parser.add_argument('--capture', action='store_true', help='record history only, never used by CTest')
    parser.add_argument('--check-reuse', action='store_true',
                        help='compare paths, allocation and independent replay with the acceleration disabled')
    args = parser.parse_args()
    raw = (HISTORY / 'plans.json').read_bytes()
    fixture, checksum = json.loads(raw), digest(raw)
    check(fixture['schema'] == 1 and fixture['cases'], 'Invalid history fixture')
    references = {}
    if not args.capture:
        for path in sorted(HISTORY.glob('baseline-*.json')):
            reference = json.loads(path.read_bytes())
            check(reference['fixture'] == checksum, f'Different fixture in {path}')
            references[reference['build']] = reference['cases']
        check(references, 'No historical measurements')
    rows, designs, failures = {}, {}, []
    with backend(args.app) as server:
        hello = server.connect()
        if args.replay:
            replay_designs(server, args.replay, fixture, checksum)
            return
        for case in fixture['cases']:
            name = case['name']
            check(name not in rows, f'Duplicate case {name}')
            row = rows[name] = measure(server, case, fixture, designs)
            if not accepted(row, case):
                failures.append(name)
            print(name, row['outcome'], row.get('code', ''), 'area', row.get('area'),
                  'trials', row.get('attempts'), 'ms', row.get('total_ms'), row.get('error', ''))
    if args.check_reuse:
        check('FCC_TEST_DISABLE_REUSE' not in os.environ, 'First pass must have reuse enabled')
        with patch.dict(os.environ, FCC_TEST_DISABLE_REUSE='1'), backend(args.app) as cold:
            cold.connect()
            for case in fixture['cases']:
                name = case['name']
                reference = measure(cold, case, fixture, {})
                row = rows[name]
                for key in ('stage', 'outcome', 'code', 'verified', 'blueprint_hash', 'bill', 'area',
                            'attempts', 'valid', 'unique', 'round_limits', 'logical_expansions'):
                    check(row.get(key) == reference.get(key), f'{name}: reuse changed {key}')
                if row.get('verified'):
                    check(row['expansions'] <= row['logical_expansions'] == reference['expansions'],
                          f'{name}: invalid expansion accounting')
        print('Reuse equivalence checked for', len(rows), 'plans')
    info = dict(build=server.build, commit=hello['commit'], fixture=checksum, platform=server.version.get('Platform'))
    report = dict(**info, cases=rows)
    if references:
        report['changes'] = {build: {name: compare(row, old[name]) for name, row in rows.items()}
                             for build, old in references.items()}
    save(args.report, report)
    if not args.capture:
        check(not failures, f'History regression: {failures}')
    if args.designs:
        save(args.designs, dict(**info, cases=designs))


if __name__ == '__main__':
    main()
