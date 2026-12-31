"""Exercise the packaged backend with synthetic multi-ingredient contracts."""
import json
import sys
from collections import defaultdict
from pathlib import Path

from backend import ROOT, backend, check


def measure(server, quantities, layout, rules=None, arms=None, count=1, load=1, groups=False):
    fixture = json.loads((ROOT / 'tests/history/plans.json').read_bytes())
    case = next(c for c in fixture['cases'] if c['name'] == 'fast-input')
    doc = dict(case['document'], hardware=fixture['hardware'])
    machine, = doc['modules']
    machine['count'] = count
    machine['crafts'] *= load
    doc['nets']['building']['demand'] *= load
    machine['ports'] = [p for p in machine['ports'] if p['side'] == 'out']
    doc['nets'] = {k: v for k, v in doc['nets'].items() if v['demand']}
    for i, amount in enumerate(quantities):
        key = f'input-{i}'
        machine['ports'].append(dict(net=key, side='in', amount=amount))
        doc['nets'][key] = dict(kind='item', supply=machine['crafts'] * amount, demand=0, stack_size=100)
    if groups:
        # Two different consumers, each taking its own material.
        other = dict(machine, id='other', recipe='other')
        other['ports'] = [dict(net='part', side='out', amount=1), machine['ports'].pop()]
        doc['nets']['part'] = dict(doc['nets']['building'])
        doc['modules'].append(other)
    plan = server.call('prepare', document=json.dumps(doc))
    settings = dict(plan['settings'], **case['settings'])
    settings.update(input_layout=layout, input_speed=15)
    if arms:
        settings['allowed_devices']['arms'] = arms
    if rules:
        settings['input_rules'] = rules
    job = server.job('compile', snapshot_id=plan['snapshot_id'], settings=settings)
    check(job['state'] == 'done', job.get('error', 'No solution'))
    k = job['result_id']
    code = server.call('blueprint', result_id=k)['code']
    replay = server.job('verify', result_id=k)
    check(replay['state'] == 'done' and server.call('blueprint', result_id=replay['result_id'])['code'] == code,
          'Inlet choices changed on replay')
    analysis = job['summary'].get('service_analysis', {})
    if count > load and not groups:
        check(analysis.get('status') == 'unresolved' and not analysis['competing_goals'],
              'A peak scenario became a verdict or interchangeable machines became rivals')
        for row in analysis['loads']:
            check(abs(row['minimum'] - (load - count + 1) / 16) < 1e-8 and
                  abs(row['maximum'] - 1 / 16) < 1e-8, 'Lost the load interval')
        check(len(analysis['loads']) == count and {p['priority'] for p in analysis['priority_probes']} == {'first','last'},
              'Missing independent dispatch scenarios')
        for port in job['summary']['ports']:
            if port.get('full_speed_excess', 0) > 0:
                check(port['item'] in analysis['peak_exposure'], 'No capacity witness for the overloaded side')
    layout = server.call('view', result_id=k)['layout']
    by_port = defaultdict(list)
    for port in layout['ports']:
        if port['role'] == 'input':
            by_port[int(port['entity_id'])].append(port)
    return by_port, layout


def exercise(server):
    # A single receiver with one output. Eleven simultaneous withdrawals
    # require six physical inlets if every eligible pair shares a belt.
    ports, layout = measure(server, [4] * 11, 'mixed')
    check(sorted(map(len, ports.values())) == [1, 2, 2, 2, 2, 2], 'Lost a lane pair')
    paths = {path['key']: path for path in layout['paths']}
    arms = set()
    for ident, records in ports.items():
        if len(records) == 1:
            check('lane' not in records[0], 'Unpaired half inlet')
            continue
        check({v['lane'] for v in records} == {'left', 'right'}, 'Reused the same lane')
        left, right = sorted(records, key=lambda v: v['lane'])
        route = paths[left['item']]
        other = paths[right['item']]
        check(route['assets'] == other['assets'] and route['assets'][0] == ident, 'Routes diverged')
        check(route['taps'][0][1:3] == other['taps'][0][1:3], 'Different pickups')
        arm = route['taps'][0][2]
        arms.add(arm)
        check(not layout['entities'][arm - 1].get('use_filters'), 'Hand excludes a lane')
        marker = layout['entities'][left['marker_id'] - 1]
        signals = marker['control_behavior']['sections']['sections'][0]['filters']
        check([s['name'] for s in signals] == [left['item'], right['item']], 'Reversed inlet label')
        check(all(v['capacity'] == 7.5 and v['required_rate'] == 0.25 for v in records), 'Wrong lane rate')
    check(len(arms) == 5, 'A hand served multiple belts')
    # 2.5 machines are built as three physical consumers. Their nominal
    # combined rate must not grow to three times the recipe rate.
    rows, line = measure(server, [4, 4], 'mixed', count=3, load=2.5)
    check(len(rows) == 1 and len(line['machines']) == 3, 'Missed a shared multi-machine inlet')
    streams = [p for p in line['paths'] if p['key'].startswith('input-')]
    check(len(streams) == 2 and streams[0]['assets'] == streams[1]['assets'], 'Split the shared strip')
    for path in streams:
        check(len(path['taps']) == 3 and abs(sum(t[3] for t in path['taps']) + .625) < 1e-8,
              'Rounded away the fractional machine assignment')
        check(abs(path['full_speed']['draw'] - .75) < 1e-8, 'Ignored installed capacity')
    check(all(abs(v['required_rate'] - .625) < 1e-8 and abs(v['full_speed_draw'] - .75) < 1e-8
              for v in next(iter(rows.values()))), 'Wrong inlet stress scenario')
    busy, _ = measure(server, [44, 4], 'mixed', count=3, load=2.5)
    heavy = next(v for pair in busy.values() for v in pair if v['item'] == 'input-0')
    check(abs(heavy['required_rate'] - 6.875) < 1e-8 and abs(heavy['full_speed_excess'] - .75) < 1e-8,
          'Peak overload must be reported separately from planned demand')
    grouped, plant = measure(server, [4, 4], 'mixed', count=2, load=2, groups=True)
    streams = [p for p in plant['paths'] if p['key'].startswith('input-')]
    check(len(grouped) == 1 and len(streams) == 2 and streams[0]['assets'] == streams[1]['assets'],
          'No continuous inlet across independent consumers')
    for path in streams:
        check(len(path['taps']) == 2, 'Lost a consumer')
        for _, _, arm, _ in path['taps']:
            hand = plant['entities'][arm - 1]
            check(hand['use_filters'] and hand['filters'][0]['name'] == path['key'],
                  'Missing bus pickup filter')
    separate, _ = measure(server, [4] * 11, 'distributed')
    check(len(separate) == 11 and all('lane' not in v[0] for v in separate.values()), 'Changed ordinary inputs')
    # An 8/s ingredient needs both lanes of a 15/s inlet.
    heavy, _ = measure(server, [128, 4, 4], 'mixed')
    check(any(len(v) == 1 and v[0]['item'] == 'input-0' and 'lane' not in v[0]
              for v in heavy.values()), 'Half lane overbooked')
    slow, _ = measure(server, [32, 32], 'mixed', arms=['inserter'])
    check(len(slow) == 2, 'Shared hand overbooked')
    sides, _ = measure(server, [4, 4], 'mixed', {'input-0': dict(edge='top'), 'input-1': dict(edge='left')})
    check({v[0]['edge'] for v in sides.values()} == {'top', 'left'}, 'Changed a requested edge')


if __name__ == '__main__':
    with backend(Path(sys.argv[1])) as client:
        client.connect()
        exercise(client)
