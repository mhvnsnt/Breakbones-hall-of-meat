"""Which actors around a place a script can see from it: the loop of a native, run whole with the bytes of a script."""
import struct
from bench import Case, F, bits, real
from pcfn import BenchFailure, Stub

OPERATIONS = 0xFA8370  # the operations of the script stand on code that this case does not run
OTHERS = ('a0', 'a1', 'a2')
HELD = {'a0': ('b0', 'b1'), 'a1': ('b2',), 'a2': ('b3',)}  # the cylinders of each
THINGS = (None, 'wall', *OTHERS)  # what a ray meets


def put(m, at, *words):
    m.uc.mem_write(at, struct.pack(f'<{len(words)}I', *words))


def value(write):
    """An operation of the script: its number goes to the place that the native gives."""
    def run(m, this, args):
        write(m, args[1])
        return 0
    return run


def base(m, at):
    put(m, at, m.class_of['a0'] if m.log['values']['base'] else 0)


def out_actor(m, at):
    m.set_global(0x2018724, m.spans_by_label['out'])


def place(m, at):
    if m.log['values']['given']:
        put(m, at, *(m.log['values'][f'from+{4 * k}'] for k in range(3)))
    else:
        m.set_global(0x201872C, 2)  # an argument that the script left out


def around(m, this, args):
    """The octree gives them all, and the place and the radius must be those of the script."""
    v = m.log['values']
    want = [v[f'{"from" if v["given"] else "self.Location"}+{4 * k}'] for k in range(3)]
    if list(struct.unpack('<3I', m.uc.mem_read(args[1], 12))) != want or args[2] != v['radius'] or args[3] != 1:
        raise BenchFailure('another search')
    return m.spans_by_label['links']


def ray(m, this, args):
    result, source, end, start, flags, extent, light = args
    n = m.log['rays'] = m.log.get('rays', 0) + 1
    for k, x in enumerate(struct.unpack('<3I', m.uc.mem_read(start, 12)) + struct.unpack('<3I', m.uc.mem_read(end, 12))):
        m.log[f'ray{n - 1}+{4 * k}'] = x
    m.log['flags'] = flags
    if source != m.objects['self'] or light or any(m.uc.mem_read(extent, 12)):
        raise BenchFailure('another kind of ray')
    thing = THINGS[m.log['values'][f'wall{n - 1}']]
    put(m, result + 4, m.objects[thing] if thing else 0)
    return int(not thing)


def body(m, this, args):
    n = m.log['seen'] = m.log.get('seen', 0) + 1
    at = struct.unpack('<I', m.uc.mem_read(m.spans_by_label['out'], 4))[0]
    m.log[f'seen{n - 1}'] = 1 + next(k for k, a in enumerate(OTHERS) if m.objects[a] == at)
    return 0


def once(m):
    m.class_of = {a: struct.unpack('<I', m.uc.mem_read(m.objects[a] + 0x34, 4))[0] for a in OTHERS}
    actor = m.block(0x40, 'class of all actors')
    m.allow(actor + 0x3C, 4)
    for a, at in m.class_of.items():
        put(m, at + 0x3C, m.class_of['a0'] if a == 'a1' else actor)  # a1 is of a class below that of a0
    m.class_of_all = actor
    for parts in HELD.values():
        for b in parts:
            m.allow(m.objects[b] + 0x50, 4)
            put(m, m.objects[b] + 0x50, 1)  # bAttached
    at = m.spans_by_label
    put(m, at['gworld'] + 0x11C, at['octree'])
    put(m, at['octree'], at['octree'] + 8)
    put(m, at['octree'] + 8 + 0x18, OPERATIONS + 8 * 6)
    for n, thing in enumerate((0, m.objects['self'], *(m.objects[a] for a in OTHERS))):
        put(m, at['links'] + 8 * n, at['links'] + 8 * (n + 1) if n < 4 else 0, thing)


def frame(m):
    at = m.spans_by_label
    m.log.update(seen=0, rays=0)
    put(m, at['frame'], 0, at['node'], m.objects['self'], at['script'])
    # Its five values, the end of them, how far to jump behind the loop, the body of the loop, next, pop.
    m.uc.mem_write(at['script'], bytes((0, 1, 2, 3, 4, 0x16, 0, 0, 5, 0x31, 0x30)))
    put(m, at['node'] + 0x54, at['script'])


