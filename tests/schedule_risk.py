"""S5. Pre-observation, read-only diagnostic for a finished FCC layout."""
import argparse
from fractions import Fraction
import json
from math import ceil, floor
from pathlib import Path
import zlib

from schedule_layout import BELTS, Layout, require


def number(value):
    return Fraction(str(value))


def stock_bounds(events):
    """Known, ordered changes. Include the initial state. No guessed prefill."""
    low = high = level = 0
    for change in events:
        level += change
        low, high = min(low, level), max(high, level)
    return dict(drift=level, initial_needed=-low, span=high-low)


def interval(total, rate, count):
    # Projection of sum x=total, 0<=x_i<=rate within this measured speed group.
    require(0 < total <= count*rate + number('1e-9'), 'inconsistent group')
    total = min(total, rate*count)
    return max(0, total-(count-1)*rate), min(total, rate)


def rates(op):
    return interval(number(op['crafts']), number(op['speed'])/number(op['cycle']), len(op['machines']))


def deadline(batch, need, spill, speed, cadence):
    """One direct period at the required cadence, in an ideal pooled inventory.

    An unblocked periodic source finishes floor or ceil(speed/cadence)
    batches. Divert once at the first completion. Collapse all subsequent
    receipts into one monotone segment. No global common period or tick loop.
    """
    ratio = speed / cadence
    def test(n):
        first = batch if n else 0
        return stock_bounds([first, -min(first, spill), batch*max(n-1, 0), -need])
    return dict(period_seconds=float(1/cadence), late=test(floor(ratio)), early=test(ceil(ratio)))


def output_bounds(g, op, key, batch):
    """Intersect the group total with each direct-only sibling's sink cut.

    Count each receiving inventory once, even with parallel hands. Alternative
    feeds cannot increase a receiver's consumption. A belt voids this cap.
    """
    capacity = batch*number(op['speed'])/number(op['cycle'])
    caps = {}
    for m in op['machines']:
        i = m['entity']
        sinks = {g.arms[a][1] for a in g.out[i]}
        caps[i] = capacity
        if sinks and sinks <= g.ops.keys():
            use = sum(rates(g.ops[j])[1]*number(p['amount']) for j in sinks
                      for p in g.ops[j]['ports'] if p['side'] == 'in' and p['net'] == key)
            caps[i] = min(capacity, use)
    total = batch*number(op['crafts'])
    slack = sum(caps.values()) - total
    require(slack >= -number('1e-9'), 'unresolved group balance')
    return {i: (max(0, cap-max(0, slack)), min(cap, total)) for i, cap in caps.items()}


def assess(g, source, arms, projected):
    op = g.ops[source]
    outputs = [p for p in op['ports'] if p['side'] == 'out']
    require(len(outputs) == 1 and not op['bonus'] and 'risk_horizon' not in g.ir, 'non-fixed output')
    key = outputs[0]['net']
    net = g.ir['nets'][key]
    require(net['kind'] == 'item' and 'spoil' not in net and not any(
        'qualities' in pin for m in g.ir['modules'] for pin in m['ports'] if pin['net'] == key), 'variable item')
    batch = number(outputs[0]['amount'])
    require(batch > 0 and batch.denominator == 1, 'non-integral output')
    direct = sorted({g.arms[a][1] for a in arms if g.arms[a][1] in g.ops})
    spills = [a for a in arms if g.kind[g.arms[a][1]] in BELTS]
    touched = set(arms) | {source} | set(direct)
    require(not g.grid['unpowered'] and not g.grid['isolated'], 'unresolved power')
    require(not touched.intersection(g.wired) and not any(
        touched.intersection(c['actuators']) for c in g.request['controls']), 'control dependencies')
    require(all(g.arms[a][1] in direct or a in spills for a in arms), 'additional storage')
    require(all(not g.entities[a].get('filters') and not g.spec[a].get('full') for a in arms), 'conditional pickup')
    require(not g.request['startup'], 'startup dependencies')
    # Independent projections give an outer interval, not a joint witness.
    if op['id'] not in projected:
        projected[op['id']] = output_bounds(g, op, key, batch)
    low, high = projected[op['id']][source]
    nominal = batch*number(g.load[source])
    demand, cadence, recipients = [], [], []
    for j in direct:
        for a in g.into[j]:
            i = g.arms[a][0]
            if i != source:
                other = g.origins[i]
                require(other and None not in other and key not in other, 'possible alternative feed')
        material = [pin for pin in g.ops[j]['ports'] if pin['net'] == key and pin['side'] == 'in']
        require(len(material) == 1, 'ambiguous input')
        n = number(material[0]['amount'])
        require(n > 0 and n.denominator == 1, 'non-integral demand')
        lower, upper = rates(g.ops[j])
        low -= n*upper
        high -= n*lower
        nominal -= n*number(g.load[j])
        demand.append(int(n))
        cadence.append(lower)
        recipients.append(dict(entity=j, minimum_rate=float(lower), units=int(n),
                               arms=[a for a in arms if g.arms[a][1] == j]))
    require(high >= 0 and nominal >= -number('1e-9'), 'inconsistent throughput')
    hand = {a: min(g.spec[a]['hand'], g.entities[a].get('override_stack_size', g.spec[a]['hand']),
                   net['stack_size']) for a in spills}
    require(min(hand.values()) > 0, 'unknown hand')
    # At most one fresh lot per mandatory cycle, per available swing and
    # per production event. Do not combine different arms' speed and grip.
    frequency = max(cadence)
    require(frequency > 0, 'no individual cycle forced')
    capacity = number(op['speed'])/number(op['cycle'])
    def stress(a):
        pulse = min(int(batch), hand[a])
        period = 2*g.half_swing_ticks(a)
        return pulse*min(frequency, capacity, Fraction(60, period)), pulse, period, a
    pressure, pulse, period, arm = max(map(stress, spills))
    margin = high-pressure
    row = dict(material=key, receivers=recipients, spills=spills, source_batch=int(batch),
               nominal_spill=float(nominal), spill_range=[float(max(0, low)), float(high)],
               stress_arm=arm, swing_ticks=period, diverted_units=pulse, stress_per_second=float(pressure),
               drift_margin=float(margin), verdict='risk' if margin < -number('1e-9') else 'no_drift_flag')
    if len(direct) == 1:
        row['deadline'] = deadline(int(batch), demand[0], pulse, capacity, frequency)
    return row


def predict(design, request):
    result = dict(scope='direct_and_belt', identity=request['identity'], outlets=[])
    try:
        g = Layout(design, request)
        projected = {}
        result.update(grid=g.grid, arms=g.arms)
        for i in sorted(g.ops):
            arms = g.out[i]
            destinations = {g.kind[g.arms[a][1]] for a in arms}
            if 'machine' not in destinations or not destinations.intersection(BELTS):
                continue
            try:
                row = assess(g, i, arms, projected)
            except (ValueError, KeyError, ArithmeticError) as e:
                row = dict(verdict='unknown', reason=str(e))
            result['outlets'].append(dict(source=i, **row))
        result['status'] = 'screened' if result['outlets'] else 'no_matching_inventory'
    except (ValueError, KeyError, ArithmeticError, TypeError, IndexError, zlib.error) as e:
        result.update(status='unknown', reason=str(e), outlets=[])
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('case', type=Path)
    args = parser.parse_args()
    def read(name):
        return json.loads((args.case / name).read_bytes())
    print(json.dumps(predict(read('design.json'), read('request.json')), indent=2))


if __name__ == '__main__':
    main()
