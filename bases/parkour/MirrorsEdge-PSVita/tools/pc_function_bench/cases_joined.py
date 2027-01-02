"""Cases that run two repairs together, where each has its own case with the other one answered."""
import math, struct
from bench import Case, F, bits, real
from pcfn import Stub
import cases
import bot_pawn as bp

CASES = []
NODES, LINKS = cases.NODES, cases.LINKS


def spawned(m, this, args):
    """The anchor that the PC makes on a link leads to its two ends. Ours takes the nearer end, and so does this."""
    link = next(k for k in LINKS if m.objects[k] == m.uc.reg_read(cases.ux.UC_X86_REG_ESI))
    v, (a, b) = m.log['values'], LINKS[link]
    at = struct.unpack('<3f', m.uc.mem_read(args[3], 12))
    away = lambda key, sep='.Location+': sum((at[k] - real(v[f'{key}{sep}{4 * k}'])) ** 2 for k in range(3))
    from_him = away('self') <= away('point', '+')
    return m.objects[b if away(b) < away(a) and not (from_him and b == 'n3') else a]


def index(m, at):
    return next((k for k in range(4) if m.objects[f'n{k}'] == at), -2)


def word(m, label, field):
    return struct.unpack('<I', m.uc.mem_read(m.objects[label] + m.layout.fields(m.kinds[label])[field][0], 4))[0]


def route_kept(m, this, args):
    m.log['found'], through, at, n = 1, 0, args[0], 0
    m.log['long'] = bits(struct.unpack('<i', m.uc.mem_read(at + m.layout.fields('PathNode')['visitedWeight'][0], 4))[0] + real(args[2]))
    while at and n < 8:
        through |= index(m, at) + 1 << 4 * n
        at, n = struct.unpack('<I', m.uc.mem_read(at + m.layout.fields('PathNode')['previousPath'][0], 4))[0], n + 1
    m.log['through'] = through
    return 0


def one_node(m, this, args):
    m.log['found'] = 2 + index(m, args[0])
    return 0


def nodes_held(m):
    m.log.setdefault('found', 0)
    for name, label, field in (('stand', 'self', 'Anchor'), ('last', 'self', 'LastAnchor'), ('prey_last', 'goal', 'LastAnchor')):
        at = word(m, label, field)
        m.log[name] = index(m, at) + 1 & 0xFF if at else 0


def out_of_reach(place):
    """She stands on a crate or on a roof, or it is a place without an actor. The nodes n0 and n1 have no way to n2 and n3."""
    def shape(v, r):
        if r.random() < .7:
            for k in range(8):
                v[f'high{k}'], v[f'slope{k}'] = 0, bits(1.)
        v['start'] = 1  # he stands where the search of a node had its place
        cases.on_the_map(v, r)
        x = real(v['point+0'])
        strip = cases.Ground.strip(x)
        if place == 'crate':
            v[f'high{strip}'] = bits(60.)
        if place == 'roof':
            v[f'high{strip}'] = bits(r.choice((250., 400.)))
        if place != 'air' or r.random() < .5:
            v['point+8'] = bits(real(v[f'high{strip}']) + 90.)
        else:
            v['point+8'] = bits(real(v[f'high{strip}']) + r.choice((90., 200., 600.)))
        for k in range(3):
            v[f'goal.Location+{4 * k}'] = v[f'point+{4 * k}']
        if r.random() < .8:  # a node near each of them: hers is on his side of the map only now and then
            for who, n in (('self.Location', r.choice(('n0', 'n1'))), ('point', r.choice(('n0', 'n1', 'n2', 'n2', 'n3')))):
                x = max(-790, min(790, real(v[who + '+0']) + r.uniform(-120, 120)))
                v[f'{n}.Location+0'], v[f'{n}.Location+4'] = bits(x), bits(real(v[who + '+4']) + r.uniform(-120, 120))
                v[f'{n}.Location+8'] = bits(real(v[f'high{cases.Ground.strip(x)}']) + 50.)
                v[f'{n}.bBlocked'] = 0
        now = real(v['level.TimeSeconds'])
        v['self.FindAnchorFailedTime'] = bits(r.choice((now, 0., 0., 0., 0., 0.)))
        v['goal.LastValidAnchorTime'] = bits(now - r.choice((0., .1, .26, .9, 1.1, 5.)))
    return shape


