"""Small control contracts checked against exported blueprints and replay."""
import base64
from copy import deepcopy
import json
import subprocess
import sys
import zlib

from backend import ROOT, backend, check


fixture = json.loads((ROOT / 'tests/history/plans.json').read_bytes())
cases = {case['name']: case for case in fixture['cases']}


def shared():
    return dict(deepcopy(cases['shared']['document']), hardware=fixture['hardware'])


def without_splitters(doc):
    serial = deepcopy(doc)
    items = serial['hardware']['items']
    serial['hardware']['items'] = {k: v for k, v in items.items() if v['kind'] != 'splitter'}
    return serial


def submit(server, doc, passes, **options):
    prep = server.call('prepare', document=json.dumps(doc))
    check(prep.get('snapshot_id'), prep.get('error'))
    settings = {**prep['settings'], **deepcopy(cases['shared']['settings']), **options}
    settings['optimization'].update(workers=1, islands=1, rounds=0, passes=passes)
    return server.job('compile', snapshot_id=prep['snapshot_id'], settings=settings)


def mutate_export(layout, blueprint):
    # The first variants preserve entity and wire counts. The checker must
    # find the changed transfer function, independent of the design stamp.
    samples = [dict(name='original', blueprint=blueprint, valid=True)]

    def copy_for(name):
        bp = deepcopy(blueprint)
        samples.append(dict(name=name, blueprint=bp, valid=False))
        return {e['entity_number']: e.get('control_behavior', {}) for e in bp['entities']}

    if layout.get('feed_shares'):
        share = layout['feed_shares'][0]
        copy_for('debit sign')[share['debit']]['arithmetic_conditions']['second_constant'] = share['total']
        copy_for('premature reset')[share['gate']]['decider_conditions']['conditions'][1]['constant'] -= 1
        hands = share.get('withdrawals', share.get('deposits', []))
        mode = 'circuit_hand_read_mode' if share['arrivals'] in hands else 'circuit_contents_read_mode'
        copy_for('pulse vs hold')[share['arrivals']][mode] = 1
        copy_for('wrong quality')[share['credit']]['arithmetic_conditions']['first_signal']['quality'] = 'rare'
    else:
        r = layout['reserves'][0]['meters'][0]
        gate = r['gate']
        copy_for('disjunction')[gate]['decider_conditions']['conditions'][1]['compare_type'] = 'or'
        masks = copy_for('wrong tank')[gate]['decider_conditions']['conditions']
        ports = [c['first_signal_networks'] for c in masks if c['first_signal']['type'] == 'fluid']
        ports[0].update(ports[1])
        copy_for('clock rate')[r['supply']]['sections']['sections'][0]['filters'][0]['count'] += 1
        copy_for('feedback to a different input')
        wire = next(w for w in samples[-1]['blueprint']['wires'] if w[0] == w[2] == r['clock'])
        wire[2] = r['debit']
    # The target comes from the installed demands even if the entire
    # implementation and every control wire disappeared together.
    copy_for('all controls omitted')
    omitted = samples[-1]['blueprint']
    for entity in omitted['entities']:
        entity.pop('control_behavior', None)
    omitted['wires'] = [w for w in omitted['wires'] if w[1] == 5]
    audit = subprocess.run([sys.argv[2]], input=json.dumps(dict(layout=layout, samples=samples)),
                           text=True, capture_output=True, timeout=5)
    check(audit.returncode == 0, audit.stderr)
    check(json.loads(audit.stdout)['audit']['actuators'] > 0, 'empty export audit')


