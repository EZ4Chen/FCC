"""S5 geometry. Only the final FCC artifact and its acceptance contract enter here."""
import base64
from collections import Counter, defaultdict, deque
from hashlib import sha256
import json
from math import atan2, ceil, floor, hypot, tau
import zlib

BELTS = {'belt', 'tunnel', 'splitter'}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def rotate(x, y, direction):
    require(direction in (0, 4, 8, 12), 'non-cardinal orientation')
    for _ in range(direction // 4):
        x, y = -y, x
    return x, y


def component(edges, start):
    seen, pending = {start}, [start]
    while pending:
        for v in edges[pending.pop()]:
            if v not in seen:
                pending.append(v)
                seen.add(v)
    return seen


def modules(e):
    return Counter({(u['name'], u.get('quality', 'normal')): u['count'] for u in e['upgrades']})


def installed(e):
    result = Counter()
    for u in e.get('items', []):
        key = u['id']['name'], u['id'].get('quality', 'normal')
        result[key] += sum(s.get('count', 1) for s in u['items']['in_inventory'])
    return result


class Layout:
    def __init__(self, design, request):
        identity = request['identity']
        require(design['verification']['result']['sig'] == identity['design_id'] and
                sha256(request['blueprint'].encode()).hexdigest() == identity['blueprint_digest'], 'identity mismatch')
        bp = json.loads(zlib.decompress(base64.b64decode(request['blueprint'][1:])))['blueprint']
        self.ir = design['production']
        self.request = request
        self.entities = {e['entity_number']: e for e in bp['entities']}
        self.ops = {m['entity']: op for op in request['production']['operations'] for m in op['machines']}
        self.load = {m['entity']: m['load'] for op in request['production']['operations'] for m in op['machines']}
        devices = {(v.get('prototype', k), v.get('quality', 'normal')): v
                   for k, v in self.ir['hardware']['items'].items()}
        towers = {(b['name'], b['quality']): b for row in self.ir['modules'] if (b := row.get('beacon'))}
        self.kind, self.spec, self.tiles, self.pos, self.size = {}, {}, {}, {}, {}
        for i, e in self.entities.items():
            key = e['name'], e.get('quality', 'normal')
            if i in self.ops:
                spec, kind = self.ops[i], 'machine'
                require(key == (spec['machine'], spec['quality']), 'machine identity')
            elif key in towers:
                spec, kind = towers[key], 'tower'
            else:
                spec = devices[key]
                kind = spec['kind']
            self.spec[i], self.kind[i] = spec, kind
            x, y = self.pos[i] = e['position']['x'], e['position']['y']
            w, h = self.size[i] = tuple(map(abs, rotate(*spec['size'], e.get('direction', 0))))
            for dx in range(w):
                for dy in range(h):
                    p = floor(x-w/2)+dx, floor(y-h/2)+dy
                    require(p not in self.tiles, 'ambiguous footprint')
                    self.tiles[p] = i
        self.arms, self.out, self.into = {}, defaultdict(list), defaultdict(list)
        for i, kind in self.kind.items():
            if kind == 'arm':
                a, b = self.endpoint(i, 'pickup'), self.endpoint(i, 'drop')
                self.arms[i] = (a, b)
                self.out[a].append(i)
                self.into[b].append(i)
        self.wires = bp.get('wires', [])
        self.grid = self.dependencies()
        self.origins = self.propagate()

    def offset(self, arm, which):
        e = self.entities[arm]
        if which + '_position' in e:
            return e[which + '_position']
        return rotate(*self.spec[arm][which], e.get('direction', 0))

    def endpoint(self, arm, which):
        x, y = self.pos[arm]
        dx, dy = self.offset(arm, which)
        return self.tiles[floor(x+dx), floor(y+dy)]

    def half_swing_ticks(self, arm):
        # Match Stroke::swings, including custom vectors and extension.
        x, y = self.offset(arm, 'pickup')
        u, v = self.offset(arm, 'drop')
        spec = self.spec[arm]
        turn = atan2(abs(x*v-y*u), x*u+y*v)/tau
        distance = abs(hypot(x, y)-hypot(u, v))
        require(spec['rotation'] > 0 and spec['extension'] > 0, 'unknown motion')
        return max(1, ceil(max(turn/spec['rotation'], distance/spec['extension'])-1e-9))

    def dependencies(self):
        poles = {i for i in self.kind if self.kind[i] == 'pole'}
        towers = {i for i in self.kind if self.kind[i] == 'tower'}
        copper, circuit = defaultdict(set), defaultdict(set)
        for a, p, b, q in self.wires:
            if p == q == 5:
                require({a, b} <= poles, 'unsupported copper terminal')
                copper[a].add(b)
                copper[b].add(a)
            else:
                require(p in range(1, 5) and q in range(1, 5) and p % 2 == q % 2, 'signal terminal')
                circuit[a, p].add((b, q))
                circuit[b, q].add((a, p))
        nets, seen = [], set()
        for pin in sorted(circuit):
            if pin not in seen:
                pins = component(circuit, pin)
                seen.update(pins)
                nets.append(dict(color='red' if pin[1] % 2 else 'green', pins=sorted(pins),
                                 poles=sorted(poles.intersection(i for i, _ in pins))))
        self.wired = {i for i, _ in seen}
        anchor = self.request['boundary']['power']['anchor']
        require(anchor in poles, 'missing external grid anchor')
        connected = component(copper, anchor)
        # Distance from the centre to the nearest occupied tile centre.
        def gap(i, j):
            return max(abs(a-b)-w/2 for a, b, w in zip(self.pos[i], self.pos[j], self.size[i]))
        loads = set(self.ops) | towers | {i for i, s in self.spec.items() if s.get('watts', 0) > 0}
        supply = {i: sorted(p for p in connected if gap(i, p)+0.5 <= self.spec[p]['radius']) for i in sorted(loads)}
        cover = {}
        for i, op in self.ops.items():
            cover[i] = sorted(j for j in towers if gap(i, j) < self.spec[j]['radius']+self.size[j][0]/2)
            expected = Counter()
            for b in op.get('beacon_effects', []) + ([op['beacon']] if 'beacon' in op else []):
                expected[b['name'], b['quality'], tuple(sorted(modules(b).items()))] += b['count']
            observed = Counter((self.spec[j]['name'], self.spec[j]['quality'],
                                tuple(sorted(installed(self.entities[j]).items()))) for j in cover[i])
            require(+expected == observed, 'unresolved tower coverage or modules')
        return dict(anchor=anchor, poles=sorted(connected), isolated=sorted(poles-connected), supplies=supply,
                    unpowered=[i for i in supply if not supply[i]], signals=nets, towers=cover,
                    speeds={i: op['speed'] for i, op in self.ops.items()}, assumption='continuous_full_power')

    def propagate(self):
        # Overapproximate alternatives. Ignore filters, lane separation and
        # splitter priorities. Never use reachability as a service guarantee.
        edges, items, queue = defaultdict(set), defaultdict(set), deque()

        def add(i, k):
            if k not in items[i]:
                items[i].add(k)
                queue.append((i, k))

        for port in self.request['boundary']['ports']:
            if port['role'] == 'input':
                add(port['entity'], port['material'])
        for i, op in self.ops.items():
            for pin in op['ports']:
                if pin['side'] == 'out':
                    add(i, pin['net'])
        for a, b in self.arms.values():
            if self.kind[a] not in BELTS and a not in self.ops:
                add(a, None)
            if b not in self.ops:
                edges[a].add(b)
        for (x, y), i in self.tiles.items():
            if self.kind[i] not in BELTS:
                continue
            e = self.entities[i]
            d = e.get('direction', 0)
            dx, dy = rotate(0, -1, d)
            if e.get('type') == 'input':
                for k in range(1, self.spec[i]['span']+1):
                    j = self.tiles.get((x+k*dx, y+k*dy))
                    other = self.entities.get(j, {})
                    if other.get('name') == e['name'] and other.get('type') == 'output' and other.get('direction', 0) == d:
                        edges[i].add(j)
                        break
                else:
                    raise ValueError('unpaired tunnel')
            else:
                j = self.tiles.get((x+dx, y+dy))
                if self.kind.get(j) in BELTS:
                    edges[i].add(j)
        while queue:
            i, k = queue.popleft()
            for j in edges[i]:
                add(j, k)
        return items
