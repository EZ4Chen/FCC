"""Opt-in real FP -> FCC -> independent FactoryBench comparison. Uses only isolated profiles."""
import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import os
import shutil
import subprocess
import sys
import zipfile

from backend import backend, check, ROOT
from schedule_risk import predict

FIXTURES = ROOT / 'tests' / 'bench'
EXE = '.exe' if os.name == 'nt' else ''


def read(path):
    return json.loads(path.read_bytes())


def save(path, obj):
    path.write_text(json.dumps(obj, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')


def collect(args, inputs, build, capture):
    """Use FP's test hook only for solving. The capture runs without the test Mod."""
    root = args.work / ('capture' if capture else 'solve')
    profile, mods = root / 'profile', root / 'mods'
    scenario = profile / 'scenarios' / 'bench'
    scenario.mkdir(parents=True)
    mods.mkdir()
    game_data = args.game.parents[2] / 'data'
    config = root / 'config.ini'
    config.write_text(f'[path]\nread-data={game_data.as_posix()}\nwrite-data={profile.as_posix()}\n'
                      '[other]\nenable-crash-log-uploading=false\n', encoding='utf-8')
    enabled = {'base', 'factoryplanner'}
    builtin = {read(path)['name'] for path in game_data.glob('*/info.json')} - {'core'}
    if 'recycler' in builtin:
        enabled.add('recycler')
    shutil.copyfile(args.fp, mods / args.fp.name)
    if capture:
        enabled.add('factorycc')
        shutil.copyfile(args.mod, mods / args.mod.name)
        # The test scenario calls the exact same capture function as the Mod.
        with zipfile.ZipFile(args.mod) as package:
            prefix = args.mod.stem + '/scripts/'
            check(f'build="{build}"' in package.read(prefix + 'build.lua').decode(),
                  'The Mod and the native executable have different build IDs')
            scripts = scenario / 'scripts'
            scripts.mkdir()
            for name in package.namelist():
                if name.startswith(prefix) and name.endswith('.lua'):
                    (scripts / Path(name).name).write_bytes(package.read(name))
    else:
        enabled.add('factoryplanner-test')
        hook = mods / 'factoryplanner-test'
        hook.mkdir()
        save(hook / 'info.json', dict(name=hook.name, title='FP benchmark input', author='FactoryCC',
                                     version='1.0.0', factorio_version='2.1', dependencies=['base', 'factoryplanner']))
        shutil.copyfile(FIXTURES / 'runner.lua', hook / 'runner.lua')
    save(mods / 'mod-list.json', dict(mods=[dict(name=k, enabled=k in enabled) for k in sorted(builtin | enabled)]))
    shutil.copyfile(FIXTURES / 'control.lua', scenario / 'control.lua')
    # Escape the JSON as a Lua string, including any quotes in recipe data.
    (scenario / 'inputs.lua').write_text('return ' + json.dumps(json.dumps(inputs), ensure_ascii=False), encoding='utf-8')
    cmd = [args.game, '--config', config, '--mod-directory', mods, '--test-scenario', 'bench',
           '--test-ticks', '60', '--map-gen-seed', str(args.map_seed)]
    with (root / 'game.log').open('wb') as log:
        subprocess.run(cmd, cwd=root, check=True, timeout=120, stdout=log, stderr=subprocess.STDOUT,
                       creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    return {key: read(profile / 'script-output' / (key + '.json')) for key in inputs}


def static_check(args, name, view, code, signature):
    folder = args.work / name
    folder.mkdir()
    # Export the real acceptance contract after a second, signed-design replay.
    raw = subprocess.check_output([args.app.with_name('bench_request' + EXE)],
                                  input=view['document'].encode(), timeout=60)
    request = json.loads(raw)
    identity = request['identity']
    check(request['blueprint'] == code and identity['design_id'] == signature and
          identity['blueprint_digest'] == sha256(code.encode()).hexdigest(), 'Replayed blueprint changed')
    (folder / 'request.json').write_bytes(raw)
    # Freeze S5 before the first FB observation. No selection or scoring feedback.
    prediction = predict(json.loads(view['document']), request)
    save(folder / 'prediction.json', prediction)
    done = subprocess.run([args.fb / ('FactoryBench' + EXE), 'verify', folder], stdout=subprocess.PIPE, timeout=180)
    report = read(folder / 'report.json')
    check(report['schema'] == 'factorybench.report.v1' and
          (report.get('mode') == 'static' or ('mode' not in report and not report['passed'])) and
          report['identity'] == identity and report['request_digest'] == sha256(raw).hexdigest() and
          report['passed'] == (report['verdict'] == 'passed') and done.returncode == (0 if report['passed'] else 1),
          'Unmatched FactoryBench static evidence')
    if report['passed']:
        check(report['static']['fixed'] == 1 and
              report['environment']['map_seed'] == request['environment']['map_seed'] == args.map_seed
              and all(report['environment']['mods'].get(k) == v for k, v in request['environment']['mods'].items()),
              'Static evidence or environment mismatch')
    return report, request, prediction


def outcome(report):
    return {k: report[k] for k in ('verdict', 'reason', 'static', 'first', 'startup_probe', 'warmup', 'end_tick',
                                    'request_digest', 'environment',
                                    'unit', 'windows', 'stock_drift', 'service') if k in report}


def compare(summary, measured, request):
    timing = summary.get('delivery_timing', {})
    predictions = timing.get('nominal', {}).get('deliveries', {})
    first = measured.get('first', {}).get('delivered', {})
    windows = measured.get('windows', [])
    outputs = {}
    for key, target in summary['targets'].items():
        row = outputs[key] = {'target_per_second': target}
        if key in predictions and not timing.get('truncated'):
            est = predictions[key]
            row['predicted_per_second'] = est['delivered_per_second']
            row['predicted_first_seconds'] = est.get('first_seconds')
        if key in first:
            row['first_seconds'] = first[key] / 60
        if len(windows) == 3:
            row['measured_per_second'] = [w['delivered'][key] for w in windows]
            row['net_per_second'] = [w['net_manufactured'][key] for w in windows]
            row['worst_fraction'] = min(row['measured_per_second']) / target
            # Accounting explains a short window without changing its verdict.
            row['stock_delta'] = [w['stock_delta'][key] for w in windows]
            row['balance_residual'] = [
                (w['supplied'].get(key, 0) + w['net_manufactured'][key] - w['delivered'][key]) * w['seconds']
                - w['stock_delta'][key] for w in windows]
    machines = {}
    if len(windows) == 3:
        for op in request['production']['operations']:
            for machine in op['machines']:
                entity = str(machine['entity'])
                machines[entity] = dict(recipe=op['recipe'], planned_crafts_per_second=machine['load'],
                                        finished_per_second=[w['completions'][entity] / w['seconds'] for w in windows])
    forecast = 'truncated' if timing.get('truncated') else 'nominal' if predictions else 'unavailable'
    return dict(outputs=outputs, machines=machines, forecast=forecast,
                forecast_warmup_seconds=timing.get('warmup_seconds'),
                forecast_window_seconds=timing.get('window_seconds'))


def exercise(args, server, name, case, snapshot):
    plan = server.call('prepare', document=json.dumps(snapshot))
    if 'snapshot_id' not in plan:
        return dict(stage='prepare', error=plan.get('error'), checks_passed=False)
    settings = plan['settings']
    settings.update(fixed_machines=True, input_layout=case.get('input_layout', 'distributed'), limit=12,
                    signals=case.get('signals', 'auto'), regulation='off', delivery='belt')
    # Preserve each original search budget regardless of the FB verdict.
    opt = dict(mode='manual', workers=2, islands=1, rounds=0, samples=2,
               auto_workers=False, auto_limit=False, feedback=True, shape='auto',
               intensity='standard', seed=42, guide='off', passes=case.get('passes', 32))
    if not case.get('default_budget'):
        settings['optimization'] = opt
    if 'max_area' in case:
        opt['max_area'] = case['max_area']
    job = server.job('compile', snapshot_id=plan['snapshot_id'], settings=settings)
    if job['state'] != 'done':
        return dict(stage='compile', outcome=job['outcome'], error=job.get('error'), checks_passed=False)
    key, summary = job['result_id'], job['summary']
    view = server.call('view', result_id=key)
    code = server.call('blueprint', result_id=key)['code']
    profile = view['profile']
    check(profile['attempts'] <= case.get('default_budget', opt['passes']) and summary['targets'] == case['targets'],
          f'{name}: changed search budget or production targets')
    static, request, prediction = static_check(args, name, view, code, summary['sig'])
    # Keep all replays in the private run directory, out of source control.
    (args.work / name / 'design.json').write_text(view['document'], encoding='utf-8')
    row = dict(stage='static', settings=settings, sig=summary['sig'], blueprint_digest=static['identity']['blueprint_digest'],
               area=summary['body_area'], entities=summary['entities'], branches=summary['branches'],
               direct=summary.get('direct_transfers', {}).get('count', 0),
               search={k: profile[k] for k in ('attempts', 'valid', 'unique_layouts', 'routes', 'total_ms')},
               independent=outcome(static), checks_passed=static['passed'],
               scheduling={k: v for k, v in prediction.items() if k in ('status', 'outlets', 'reason')})
    if case.get('input_layout') == 'mixed':
        paired = [p for p in request['boundary']['ports'] if 'lane' in p]
        check(paired and all(n == 2 for n in Counter(p['entity'] for p in paired).values()),
              'Missing paired boundary in mixed regression')
        row['service_analysis'] = summary['service_analysis']
        check(all(any(j['entity'] == p['entity'] and j['material'] == p['material'] and
                      j['kind'] == p['lane'] + '_lane' for j in request['service']['junctions']) for p in paired),
              'Boundary lane lacks matching service')
    measured = {'verdict': 'not_run'}
    if name in args.run:
        # Verify ONE existing result. Never let the dynamic verdict select or compile a different design.
        mode = 'cold' if summary['startup'] else 'warm'
        run = server.job('verify', accept=mode, result_id=key, timeout=1900)
        recorded = run.get('diagnostic', {}).get('context', {}).get('details', {}).get('measurement')
        if run.get('assessment'):
            recorded = run['assessment']['attempts'][-1].get(mode)
        if recorded:
            check(recorded['identity']['design_id'] == summary['sig'] and recorded['mode'] == mode and
                  recorded['identity']['blueprint_digest'] == row['blueprint_digest'], 'Measured a different blueprint')
            measured = outcome(recorded)
            if 'environment' in measured and 'environment' in static:
                check(measured['environment'] == static['environment'], 'Different measurement environment')
            if recorded['verdict'] == 'passed':
                check(len(recorded.get('windows', [])) == 3 and recorded['static']['fixed'] == 1 and
                      recorded['environment']['map_seed'] == args.map_seed, 'Incomplete runtime evidence')
                if case.get('input_layout') == 'mixed':
                    check(all(f"{p['entity']}/{p['lane']}" in w['inlets']
                              for w in recorded['windows'] for p in paired), 'Missing lane measurements')
        else:
            measured = dict(verdict='error', reason=run.get('error', 'Missing run evidence'))
        row['stage'] = mode
        row['checks_passed'] &= run.get('outcome') == 'success' and measured['verdict'] == 'passed'
    row['runtime'] = measured
    row.update(compare(summary, measured, request))
    return row


def main():
    cases = read(FIXTURES / 'cases.json')
    optional = read(FIXTURES / 'mixed.json')
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('app', 'game', 'fb', 'fp', 'work'):
        parser.add_argument('--' + name, required=True, type=lambda value: Path(value).resolve())
    parser.add_argument('--mod', type=Path, help='matching FCC Mod zip (default: build tree)')
    parser.add_argument('--map-seed', type=int, default=1, help='seed for both captures and all FB measurements')
    parser.add_argument('--case', action='append', choices=cases.keys() | optional.keys(), help='select one case, repeatable')
    parser.add_argument('--run', action='append', choices=cases.keys() | optional.keys(), default=[], help='also run the real measurement for this case')
    args = parser.parse_args()
    check(0 <= args.map_seed < 2**32, 'Invalid Factorio map seed')
    if args.case:
        cases = {name: (cases | optional)[name] for name in args.case}
    check(set(args.run) <= cases.keys(), '--run must be in the selected cases')
    if not args.mod:
        bundle = args.app.parents[2] / 'mod'
        [args.mod] = bundle.glob('factorycc_*.zip')
    args.work.mkdir(parents=True, exist_ok=False)
    os.environ['FACTORIO_EXE'] = str(args.game)
    os.environ.pop('FACTORIO_MODS', None)
    with backend(args.app, '--fb', args.fb) as server:
        hello = server.connect()
        plans = collect(args, cases, server.build, False)
        snapshots = collect(args, plans, server.build, True)
        report = dict(build=server.build, commit=hello['commit'], map_seed=args.map_seed, requested_runs=args.run,
                      fixtures={p.name: sha256(p.read_bytes()).hexdigest() for p in sorted(FIXTURES.iterdir())
                                if p.suffix in ('.lua', '.json')},
                      observer={p.name: sha256(p.read_bytes()).hexdigest()
                                for p in sorted((args.fb / 'mods' / 'factorybench').glob('*.lua'))},
                      fp=sha256(args.fp.read_bytes()).hexdigest(), mod=sha256(args.mod.read_bytes()).hexdigest(),
                      fb=sha256((args.fb / ('FactoryBench' + EXE)).read_bytes()).hexdigest(),
                      game=read(args.game.parents[2] / 'data/base/info.json')['version'], cases={})
        for name, case in cases.items():
            row = report['cases'][name] = exercise(args, server, name, case, snapshots[name])
            report['counts'] = {kind: dict(Counter(r.get(kind, {}).get('verdict', 'not_run')
                                                  for r in report['cases'].values()))
                                for kind in ('independent', 'runtime')}
            save(args.work / 'comparison.json', report)
            print(name, row.get('stage'), row.get('independent', {}).get('verdict', '-'),
                  row.get('runtime', {}).get('verdict', '-'), row.get('error', ''), flush=True)
    failures = [name for name, row in report['cases'].items() if not row['checks_passed']]
    if failures:
        sys.exit('Review comparison.json for ' + ', '.join(failures))


if __name__ == '__main__':
    main()
