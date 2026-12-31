"""Small independent examples for the optional S4 experiment."""
from copy import deepcopy
import unittest

import pickup_control as s4


class PickupTest(unittest.TestCase):
    def setUp(self):
        self.observed = {}
        self.bp = dict(entities=[], wires=[[50, 5, 51, 5], [50, 2, 51, 2]])
        self.hw = dict(items={}, locked={})
        self.request = dict(controls=[], equipment=dict(installed=[]),
                            materials=[dict(id='part', prototype='component', quality='rare')],
                            production=dict(operations=[]))

        def entity(i, kind, x, y, width=1, **fields):
            self.bp['entities'].append(dict(entity_number=i, name=kind, position=dict(x=x, y=y)))
            self.observed[i] = dict(name=kind, type=kind, width=width, height=width, quality='normal',
                                    direction=0, connections=[], **fields)

        # Geometry includes a 3x3 beacon in the nearest part of the available
        # space, a power anchor, a pole used as a relay, and unrelated wires.
        entity(50, 'electric-pole', .5, .5, radius=4.5)
        entity(51, 'electric-pole', 10.5, 9.5, radius=4.5)
        entity(44, 'beacon', 5.5, 3.5, width=3)
        entity(41, 'arm', 4.5, 5.5, pick=12, drop=40, motion=dict(hand=2))
        entity(40, 'transport-belt', 4.5, 6.5)
        entity(21, 'arm', 2.5, 4.5, pick=12, drop=13)
        entity(22, 'arm', 2.5, 6.5, pick=12, drop=14)
        for i, x, y, load, amount in [(12, 2.5, 5.5, 2, 3), (13, 2.5, 3.5, 1, 4), (14, 2.5, 7.5, .5, 1)]:
            entity(i, 'producer', x, y)
            self.request['production']['operations'].append(dict(
                machines=[dict(entity=i, load=load)],
                ports=[dict(side='out' if i == 12 else 'in', net='part', amount=amount)]))
        for k, width, watts in [('arm', 1, 10), ('constant-combinator', 1, 0),
                                ('arithmetic-combinator', 2, 450), ('decider-combinator', 2, 520)]:
            self.hw['items'][k] = dict(kind=k, wire=8, size=[1, width], watts=watts)
        self.store = dict(source=12, hands=[41, 21, 22], truncated=False, joint_receipts='none',
                          items=[dict(material='part', verification='within_bounds', outlets=[
                              dict(arm=i, destination=self.observed[i]['drop'], hand_limit=2) for i in (41, 21, 22)])],
                          receivers=[dict(entity=13, material='part', arms=[21], released=[2, 3], required_release=4),
                                     dict(entity=14, material='part', arms=[22], released=[1, 1], required_release=1)])

    def jobs(self):
        return s4.select(self.request, self.observed, [self.store])

    def test_obligations_and_sites(self):
        jobs = self.jobs()
        a, = jobs
        self.assertEqual((a['arm'], a['increment'], a['debit']), (41, 1, 40))
        before = deepcopy(self.bp)
        result = s4.install(self.bp, self.request, self.observed, self.hw, jobs)
        self.assertEqual(result['extra_watts'], 2460)
        self.assertEqual(self.bp['wires'][:2], before['wires'])
        used = set()
        for k, e in enumerate(self.bp['entities']):
            i = e['entity_number']
            if i in self.observed:
                dims = [self.observed[i]['width'], self.observed[i]['height']]
                if i != 41:
                    self.assertEqual(e, before['entities'][k])
                else:
                    self.assertEqual(e['control_behavior']['circuit_condition']['first_signal']['quality'], 'rare')
            else:
                dims = self.hw['items'][e['name']]['size']
                if e['name'] == 'constant-combinator':
                    f = e['control_behavior']['sections']['sections'][0]['filters'][0]
                    self.assertEqual(f['quality'], 'normal')
            shape = s4.cells(s4.pos(e), dims, e.get('direction', 0))
            self.assertTrue(used.isdisjoint(shape))
            used |= shape

    def test_decline_uncertain_or_taken(self):
        for key, value in [('joint_receipts', 'some'), ('truncated', True)]:
            original = self.store[key]
            self.store[key] = value
            with self.assertRaises(ValueError):
                self.jobs()
            self.store[key] = original
        self.observed[41]['connections'] = [[1, 50, 1]]
        with self.assertRaises(ValueError):
            self.jobs()

    def test_no_unpowered_site(self):
        self.observed[50]['radius'] = self.observed[51]['radius'] = .5
        with self.assertRaisesRegex(ValueError, 'powered placement'):
            s4.install(self.bp, self.request, self.observed, self.hw, self.jobs())


if __name__ == '__main__':
    unittest.main()
