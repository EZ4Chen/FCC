"""Small offline counterexamples for the S5 screen and its observation boundary."""
import base64
from copy import deepcopy
from fractions import Fraction
from hashlib import sha256
import json
import unittest
import zlib

from schedule_risk import deadline, interval, predict, stock_bounds
from review_schedule import measure


def scene():
    def entity(i, name, x, y, direction=0):
        return dict(entity_number=i, name=name, position=dict(x=x+.5, y=y+.5), direction=direction)
    def machine(i, rate, side, n):
        return dict(id=str(i), machine='device', quality='normal', size=[1, 1], bonus=0,
                    speed=rate, cycle=1, crafts=rate, machines=[dict(entity=i, load=rate)],
                    ports=[dict(net='part', side=side, amount=n)])

    bp = dict(entities=[entity(1, 'device', 0, 0), entity(2, 'device', 2, 0),
                        entity(3, 'hand', 1, 0, 12), entity(4, 'hand', 0, 1),
                        entity(5, 'line', 0, 2), entity(6, 'post', -1, 0), entity(7, 'post', 3, 0)],
              wires=[[6, 5, 7, 5], [6, 1, 7, 1], [6, 2, 7, 2]])
    hardware = dict(hand=dict(kind='arm', size=[1, 1], pickup=[0, -1], drop=[0, 1], hand=3, watts=1,
                              rotation=.04, extension=.05),
                    line=dict(kind='belt', size=[1, 1]), post=dict(kind='pole', size=[1, 1], radius=2))
    ops = [machine(1, 3, 'out', 2), machine(2, 1, 'in', 5)]
    design = dict(verification=dict(result=dict(sig='sample')),
                  production=dict(hardware=dict(items=hardware), modules=ops, nets=dict(part=dict(kind='item', stack_size=10))))
    request = dict(identity=dict(design_id='sample'), boundary=dict(ports=[], power=dict(anchor=6)),
                   controls=[], startup=[], production=dict(operations=ops))
    return design, request, bp


def run(case):
    design, request, bp = case
    code = '0' + base64.b64encode(zlib.compress(json.dumps(dict(blueprint=bp)).encode())).decode()
    request['blueprint'] = code
    request['identity']['blueprint_digest'] = sha256(code.encode()).hexdigest()
    before = deepcopy((design, request))
    result = predict(design, request)
    assert before == (design, request)
    return result


class Schedule(unittest.TestCase):
    def test_phase(self):
        def period(at):
            events = {t: 2 for t in range(24, 241, 24)}
            events.update({t: -3 for t in range(33, 241, 40)})
            events[at] = -2
            return stock_bounds(events[t] for t in sorted(events))
        self.assertEqual(period(97), dict(drift=0, initial_needed=3, span=6))
        self.assertEqual(period(121), dict(drift=0, initial_needed=2, span=5))

    def test_envelope(self):
        for ticks in range(1, 12):
            for period in range(1, 9):
                edge = deadline(3, 2, 2, Fraction(60, period), Fraction(60, ticks))
                values = []
                for first in range(1, period+1):
                    deliveries = [3 for _ in range(first, ticks+1, period)]
                    if deliveries:
                        deliveries.insert(1, -2)
                    values.append(stock_bounds(deliveries+[-2]))
                self.assertEqual(edge['early'], values[0])
                self.assertEqual(edge['late'], values[-1])
                self.assertTrue(all(v in (edge['early'], edge['late']) for v in values))

    def test_projection(self):
        self.assertEqual(interval(9, 2, 5), (1, 2))
        self.assertEqual(interval(3, 2, 4), (0, 2))
        case = scene()
        r = run(case)
        self.assertEqual(r['outlets'][0]['verdict'], 'risk')
        self.assertEqual(r['outlets'][0]['spill_range'], [1, 1])
        self.assertEqual([n['color'] for n in r['grid']['signals']], ['red', 'green'])
        case[2]['entities'][3]['override_stack_size'] = 1
        self.assertEqual(run(case)['outlets'][0]['verdict'], 'no_drift_flag')

    def test_missing_power_or_control(self):
        case = scene()
        case[2]['wires'].pop(0)
        self.assertEqual(run(case)['grid']['unpowered'], [2])
        self.assertEqual(run(case)['outlets'][0]['verdict'], 'unknown')
        case = scene()
        case[2]['wires'].append([4, 2, 6, 2])
        self.assertEqual(run(case)['outlets'][0]['verdict'], 'unknown')

    def test_swing_limit(self):
        case = scene()
        case[0]['production']['hardware']['items']['hand']['rotation'] = .005
        row = run(case)['outlets'][0]
        self.assertEqual(row['swing_ticks'], 200)
        self.assertEqual(row['stress_per_second'], .6)
        self.assertEqual(row['verdict'], 'no_drift_flag')

    def test_alternate(self):
        case = scene()
        case[2]['entities'].extend([dict(entity_number=8, name='line', position=dict(x=2.5, y=-1.5)),
                                    dict(entity_number=9, name='hand', position=dict(x=2.5, y=-.5))])
        case[1]['boundary']['ports'].append(dict(entity=8, material='part', role='input'))
        self.assertEqual(run(case)['outlets'][0]['verdict'], 'unknown')

    def test_tower(self):
        case = scene()
        case[2]['entities'].append(dict(entity_number=8, name='tower', position=dict(x=1.5, y=-.5)))
        for op in case[1]['production']['operations']:
            op['beacon'] = dict(name='tower', quality='normal', size=[1, 1], count=1, radius=1, upgrades=[])
        self.assertEqual(run(case)['grid']['towers'], {1: [8], 2: [8]})
        case[2]['entities'][-1]['position']['x'] += 1
        self.assertEqual(run(case)['status'], 'unknown')

    def test_measurement(self):
        row = run(scene())['outlets'][0]
        samples = [dict(tick=60*i, arms={'3': dict(released={'part': i*4}), '4': dict(picked={'part': i*2})},
                        machines={'2': dict(finished=0)}) for i in range(4)]
        self.assertEqual(measure(row, samples)['classification'], 'TP')
        samples[-1]['machines']['2']['finished'] = 1
        self.assertEqual(measure(row, samples)['classification'], 'FP')
        with self.assertRaises(ValueError):
            measure(row, samples[:3])


if __name__ == '__main__':
    unittest.main()
