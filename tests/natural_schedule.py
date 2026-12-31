"""Replay signed mixed-lane designs from factorybench.py. No search or trace inputs."""
from collections import Counter, defaultdict
from hashlib import sha256
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

from factorybench import EXE, read, save, check

# External metering conditions only. None of these names reach the predictor.
RUNS = [('mixed-fraction', 'mixed-fraction', {}), ('phase', 'mixed-fraction', {'left': {'phase': 12}}),
        ('pulse', 'mixed-fraction', {'left': {'batch': 3}, 'right': {'batch': 3}}),
        ('mixed-saturated', 'mixed-saturated', {}), ('mixed-spider', 'mixed-spider', {})]


def events(trace):
    return [(t, arm, key, after, before) for t, arm, key, after, before in trace['changes'] if after > before]


def compare(predicted, measured):
    a, b = events(predicted), events(measured)
    # One-to-one, monotone matching within a physical hand and material.
    # Never count a matching neighbour twice or silently drop unmatched work.
    def groups(rows):
        result = defaultdict(list)
        for tick, arm, key, *_ in rows:
            result[arm, key].append(tick)
        return result
    pa, pb = groups(a), groups(b)
    matched = {}
    for tolerance in (0, 1, 5, 15):
        count = 0
        for k, left in pa.items():
            right = pb[k]
            j = 0
            for t in left:
                while j < len(right) and right[j] < t - tolerance:
                    j += 1
                if j < len(right) and right[j] <= t + tolerance:
                    j += 1
                    count += 1
        matched[tolerance] = count
    def stats(trace):
        drops = Counter(before for t, _, _, after, before in trace['changes'] if not after and t > 25200)
        return dict(pickups=len(events(trace)), drops_420_600=drops,
                    crafts_420_600=Counter(i for t, i, _ in trace['crafts'] if t > 25200),
                    total_crafts=Counter(i for _, i, _ in trace['crafts']))
    first = {str(k): [pa[k][0], pb[k][0]] for k in sorted(pa.keys() | pb.keys()) if pa[k] and pb[k]}
    return dict(forecast=stats(predicted), game=stats(measured), matched_pickups=matched,
                first_pickup=first, exact_pickup_with_held=sum((Counter(a) & Counter(b)).values()),
                exact_crafts=sum((Counter((x[0], x[1]) for x in predicted['crafts']) &
                                  Counter((x[0], x[1]) for x in measured['crafts'])).values()))


def prepare(args, name, source, feed):
    root = args.work / name
    root.mkdir()
    design = read(args.source / source / 'design.json')
    original = read(args.source / source / 'request.json')
    spec = dict(ticks=36000, full_loaders=True, inputs={str(v['entity']) + '/' + v['lane']: feed[v['lane']]
                                    for v in original['boundary']['ports'] if v.get('lane') in feed})

    def run(options):
        raw = subprocess.check_output([args.app.with_name('bench_request' + EXE), '--natural'],
                                      input=json.dumps(dict(design=design, scenario=options)).encode(), timeout=60)
        report = json.loads(raw)
        forecast, req = report['forecast'], report['request']
        check(req['blueprint'] == original['blueprint'] and not req['controls'], 'Changed installation')
        check(forecast.get('status') == 'estimate', str(forecast.get('reason')))
        return forecast, req

    trace, req = run(spec)
    plain, _ = run(dict(spec, reuse=False))
    check(all(trace[k] == plain[k] for k in ('changes', 'crafts', 'finished', 'choices', 'alternative')
              if k in trace or k in plain), 'Cycle skip changed a prediction')
    req['assessment'].update(mode='warm', pickups=spec)
    save(root / 'forecast.json', trace)
    save(root / 'request.json', req)
    return dict(blueprint_digest=req['identity']['blueprint_digest'], cycles=trace['cycles'],
                work=trace['work'], uncompressed_work=plain['work'], choices=trace['choices'],
                alternatives=trace.get('alternative'), cycle_check=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for k in ('source', 'app', 'fb', 'game', 'work'):
        ap.add_argument('--' + k, required=True, type=lambda s: Path(s).resolve())
    args = ap.parse_args()
    os.environ['FACTORIO_EXE'] = str(args.game)
    os.environ.pop('FACTORIO_MODS', None)
    args.work.mkdir(parents=True)
    # Freeze every forecast before any game process starts.
    results = {k: prepare(args, k, plan, feed) for k, plan, feed in RUNS}
    for k, row in results.items():
        folder = args.work / k
        proc = subprocess.run([args.fb / ('FactoryBench' + EXE), 'verify', folder], timeout=180)
        req = read(folder / 'request.json')
        game = read(folder / 'report.json')
        check(game['identity'] == req['identity'] and
              game['request_digest'] == sha256((folder / 'request.json').read_bytes()).hexdigest() and
              game['verdict'] in ('passed', 'failed') and game['static']['fixed'] == 1 and
              (proc.returncode == 0) == game['passed'], 'Wrong/missing acceptance')
        data = game['service_trace']['pickups']
        check(data['observed'] == 36000 and not data.get('truncated') and len(game['windows']) == 3,
              'Incomplete FB trace')
        row.update(compare(read(folder / 'forecast.json'), data))
        row.update(verdict=game['verdict'], reason=game.get('reason'))
        print(k, row['forecast'], row['game'], row['matched_pickups'], flush=True)
        save(args.work / 'comparison.json', results)
    if any(row['verdict'] != 'passed' for row in results.values()):
        sys.exit('One or more FB acceptance failures. See comparison.json.')


if __name__ == '__main__':
    main()
