"""S4. Build a separate, opt-in Factorio experiment from a measured S3 case.

No compiler input is rewritten. An unsupported mapping or site is an
unresolved experiment, never a reason to discard the original layout.
"""
import argparse
import base64
from collections import defaultdict
from fractions import Fraction
from hashlib import sha256
import json
from math import dist, isclose
from pathlib import Path
import zlib


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(s):
    return sha256(s.encode()).hexdigest()


def read(path):
    return json.loads(path.read_bytes())


def select(request, observed, stores):
    """Only a unique, unowned spill, after *all* unique direct obligations."""
    units = {u['entity']: (op, u['load']) for op in request['production']['operations'] for u in op['machines']}
    taken = {i for rule in request['controls'] for i in rule['actuators'] + rule['readers']}
    items = {m['id']: m for m in request['materials']}
    selected = []
    for s in stores:
        if s.get('truncated', True) or s.get('joint_receipts') != 'none':
            continue
        receivers = s['receivers']
        if not any(r['released'][1] < r['required_release'] for r in receivers):
            continue
        source = s['source']
        require(source in units and len(s['items']) == 1, f'not a single-product machine #{source}')
        item, = s['items']
        key = item['material']
        outlets = {o['arm']: o for o in item['outlets']}
        require(item['verification'] == 'within_bounds' and set(outlets) == set(s['hands']) ==
                {i for i, e in observed.items() if e.get('pick') == source}, 'incomplete outlet evidence')

        def rate(i, side):
            op, load = units[i]
            ports = [p for p in op['ports'] if p['side'] == side and (side == 'out' or p['net'] == key)]
            require(len(ports) == 1 and ports[0]['net'] == key, f'ambiguous obligation #{i}')
            return Fraction(str(load)) * Fraction(str(ports[0]['amount']))

        spare = rate(source, 'out')
        require(len({r['entity'] for r in receivers}) == len(receivers), 'duplicate obligation')
        direct = set()
        for r in receivers:
            target = r['entity']
            require(r['material'] == key and r['arms'] and all(
                a in outlets and observed[a]['drop'] == target == outlets[a]['destination'] for a in r['arms']),
                'unverified direct receipt')
            direct.update(r['arms'])
            spare -= rate(target, 'in')
        spill = set(outlets) - direct
        require(len(spill) == 1 and spare > 0, f'no unique positive residual #{source}')
        arm, = spill
        end = outlets[arm]['destination']
        require(end == observed[arm]['drop'] and observed[end]['type'] in
                ('transport-belt', 'underground-belt', 'splitter') and arm not in taken and
                not observed[arm]['connections'], f'unavailable or connected arm #{arm}')
        # Recover small integer coefficients only for representable rates.
        hand = outlets[arm]['hand_limit']
        require(hand == observed[arm]['motion']['hand'] and hand > 0, 'unverified hand limit')
        # The debit for one full hand and the largest positive sum must
        # fit a circuit word. The negative balance is checked on replay.
        tick = (spare / 60).limit_denominator((2**31 - 1) // hand)
        require(tick > 0 and isclose(float(60*tick), float(spare), rel_tol=1e-12) and
                tick.denominator + tick.numerator < 2**31, 'unsupported counter range')
        selected.append(dict(arm=arm, source=source, material=key, item=items[key],
                             increment=tick.numerator, debit=tick.denominator, cap=tick.denominator))
    require(selected, 'no measured eligible competition')
    return selected


def item_signal(m):
    return dict(type='item', name=m['prototype'], quality=m['quality'])


Z = dict(type='virtual', name='signal-Z')
G = dict(type='virtual', name='signal-G')


def program(job):
    item = item_signal(job['item'])

    def arithmetic(factor, output):
        return dict(arithmetic_conditions=dict(first_signal=item, operation='*',
                                               second_constant=factor, output_signal=output))

    def emit(signal, value=None):
        if value is None:
            return [dict(signal=signal, copy_count_from_input=True)]
        return [dict(signal=signal, copy_count_from_input=False, constant=value)]

    def decide(signal, op, v, output, other=None):
        logic = dict(conditions=[dict(first_signal=signal, comparator=op, constant=v)], outputs=output)
        if other:
            logic['else_outputs'] = other
        return dict(decider_conditions=logic)

    return {
        'arm': dict(circuit_enabled=True, circuit_read_hand_contents=True, circuit_hand_read_mode=1,
                    circuit_condition=dict(first_signal=item, comparator='>', second_signal=G)),
        'previous': arithmetic(-1, item),
        'pickup': decide(item, '>', 0, emit(item)),
        'cost': arithmetic(-job['debit'], Z),
        'balance': decide(Z, '<', job['cap'], emit(Z), emit(Z, job['cap'])),
        'gate': decide(Z, '>', 0, emit(G, -1)),
        'clock': dict(sections=dict(sections=[dict(index=1, filters=[
            dict(index=1, **Z, quality='normal', comparator='=', count=job['increment'])])])),
    }


def pos(e):
    return e['position']['x'], e['position']['y']


def cells(center, size, direction):
    w, h = size if direction % 8 == 0 else reversed(size)
    x, y = center[0] - w / 2, center[1] - h / 2
    require(x == int(x) and y == int(y), 'off-grid footprint')
    return {(int(x) + i, int(y) + j) for i in range(w) for j in range(h)}


def install(bp, request, observed, hardware, jobs):
    """Stay inside the original envelope. Reuse coverage, never an existing wire."""
    entities = {e['entity_number']: e for e in bp['entities']}
    require(entities.keys() == observed.keys(), 'incomplete physical inspection')
    hw = hardware['items']
    occupied = set()
    poles = []
    for i, e in entities.items():
        raw = observed[i]
        require(e['name'] == raw['name'] and e.get('quality', 'normal') == raw['quality'], 'wrong device')
        tile = cells(pos(e), (raw['width'], raw['height']), raw['direction'])
        require(occupied.isdisjoint(tile), 'overlapping footprint')
        occupied.update(tile)
        if raw['type'] == 'electric-pole':
            poles.append((pos(e), raw['radius']))
    (xl, yl), (xr, yr) = (tuple(map(fn, zip(*occupied))) for fn in (min, max))
    free = {(x, y) for x in range(xl, xr+1) for y in range(yl, yr+1)} - occupied
    powered = {(x, y) for x, y in free if any(max(abs(x+.5-px), abs(y+.5-py)) <= r
                                             for (px, py), r in poles)}
    serial = max(entities)
    watts = 0
    networks = []
    clocks = defaultdict(list)
    added = []

    def reach(i):
        spec = hw[entities[i]['name']]
        quality = entities[i].get('quality', 'normal')
        return (spec if quality == 'normal' else spec['qualities'][quality])['wire']

    def linkable(i, j):
        return dist(pos(entities[i]), pos(entities[j])) <= min(reach(i), reach(j))

    def place(behavior, near):
        nonlocal serial, watts
        kind = {'sections': 'constant-combinator', 'arithmetic_conditions': 'arithmetic-combinator',
                'decider_conditions': 'decider-combinator'}[next(iter(behavior))]
        choices = []
        for name, spec in hw.items():
            if spec['kind'] != kind or spec.get('locked') or hardware['locked'].get(name) or spec['wire'] <= 0:
                continue
            if 'worlds' in spec and request['environment']['surface']['planet'] not in spec['worlds']:
                continue
            w, h = spec['size']
            for direction, a, b in [(0, w, h), (4, h, w)]:
                for x, y in free:
                    p = (x+a/2, y+b/2)
                    if any(dist(p, pos(entities[i])) > min(spec['wire'], reach(i)) for i in near):
                        continue
                    shape = cells(p, (w, h), direction)
                    if shape <= free and (not spec['watts'] or shape & powered):
                        choices.append((sum(dist(p, pos(entities[i])) for i in near), p, direction, name))
        require(choices, 'no local powered placement found')
        _, p, direction, name = min(choices)
        spec = hw[name]
        free.difference_update(cells(p, spec['size'], direction))
        serial += 1
        entities[serial] = dict(entity_number=serial, name=name, position=dict(x=p[0], y=p[1]),
                                direction=direction, control_behavior=behavior)
        bp['entities'].append(entities[serial])
        request['equipment']['installed'].append(dict(entity=serial, prototype=name, quality='normal'))
        watts += spec['watts']
        added.append(serial)
        return serial

    for job in jobs:
        arm = job['arm']
        cb = program(job)
        e = entities[arm]
        require(not e.get('control_behavior'), 'would overwrite an existing control')
        e['control_behavior'] = cb['arm']
        a = place(cb['previous'], [arm])
        b = place(cb['pickup'], [arm, a])
        v = place(cb['cost'], [b])
        z = place(cb['balance'], [v])
        g = place(cb['gate'], [arm, z])
        # A common source may be shared only for the same increment. No
        # feedback, hand, or pickup signal crosses controller boundaries.
        group = clocks[job['increment']]
        for clock, pins in group:
            if any(linkable(i, j) for i in (z,g) for j, _ in pins):
                break
        else:
            clock = place(cb['clock'], [z])
            pins = [(clock, 2)]
            group.append((clock, pins))
            networks.append(pins)
        pins.extend([(z,2), (g,2)])
        networks.extend([[(arm,1), (a,1), (b,1), (g,3)], [(a,4), (b,2)],
                         [(b,3), (v,1)], [(v,3), (z,1), (z,3), (g,1)]])
        req = {k: job[k] for k in ('source','material','increment','debit','cap')}
        req.update(previous=a, pickup=b, cost=v, balance=z, gate=g, clock=clock, account=Z)
        request['controls'].append(dict(id=f'pickup/{arm}', kind='pickup_rate', color='red',
                                        readers=[arm], actuators=[arm], signal=G, requirements=req))
    for pins in networks:
        tree = {pins[0]}
        rest = set(pins[1:])
        while rest:
            edges = ((dist(pos(entities[i]), pos(entities[j])), (i,u), (j,v))
                     for i,u in tree for j,v in rest if linkable(i,j))
            edge = min(edges, default=None)
            require(edge, 'disconnected controller')
            _, p, q = edge
            bp['wires'].append([*p, *q])
            rest.remove(q)
            tree.add(q)
    return dict(added=added, extra_watts=round(watts, 6), controllers=[j['arm'] for j in jobs])


def candidate(folder):
    c, design, report = (read(folder / n) for n in ('request.json', 'design.json', 'report.json'))
    case = read(folder.parent / 'comparison.json')['cases'][folder.name]
    parent = c['identity']
    require(report['passed'] and report['static']['fixed'] == 1 and report['identity'] == parent and
            sha256((folder / 'request.json').read_bytes()).hexdigest() == report['request_digest'] and
            digest(c['blueprint']) == parent['blueprint_digest'] == case['blueprint_digest'] and
            design['verification']['result']['sig'] == case['sig'] == parent['design_id'],
            'S3, static and design must describe the same blueprint')
    require(c['assessment']['signals'] in ('auto', 'strong') and case['runtime']['static']['fixed'] == 1 and
            case['runtime']['environment'] == report['environment'],
            'signals disabled or missing static proof')
    raw = read(folder / report['run'] / 'profile/script-output/fb.json')
    observed = {e['id']: e for e in raw['entities']}
    stores = case['runtime']['service']['competition']['total']['stores']
    jobs = select(c, observed, stores)
    doc = json.loads(zlib.decompress(base64.b64decode(c['blueprint'][1:])))
    bp = doc['blueprint']
    summary = install(bp, c, observed, design['production']['hardware'], jobs)
    bp['label'] = 'S4 - ' + bp.get('label', folder.name)
    code = '0' + base64.b64encode(zlib.compress(json.dumps(doc, separators=(',', ':')).encode(), 9)).decode()
    c['blueprint'] = code
    signature = digest('S4/' + parent['design_id'] + '/' + digest(code))
    c['identity'] = dict(design_id=signature, blueprint_digest=digest(code))
    summary.update(parent=parent, identity=c['identity'].copy(), entities=len(bp['entities']))
    return c, summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('case', type=Path)
    parser.add_argument('out', type=Path)
    args = parser.parse_args()
    c, summary = candidate(args.case)
    args.out.mkdir(parents=True)
    (args.out / 'blueprint.txt').write_text(c['blueprint'], encoding='ascii')
    (args.out / 'experiment.json').write_text(json.dumps(summary, indent=2), encoding='utf-8')
    for mode in ['static', 'cold' if c['startup'] else 'warm']:
        target = args.out / mode
        target.mkdir()
        c['assessment']['mode'] = mode
        c['identity']['request_id'] = digest(c['identity']['design_id'] + '/' + mode)[:32]
        (target / 'request.json').write_text(json.dumps(c, ensure_ascii=False), encoding='utf-8')
    print(json.dumps(summary, ensure_ascii=False))


if __name__ == '__main__':
    main()