node_case = next(c for c in cases.CASES if c.name == 'goal_node_pawn')
path_case = next(c for c in cases.CASES if c.name == 'bot_path')
KINDS = {**node_case.host_objects, 'frame': 'Actor', **{s: 'TdReachSpec' for s in LINKS}}
own = [f for f in node_case.inputs if f.key not in ('start', 'aimed', 'look', 'self.Anchor', 'self.bForceKeepAnchor', 'level.TimeSeconds') and not f.key.startswith('goal.CollisionR')]
known = {f.key for f in own}
bases = {k.split('+')[0] for k in known}


def renamed(key):
    return 'self.' + key[5:] if key.startswith('pawn.') else key


def another(f, key):
    out = F(key, f.kind.replace('r:pawn', 'r:self').replace('r:n4', 'r:n2').replace('r:corpse', 'r:self'), f.lo, f.hi, f.given, f.choices, f.far)
    return out


more = []
for f in path_case.inputs:
    head, key = f.key.split('.')[0], renamed(f.key)
    if head in ('near', 'far', 'near_away', 'far_away', 'corpse', 'body', 'flesh', 'point', 'n4', 'n5', 'free') or head[0] == 's' and head[1:].isdigit() and int(head[1:]) > 2:
        continue
    if key in known or key.split('+')[0] in bases:
        continue
    known.add(key)
    more.append(another(f, key))
for f in more:
    if f.key.endswith('.AnchoredPawn'):
        f.choices = [0, 0, 1]

for place, what in (('crate', 'she stands on a crate'), ('roof', 'she stands on a roof'), ('air', 'to a place without an actor')):
    prey = place != 'air'
    stubs = {**path_case.stubs, **node_case.stubs, 0xC156A0: Stub('make an anchor', 11, spawned), 0x11EF6A0: Stub('the route', 3, route_kept), 0xFA9410: Stub('one node', 1, one_node),
             0x11F3660: bp.path_cast('TdBotPawn', 'self'), 0x5960A0: cases.cast_of(*NODES), **bp.TIME}
    for at in (0xFB2340, 0xF9FAF0, 0x1232810, 0xF2E3C0):
        stubs.pop(at, None)
    code = sorted({*path_case.code, *node_case.code, (0xFB2340, 0xFB37C8)})
    CASES.append(Case(f'far_goal_{place}', path_case.pc, path_case.end, 'src/core/me_path.cpp find_path with me_navigation.cpp me_nearby_node', KINDS, [F('aimed', 'b', choices=[int(prey)]), *own, *more],
                      [('found', 'i'), ('long', 'f'), ('through', 'i'), ('self.FindAnchorFailedTime', 'f'), ('self.NextPathRadius', 'f'), ('self.LastValidAnchorTime', 'f'), ('self.LastAnchorNetworkId', 'i'), ('stand', 'i'), ('last', 'i'), ('prey_last', 'i'), ('goal.LastValidAnchorTime', 'f'), ('event.sight', 'i')],
                      title=f'ATdBotPawn::vf_3C0 (our name: FindPath) with the real search of the nodes, {what}', host='far_goal', args=['&goal' if prey else 0, 'point+0', 'point+4', 'point+8', 0, 0, 0, 'limit', 'partial', 0],
                      host_args=[], shape=out_of_reach(place), setup=node_case.setup, after=nodes_held, sample=3000, blocks=node_case.blocks, readable=node_case.readable, near={'long': .01},
                      outer={'frame': 'level'}, arrays={**node_case.arrays, 'bot.OldPath': 0, 'bot.RouteCache': 0}, classes=node_case.classes, refs={**node_case.refs, 'player.StateFrame': 'frame', 'self.WorldInfo': 'level', 's1.NavOctreeObject': 'held_s0'},
                      globals={**path_case.globals, **node_case.globals}, scratch={**path_case.scratch, **node_case.scratch}, code=code, stubs=stubs,
                      ignored={k: 'compared as the number of a node' for k in ('self.Anchor', 'self.LastAnchor', 'goal.LastAnchor')} |
                              {f'{n}.{k}': 'the own notes of the search' for n in NODES for k in ('AnchoredPawn', 'LastAnchoredPawnTime', 'previousPath', 'nextOrdered', 'prevOrdered', 'visitedWeight', 'Cost', 'TransientCost', 'bEndPoint')},
                      note='both searches run for real: the route 0x012359c0 and the nearest node 0x00fb2340. Two of the four nodes have no way to the other two'))
