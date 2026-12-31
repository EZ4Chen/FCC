"""Compare a frozen S5 prediction with a separate, untouched FB run."""
import argparse
import base64
from collections import Counter
from hashlib import sha256
import json
from math import floor, isclose
from pathlib import Path
import zlib

from schedule_layout import require


def measure(row, samples):
    """Positive = sustained diversion, not a failure of the entire factory."""
    key = row['material']
    windows = []
    for left, right in zip(samples, samples[1:]):
        seconds = (right['tick']-left['tick'])/60
        require(seconds > 0, 'unordered samples')

        def counts(arms, field):
            def total(s):
                values = [s['arms'][str(a)] for a in arms]
                require(not any(x.get('unknown') for x in values), 'unidentified item')
                return sum(x[field].get(key, 0) if x[field] else 0 for x in values)
            return total(right)-total(left)

        picked = counts(row['spills'], 'picked')
        missing = []
        details = []
        for r in row['receivers']:
            i = str(r['entity'])
            finished = right['machines'][i]['finished']-left['machines'][i]['finished']
            released = counts(r['arms'], 'released')
            # Compare integral obligations. A fractional craft is not a lost craft.
            required = floor(r['minimum_rate']*seconds + 1e-8)
            if finished < required and released < required*r['units']:
                missing.append(int(i))
            details.append(dict(receiver=int(i), required=required, finished=finished, released=released))
        excess = picked > row['spill_range'][1]*seconds + 1e-8
        windows.append(dict(picked=picked, excess=excess, short=missing, receivers=details))
    require(len(windows) == 3, 'missing measurement window')
    actual = all(w['excess'] for w in windows) and bool(set.intersection(*(set(w['short']) for w in windows)))
    flag = row['verdict'] == 'risk'
    return dict(source=row['source'], predicted=flag, observed=actual,
                classification=('T' if actual == flag else 'F') + ('P' if flag else 'N'), windows=windows)


def review(path):
    def read(name):
        return json.loads((path / name).read_bytes())
    prediction = read('prediction.json')
    request = read('request.json')
    report = read('report.json')
    require(sha256((path/'request.json').read_bytes()).hexdigest() == report['request_digest']
            and prediction['identity'] == request['identity'] == report['identity']
            and sha256(request['blueprint'].encode()).hexdigest() == report['identity']['blueprint_digest']
            and report['mode'] == request['assessment']['mode'], 'wrong FB run')
    run = report['run']
    require(run.startswith('run-') and run[4:].isdigit(), 'unexpected evidence path')
    live = read(Path(run)/'profile/script-output/fb.json')
    require(live['observed'] and live['seed'] == request['environment']['map_seed']
            and live['end_tick'] == report['end_tick'], 'missing live evidence')
    result = dict(acceptance=report['verdict'], reason=report.get('reason'), scope=prediction['status'], outlets=[])
    if prediction['status'] == 'unknown':
        return result
    entities = {e['id']: e for e in live['entities']}
    arms = {str(i): [e.get('pick'), e.get('drop')] for i, e in entities.items() if 'motion' in e}
    require(arms == prediction['arms'], 'arm endpoints')
    # Find the denominator from game entities, independently of FCC grouping.
    exits = {}
    for src, dst in arms.values():
        if src in entities and 'cycle' in entities[src] and dst in entities:
            target = entities[dst]
            exits.setdefault(src, set()).add('machine' if 'cycle' in target else target['type'])
    shared = {src for src, kinds in exits.items() if 'machine' in kinds and
              kinds.intersection({'transport-belt', 'underground-belt', 'splitter'})}
    require(shared == {r['source'] for r in prediction['outlets']}, 'unmatched competition sites')
    grid = prediction['grid']
    require(all(sorted(entities[int(i)]['beacons']) == towers and
                isclose(entities[int(i)]['speed'], grid['speeds'][i]) for i, towers in grid['towers'].items()),
            'tower coverage or speed')
    require(not grid['isolated'] and not grid['unpowered'] and all(
        entities[int(i)].get('network') == live['network'] for i in grid['supplies']), 'power connection')
    bp = json.loads(zlib.decompress(base64.b64decode(request['blueprint'][1:])))['blueprint']
    edges = {tuple(wire) for wire in bp.get('wires', [])}
    actual = {(e['id'], p, j, q) for e in live['entities'] for p, j, q in e['connections']}
    require(actual == edges | {(j, q, i, p) for i, p, j, q in edges}, 'physical wire endpoints')
    require({(i, p) for i, p, _, _ in actual if p != 5} ==
            {tuple(pin) for net in grid['signals'] for pin in net['pins']}, 'predicted signal pins')
    result.update(arms=len(arms), powered=len(grid['supplies']), tower_links=sum(map(len, grid['towers'].values())))
    trace = report.get('service_trace', {})
    samples = trace.get('samples', [])
    for row in prediction['outlets']:
        if row['verdict'] == 'unknown' or len(samples) != 4 or len(report.get('windows', [])) != 3:
            result['outlets'].append(dict(source=row['source'], classification='unknown'))
            continue
        require(trace == live['service_trace'] and samples[0]['tick'] == report['warmup']['end_tick']
                and samples[-1]['tick'] == report['end_tick'] and all(
                    b['tick']-a['tick'] == request['assessment']['window_ticks']
                    for a, b in zip(samples, samples[1:])), 'wrong windows')
        for receiver in row['receivers']:
            i = str(receiver['entity'])
            require(all(b['machines'][i]['finished']-a['machines'][i]['finished'] == w['completions'][i]
                        for a, b, w in zip(samples, samples[1:], report['windows'])), 'completion mismatch')
        result['outlets'].append(measure(row, samples))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('cases', nargs='+', type=Path)
    args = parser.parse_args()
    cases = {p.name: review(p) for p in args.cases}
    counts = Counter(o['classification'] for case in cases.values() for o in case['outlets'])
    print(json.dumps(dict(cases=cases, counts=counts), ensure_ascii=False, indent=2))


if __name__ == '__main__':
    main()