def bounds(v, r):
    """The box of a cylinder as the PC keeps it: ours makes it from the place and the size."""
    v['b1.CollideActors'] |= 1 - v['b0.CollideActors']  # an actor without a body that collides is not in the octree
    for a, parts in HELD.items():
        for b in parts:
            for k in range(3):
                v[f'{b}.Bounds+{4 * k}'] = bits(real(v[f'{a}.Location+{4 * k}']) + real(v[f'{b}.Translation+{4 * k}']))
                v[f'{b}.Bounds+{12 + 4 * k}'] = v[f'{b}.CollisionHeight' if k == 2 else f'{b}.CollisionRadius']


def near(key, d, **k):
    return [F(f'{key}+{4 * n}', 'f', -d, d, far=False, **k) for n in range(3)]


PARTS = [b for parts in HELD.values() for b in parts]
CASES = [Case(
    'visible_colliding', 0xEF0C50, 0xEF10FC, 'src/core/actor_collision.cpp, colliding_actor_in_sight',
    {'self': 'TdPlayerPawn', 'a0': 'TdBotPawn', 'a1': 'TdBotPawn', 'a2': 'Trigger', 'wall': 'Actor', **{b: 'CylinderComponent' for b in PARTS}},
    [F('base', 'b'), F('given', 'b', choices=[1, 1, 1, 0]), F('hidden', 'b'), F('radius', 'f', 0, 2000, far=False), *near('from', 5000), *near('self.Location', 5000),
     *[F(f'wall{n}', 'i', choices=[0, 1, 1, 2, 3, 4]) for n in range(3)],
     *[x for a in OTHERS for x in (*near(f'{a}.Location', 5000), F(f'{a}.bCollideActors', 'b', choices=[1, 1, 1, 0]), F(f'{a}.bHidden', 'b', choices=[0, 0, 1]), F(f'{a}.bDeleteMe', 'b', choices=[0] * 7 + [1]))],
     *[x for b in PARTS for x in (*near(f'{b}.Translation', 60), F(f'{b}.CollisionRadius', 'f', 10, 200, far=False), F(f'{b}.CollisionHeight', 'f', 10, 200, far=False),
                                  F(f'{b}.CollideActors', 'b', choices=[1, 1, 1, 0] if b in HELD['a0'] else [1]), *[F(f'{b}.Bounds+{4 * k}', 'f', choices=[0]) for k in range(6)])]],
    [('seen', 'i'), *[(f'seen{n}', 'i') for n in range(3)], ('rays', 'i'), ('flags', 'i'), *[(f'ray{n}+{4 * k}', 'f') for n in range(3) for k in range(6)]],
    title='AActor::execVisibleCollidingActors', args=['&frame', 0], host_args=[], shape=bounds, once=once, setup=frame,
    arrays={'a0.Components': 2, 'a1.Components': 1, 'a2.Components': 1}, refs={f'{a}.Components[{k}]': b for a, parts in HELD.items() for k, b in enumerate(parts)},
    blocks={'frame': 0x20, 'script': 16, 'node': 0x58, 'out': 4, 'gworld': 0x120, 'octree': 0x28, 'links': 40}, readable=['frame', 'script', 'node', 'out', 'gworld', 'octree', 'links'], read_after=['frame', 'out'],
    classes={'a0': 0, 'a1': 0, 'a2': 0, **{b: 0x1FFCF30 for b in PARTS}},
    globals={0x1FFBCA4: 'gworld', 0x1FFBD88: lambda m: m.class_of_all, 0x2018724: 0, 0x2018728: 0, 0x201872C: 0, 0x20186E0: 0, 0x20186EC: 0, 0x1F78AA0: 0, **{0x20504E0 + 4 * k: OPERATIONS + 8 * k for k in range(6)}},
    scratch={0x2018724: 4, 0x201872C: 4, 0x20186E0: 4},
    code=[(0xB938B0, 0xB93A4F), (0x7DCB10, 0x7DCC00), (0x1310FF3, 0x1311002)],
    stubs={**{OPERATIONS + 8 * k: Stub(f'value {k}', 2, value(w)) for k, w in enumerate((
        base, out_actor, lambda m, at: put(m, at, m.log['values']['radius']), place, lambda m, at: put(m, at, m.log['values']['hidden'])))},
        OPERATIONS + 40: Stub('the body of the loop', 2, body), OPERATIONS + 48: Stub('the actors around', 4, around), 0xC14910: Stub('ray', 7, ray)},
    note='the octree and what a ray meets are answered')]