def compile_plan(server, doc, passes=16, **options):
    result = submit(server, doc, passes, **options)
    check(result['state'] == 'done', result.get('error'))
    rid = result['result_id']
    view = server.call('view', result_id=rid)
    check(view['profile']['attempts'] <= passes, 'trial budget exceeded')
    code = server.call('blueprint', result_id=rid)['code']
    blueprint = json.loads(zlib.decompress(base64.b64decode(code[1:])))['blueprint']
    replay = server.job('verify', result_id=rid)
    check(replay['state'] == 'done' and replay['summary']['sig'] == result['summary']['sig'],
          'control layout changed on replay')
    signal = result['summary']['signals']
    check(signal == replay['summary']['signals'], 'signal audit changed on replay')
    if signal['links']:
        f = signal['feedback']
        check(f['scope'] == 'local_response' and f['max_ticks'] <= 240 and not f['violations']
              and f['observed'] + f['inconclusive'] == f['actuators']
              and f['actuators'] + f['static_only'] == signal['audit']['actuators'] > 0,
              'feedback mismatch ' + str(f))
        meters = view['layout'].get('transfer_limits', [])
        outlets = [r for r in meters if 'source' not in r]
        check(f['static_only'] == len(meters) - len(outlets), 'unexpected static-only actuator')
        if outlets and len(outlets) == f['actuators']:
            # The first gate opens on tick 1. Its pulse is sent on tick 2,
            # and the balance recovers when t * increment > debit.
            recovered = sum(r['debit'] // r['increment'] + 1 < f['max_ticks'] for r in outlets)
            check(f['observed'] == recovered, 'outlet pulse recovery mismatch ' + str(f))
        if view['layout'].get('feed_shares'):
            check(f['components'] == 1 + signal['audit']['clocks'] and not f['inconclusive'],
                  'pickup loop or independent clock component lost')
            if signal['mode'] == 'strong':
                probe = f['shortage']
                check(probe['arrivals'] >= 2 and probe['feeds'] and not probe['outside_envelope']
                      and probe['max_deviation'] <= 1, 'settled delivery drifted ' + str(probe))
        elif signal['audit']['clocks'] == 2 and not view['layout']['reserves']:
            check(f['components'] == 2, 'independent clock loops merged')
    controls = {e['entity_number']: e.get('control_behavior', {}) for e in blueprint['entities']}
    if len(sys.argv) > 2 and (view['layout'].get('feed_shares') or
                              any(len(r.get('meters', [])) == 2 for r in view['layout']['reserves'])):
        mutate_export(view['layout'], blueprint)
    for path in view['layout']['paths']:
        for fork in path.get('branches', []):
            if not fork.get('balanced'):
                continue
            check(signal['audit']['balanced_forks'] > 0, 'no physical distribution audit')
            check(any(b['balanced'] and b['splitter'] == fork['splitter']
                      for b in result['summary']['branch_flows']), 'report lost balanced split')
            if len(sys.argv) > 2:
                samples = [dict(valid=True, name='balanced', blueprint=blueprint)]
                for field, value in [('output_priority', 'left'), ('filter', 'iron-plate')]:
                    copy = deepcopy(blueprint)
                    copy['entities'][fork['splitter'] - 1][field] = value
                    samples.append(dict(valid=False, name=field, blueprint=copy))
                doc = dict(layout=view['layout'], samples=samples)
                audit = subprocess.run([sys.argv[2]], input=json.dumps(doc), text=True, capture_output=True, timeout=5)
                check(audit.returncode == 0, audit.stderr)
    if options.get('regulation') == 'quota' and options.get('signals') == 'strong':
        audit = signal['audit']
        check(audit['quota_targets'] == audit['capacity_limited'] + audit['clocks'] == 2,
              'terminal clocks and installed capacity did not cover both targets')
    return view['layout'], controls, blueprint.get('wires', [])


def withdrawals(server):
    # Two branches share one inlet. Only upstream machines have spare capacity.
    doc = shared()
    doc['modules'].pop(0)
    del doc['nets']['input']
    doc['nets']['mid']['supply'] = 2
    for row in doc['modules'][:]:
        product = row['ports'][1]['net']
        key = 'inter-' + product
        final = deepcopy(row)
        final['recipe'] = final['id'] = 'fin-' + product
        final['cycle'] = final['speed']
        final['ports'][0]['net'] = row['ports'][1]['net'] = key
        doc['nets'][key] = dict(doc['nets']['mid'], supply=0)
        doc['modules'].append(final)
    for mode in ('off', 'quota'):
        layout, controls, _ = compile_plan(server, doc, signals='strong', regulation=mode,
                                          input_layout='centralized')
        shares = layout.get('feed_shares', [])
        check(not layout['quota_wires'] and len(shares) == 2, 'a full-load terminal erased upstream sharing')
        belt, = (p for p in layout['paths'] if p['key'] == 'mid')
        first = min(belt['assets'].index(t[1]) for t in belt['taps'] if t[3] < 0)
        for share in shares:
            check(belt['assets'].index(share['stock']) <= first, 'inaccessible tail cleared the common credit')
            check((share['item'], share['part'], share['total']) == ('mid', 1, 2)
                  and all(controls[i]['circuit_enabled'] for i in share['pickups']), 'wrong physical share')
    # Swap headroom to the terminals. Their clocks cannot allocate a
    # shortage on the upstream belt, even with saturated upstream rows.
    for row in doc['modules']:
        row['cycle'] = row['speed'] / (2 if row['id'].startswith('fin-') else 1)
    # An audited 1:1 fork can allocate the common inlet by itself. Also
    # require the metered solution when no physical split is available.
    serial = without_splitters(doc)
    for request in (doc, serial):
        layout, _, _ = compile_plan(server, request, signals='strong', regulation='quota',
                                    input_layout='centralized')
        check(layout['quota_wires'], 'proportional sharing replaced the completion ceiling')
        belt, = (p for p in layout['paths'] if p['key'] == 'mid')
        taps = [(asset, hand) for _, asset, hand, amount in belt['taps'] if amount < 0]
        check(len(taps) == 2, 'missing common inlet pickup')
        shares = layout.get('feed_shares', [])
        if request is serial or shares:
            check(len(shares) == 2 and all((s['item'], s['part'], s['total']) == ('mid', 1, 2) for s in shares)
                  and sorted(i for s in shares for i in s['pickups']) == sorted(i for _, i in taps),
                  'a completion ceiling replaced proportional sharing')
        else:
            fork, = belt.get('branches', [])
            check(fork['balanced'] and fork['incoming'] == 2 and fork['rate'] == fork['onward'] == 1
                  and sum(asset in fork['assets'] for asset, _ in taps) == 1
                  and all(belt['assets'].index(asset) > belt['assets'].index(fork['splitter']) for asset, _ in taps),
                  'completion clocks require separate equal pickup branches')
    layout, _, _ = compile_plan(server, doc, signals='strong', regulation='quota', input_layout='centralized',
                                input_rules={'mid': {'edge': 'left', 'through': True}})
    local = {t[2] for p in layout['paths'] if p['key'] == 'mid' for t in p['taps'] if t[3] < 0}
    check(any('continuation' in p for p in layout['ports']) and len(local) == 2 and
          len(layout.get('feed_shares', [])) == 2 and
          all(set(m.get('withdrawals', [])) == local for m in layout['feed_shares']),
          'pass-through goods credited a local pickup')


def balanced_fork(server):
    # One producer, two goals and four separate pickup rows. A priority
    # output or an unmetered serial route cannot witness this contract.
    doc = shared()
    for row in doc['modules'][1:]:
        row.update(count=4, cycle=2.5)
    layout, _, wires = compile_plan(server, doc, signals='none', limit=2)
    mid, = (p for p in layout['paths'] if p['key'] == 'mid')
    branch, = mid['branches']
    check(branch['balanced'] and branch['rate'] == branch['onward'] == 1, 'wrong physical share')
    check('output_priority' not in layout['entities'][branch['splitter'] - 1] and
          not layout.get('feed_shares') and all(w[1] == 5 for w in wires), 'priority or redundant controller')
    goals = [set(), set()]
    for machine, asset, _, amount in mid['taps']:
        if amount < 0:
            goals[int(asset in branch['assets'])].add(layout['machines'][machine - 1][0])
    check(all(len(group) == 1 for group in goals) and goals[0] != goals[1], 'fork cut a delivery in half')


def fluid_plan():
    doc = shared()
    doc['nets']['mid'] = dict(supply=0., demand=0., kind='fluid', temperature=25.)
    for i, row in enumerate(doc['modules']):
        role = 'input' if i else 'output'
        row['fluid_ports'] = [dict(index=1, x=1.5, y=3.5 if i else -.5, direction=0, filter='mid',
                                   role=role, categories=['default'], flow_direction=role,
                                   pipeline=dict(limit=320, bounds=[-1.2, -1.2, 1.2, 1.2]))]
    return doc


def network(wires, pin):
    pins = {pin}
    while True:
        size = len(pins)
        for a, i, b, j in wires:
            if (a, i) in pins or (b, j) in pins:
                pins.update(((a, i), (b, j)))
        if size == len(pins):
            return pins


def shared_outlet(server):
    # A single source feeds a local machine and an external customer.
    # There is no return. Only an actual excess draw needs regulation.
    for fluid in (False, True):
        doc = fluid_plan() if fluid else shared()
        doc['modules'].pop()
        del doc['nets']['B']
        doc['nets']['mid']['demand'] = 1.
        prep = server.call('prepare', document=json.dumps(doc))
        check(prep['outlet_rules']['mid']['automatic'] == 0, 'acyclic branch requested stock')
        options = dict(allowed_devices=cases['steam']['settings']['allowed_devices']) if fluid else {}
        layout, controls, _ = compile_plan(server, doc, **options)
        check(not layout['retention'] and not layout['reserves'], 'rate competition requested storage')
        if fluid:
            check(controls[2].get('read_recipe_finished'), 'an unbounded fluid draw stole the outlet')
        else:
            if layout.get('feed_shares'):
                share, = layout['feed_shares']
                check((share['item'], share['part'], share['total']) == ('mid', 1, 2),
                      'the installed controller omitted the belt outlet')
            else:
                path, = (p for p in layout['paths'] if p['key'] == 'mid')
                fork, = path['branches']
                outlet, = (p for p in layout['ports'] if p['item'] == 'mid' and p['role'] == 'output')
                splitter = layout['entities'][fork['splitter'] - 1]
                check(fork['balanced'] and 'output_priority' not in splitter and 'filter' not in splitter
                      and fork['incoming'] == 2 and fork['rate'] == fork['onward'] == outlet['required_rate'] == 1
                      and path['assets'][-1] == int(outlet['entity_id']) and 'continuation' not in outlet
                      and [t[1] in fork['assets'] for t in path['taps'] if t[3] < 0] == [True],
                      'an internal withdrawal bypassed the outlet split')
            # The same external order must count in a serial controller
            # when the available devices cannot implement a physical split.
            layout, _, _ = compile_plan(server, without_splitters(doc), **options)
            shares = layout.get('feed_shares', [])
            check(len(shares) == 1 and (shares[0]['item'], shares[0]['part'], shares[0]['total']) == ('mid', 1, 2),
                  'the share denominator omitted the belt outlet')
        doc['modules'][1]['cycle'] = doc['modules'][1]['speed']
        layout, _, wires = compile_plan(server, doc, signals='none', **options)
        check(not layout['retention'] and not layout.get('feed_shares') and not layout['quota_wires']
              and all(w[1] == 5 for w in wires), 'a saturated branch acquired a circuit')


def inventory(server):
    devices = dict(cases['steam']['settings']['allowed_devices'], tanks=['storage-tank'])
    rules = [dict(fluid='mid', minimum=100, consumers=['a'])]
    doc = fluid_plan()

    def inspect(mode, machine, timed):
        layout, controls, wires = compile_plan(server, doc, allowed_devices=devices, regulation=mode,
                                                reserves=rules)
        target = controls[machine]
        expected = {r['fluid']: r['minimum'] for r in rules}
        if timed:
            expected['signal-T'] = 0
        check(target['circuit_enabled'] and target.get('read_recipe_finished', False) == timed,
              'machine lost its control or gained an unwanted clock')
        signal = target['circuit_condition']['first_signal']['name']
        gates = [(i, cb['decider_conditions']) for i, cb in controls.items() if 'decider_conditions' in cb]
        check(len(layout['reserves']) == len(rules) and len(gates) == int(len(expected) > 1),
              'expected one enable decision per actuator')
        if not gates:
            check(expected == {signal: target['circuit_condition']['constant']}, 'wrong direct stock test')
            return
        gate, program = gates[0]
        tests = program['conditions']
        check(len(tests) == len(expected) and all(t['comparator'] == '>' for t in tests)
              and all(t['compare_type'] == 'and' for t in tests[1:])
              and {t['first_signal']['name']: t['constant'] for t in tests} == expected,
              'wrong intersection of stock and clock conditions')
        check(program['outputs'][0]['signal']['name'] == signal and (gate, 3) in network(wires, (machine, 1)),
              'gate does not enable its machine')
        stock = network(wires, (gate, 2))
        for rule in layout['reserves']:
            check((rule['reader'], 2) in stock, 'disconnected tank')
            if timed:
                meter, = rule['meters']
                check(meter['gate'] == gate and (meter['clock'], 3) in network(wires, (gate, 1))
                      and (meter['debit'], 1) in network(wires, (machine, 1)), 'clock wiring mismatch')

    inspect('off', 2, True)  # competition adds a clock even without an explicit quota
    doc['modules'] = doc['modules'][1:2]
    doc['nets'] = dict(mid=dict(doc['nets']['mid'], supply=1), A=doc['nets']['A'])
    inspect('off', 1, False)
    inspect('quota', 1, True)
    row = doc['modules'][0]
    row['fluid_ports'].append(dict(row['fluid_ports'][0], index=2, y=-.5, filter='other'))
    row['ports'].append(dict(row['ports'][0], net='other'))
    doc['nets']['other'] = dict(doc['nets']['mid'])
    rules.append(dict(fluid='other', minimum=57, consumers=['a']))
    inspect('off', 1, False)
    inspect('quota', 1, True)

    # Signals omit temperature. Simultaneously distinguish two tank readings
    # of the same fluid and two clocks whose gates share both input buses.
    row['count'] = row['crafts'] = doc['nets']['A']['demand'] = 2
    for i, temp in enumerate((25, 85)):
        key = rules[i]['fluid']
        name = rules[i]['fluid'] = f'mid|{temp}'
        doc['nets'][name] = dict(doc['nets'].pop(key), supply=2, temperature=temp, prototype='mid')
        next(p for p in row['ports'] if p['net'] == key)['net'] = name
        row['fluid_ports'][i].update(filter='mid', minimum_temperature=temp, maximum_temperature=temp)
    layout, controls, wires = compile_plan(server, doc, 12, allowed_devices=devices, regulation='quota',
                                           reserves=rules)
    meters = layout['reserves'][0]['meters']
    tanks = {r['minimum']: r['reader'] for r in layout['reserves']}
    check(len(meters) == 2 and set(tanks) == {57, 100}, 'missing independent controls')
    for meter in meters:
        gate = meter['gate']
        conditions = controls[gate]['decider_conditions']['conditions']
        check(len(conditions) == 3, 'a temperature or clock test is missing')
        for test in conditions:
            selected = test['first_signal_networks']
            check(selected['red'] != selected['green'], 'a predicate read the sum of both wires')
            color = 1 if selected['red'] else 2
            pins = network(wires, (gate, color))
            if test['first_signal']['type'] == 'fluid':
                check([i for i in tanks.values() if (i, color) in pins] == [tanks[test['constant']]],
                      'stock from another temperature affected the decision')
            else:
                check([m for m in meters if (m['clock'], color + 2) in pins] == [meter],
                      'completion credit leaked across machines')


def rate_limit(server):
    doc = shared()
    doc['modules'] = doc['modules'][1:2]
    doc['nets'] = dict(mid=dict(doc['nets']['mid'], supply=1), A=doc['nets']['A'])
    row, = doc['modules']

    def nominal(**limits):
        layout, controls, _ = compile_plan(server, doc, 8, regulation='quota', **limits)
        check(layout['machines'][0][2] == row['crafts'], 'changed planned load')
        signal = controls[1]['circuit_condition']['first_signal']
        increment, = [item['count'] for cb in controls.values()
                      for section in cb.get('sections', {}).get('sections', [])
                      for item in section['filters'] if item['name'] == signal['name']]
        ops = [cb['arithmetic_conditions'] for cb in controls.values() if 'arithmetic_conditions' in cb]
        cost, = [-op['second_constant'] for op in ops if op['operation'] == '*'
                 and op['first_signal'] == controls[1]['recipe_finished_signal']]
        check(any(op['operation'] == '%' and op['second_constant'] == 4 * cost for op in ops),
              'lost the bounded catch-up window')
        return 60 * increment / cost

    check(nominal() == nominal(input_limits={'mid': 1}) == nominal(input_limits={'mid': 2}) == 1,
          'more available supply increased the target rate')
    rejected = submit(server, doc, 8, regulation='quota', input_limits={'mid': .5})
    check(rejected['outcome'] == 'infeasible' and rejected['diagnostic']['code'] == 'INPUT_LIMIT',
          'fixed plan exceeded its input ceiling')
    row['bonus'] = .25
    row['ports'][1]['amount'] = doc['nets']['A']['demand'] = 1.25
    check(nominal(input_limits={'mid': 2}) == 1.25, 'wrong productivity completion rate')
    row['bonus'] = 0
    row['ports'][1]['amount'] = 1
    rate = row['crafts'] = doc['nets']['A']['demand'] = doc['nets']['mid']['supply'] = .73123457
    check(rate * .9999 < nominal(input_limits={'mid': rate}) <= rate, 'unsafe clock rounding')
    row['crafts'] = doc['nets']['A']['demand'] = doc['nets']['mid']['supply'] = .01
    slow = submit(server, doc, 8, regulation='quota')
    check(slow['state'] == 'done', 'a short probe rejected a slow but valid quota')
    feedback = slow['summary']['signals']['feedback']
    check(feedback['inconclusive'] == 1 and not feedback['violations'] and not feedback['observed'],
          'a single opening was reported as recovery')


if __name__ == '__main__':
    with backend(sys.argv[1]) as client:
        client.connect()
        withdrawals(client)
        balanced_fork(client)
        shared_outlet(client)
        inventory(client)
        rate_limit(client)
