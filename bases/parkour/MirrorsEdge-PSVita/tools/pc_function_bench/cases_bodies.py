"""Two bodies that touch: how hard, and who hears of it. Addresses and field names only."""
import math
import struct
from bench import Case, F, bits, real
from cases_anim import inverse
from pcfn import Stub

CASES = []
GET_BODY = 'StaticMeshComponent+0x1bc'
KEPT, NORMAL, POINT = 0x50, 0x0C, (0x1C, 0x28)  # of a body, and of a contact
IMPACT, SLIDE = 0x193, 0x194  # the names ImpactVel and SlideVel
PARTS = ['sparks', 'sound', 'sound2', 'trail', 'hiss']


def vec(key, lo, hi, first=0, **k):
    return [F(f'{key}+{first + 4 * n}', 'f', lo, hi, **k) for n in range(3)]


def body_of(m, this, args):
    n = int(this == m.objects['mesh1'])
    return m.spans_by_label[f'body{n}'] if m.log['values'][f'has{n}'] else 0


def contact(v, r):
    """A normal of length one. One body often kept no speed: the world, or a prop that has just been woken."""
    way = [r.gauss(0, 1) for _ in range(3)] if r.random() < .7 else r.choice(([0., 0., 1.], [1., 0., 0.], [0., -1., 0.]))
    size = math.sqrt(sum(x * x for x in way))
    for k in range(3):
        v[f'touch+{NORMAL + 4 * k}'] = bits(way[k] / size)
    for n in range(2):
        if r.random() < .4:
            for k in range(3):
                v[f'body{n}+{KEPT + 4 * k}'] = bits(r.choice((0., 0., -0.)) if r.random() < .9 else r.uniform(-50, 50))
        if r.random() < .3:
            for k in range(3):
                v[f'touch+{POINT[n] + 4 * k}'] = 0


SPEEDS = [*vec('touch', -1, 1, NORMAL, far=False), *[f for n in range(2) for f in vec('touch', -900, 900, POINT[n], far=False)], *[f for n in range(2) for f in vec(f'body{n}', -900, 900, KEPT, far=False)],
          F('has0', 'i', choices=[0, 1, 1, 1]), F('has1', 'i', choices=[0, 1, 1, 1])]
# `me` is the actor of the case, the first or the second of the two.
SIDES = (('first', {'info0+0': 'self', 'info1+0': 'other'}, 'mesh0'), ('second', {'info0+0': 'other', 'info1+0': 'self'}, 'mesh1'))
INFO = dict(args=['&info0', '&info1', '&list'], host_args=[], words={'list+4': 1, 'list+8': 1}, readable=['info0', 'info1', 'list', 'touch', 'body0', 'body1'])


def told_script(m, this, args):
    mine, theirs = args[0], args[1]
    m.log['event.script'] = 1 if (mine, theirs) in ((m.objects['mesh0'], m.objects['mesh1']), (m.objects['mesh1'], m.objects['mesh0'])) else 9
    return 0


def told_level(m, this, args):
    m.log['event.level'] = 1
    m.log['event.speed'] = args[3]
    return 0


for side, refs, mine in SIDES:
    CASES.append(Case(f'contact_{side}', 0xEA6840, 0xEA6A9E, 'src/core/me_rigid_body.cpp:me_closing_speed', {'self': 'KActor', 'other': 'KActor', 'mesh0': 'StaticMeshComponent', 'mesh1': 'StaticMeshComponent', 'sign': 'SeqEvent_RigidBodyCollision'},
        [*SPEEDS, F(f'{mine}.ScriptRigidBodyCollisionThreshold', 'f', choices=[0, bits(-1.), bits(50.), bits(100.), bits(250.)])],
        [('event.script', 'i'), ('event.level', 'i'), ('event.speed', 'f')], title=f'AActor::OnRigidBodyCollision, he is the {side}', host=f'contact_{side}', shape=contact,
        blocks={'info0': 16, 'info1': 16, 'list': 12, 'touch': 0x34, 'body0': 0x80, 'body1': 0x80, 'events': 4}, refs={**refs, 'info0+4': 'mesh0', 'info1+4': 'mesh1', 'list+0': 'touch', 'events+0': 'sign'},
        **{**INFO, 'readable': INFO['readable'] + ['events']}, lists={'self.GeneratedEvents': ('events', 1)}, classes={'sign': 0x1FFD544},
        stubs={GET_BODY: Stub('the body', 0, body_of), 0xEA65D0: Stub('the script hears it', 4, told_script), 0xEA4670: Stub('the event of the level', 4, told_level)}))


# The hit and the slide of a loose prop. A trail of what each part is asked, in order.
def note(m, what, this):
    part = next(n for n, name in enumerate(PARTS) if m.objects[name] == this)
    m.log['event.trail'] = (m.log.get('event.trail', 0) * 32 + what * 8 + (1 if part == 2 else part)) & 0xFFFFFFFF


def number(m, this, args):
    note(m, 0, this)
    m.log['event.hit' if args[0] == IMPACT else 'event.slide' if args[0] == SLIDE else 'event.other'] = args[2]
    return 0


def asked(what):
    def did(m, this, args):
        note(m, what, this)
        return 0
    return did


def place(m, this, args):
    """The matrix of the prop, from its place and its rotation."""
    v = m.log['values']
    a = [struct.unpack('<i', struct.pack('<I', v[f'self.Rotation+{4 * k}']))[0] * math.pi / 32768 for k in range(3)]
    (sp, sy, sr), (cp, cy, cr) = [math.sin(x) for x in a], [math.cos(x) for x in a]
    rows = [cp * cy, cp * sy, sp, 0, sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp, 0, -(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp, 0,
            *[real(v[f'self.Location+{4 * k}']) for k in range(3)], 1]
    m.uc.mem_write(args[0], struct.pack('<16f', *rows))
    return args[0]


def spin(m, this, args):
    n = int(this == m.spans_by_label['body1'])
    m.uc.mem_write(args[0], struct.pack('<3I', *[m.log['values'][f'spin{n}+{4 * k}'] for k in range(3)]))
    return args[0]


def hit(v, r):
    contact(v, r)
    for k in range(3):
        v[f'touch+{4 * k}'] = bits(real(v[f'self.Location+{4 * k}']) + r.uniform(-90, 90))
    now = r.uniform(5, 500)
    v['now'] = bits(now)
    for name in ('LastImpactTime', 'LastSlideTime'):
        v[f'self.{name}'] = bits(now - r.choice((0., .1, .19, .21, .5, 3.)))
    if r.random() < .5:  # a gentle one, near its limits
        for n in range(2):
            for k in range(3):
                for key in (f'body{n}+{KEPT + 4 * k}', f'touch+{POINT[n] + 4 * k}'):
                    v[key] = bits(real(v[key]) * .02)
                v[f'spin{n}+{4 * k}'] = bits(real(v[f'spin{n}+{4 * k}']) * .02)


for side, refs, mine in SIDES:
    CASES.append(Case(f'prop_contact_{side}', 0xEA8A10, 0xEA932B, 'src/core/me_rigid_body.cpp:me_prop_heard',
        {'self': 'KActor', 'other': 'KActor', 'mesh0': 'StaticMeshComponent', 'mesh1': 'StaticMeshComponent', 'stuff': 'PhysicalMaterial', 'sparks': 'ParticleSystemComponent', 'trail': 'ParticleSystemComponent',
         **{k: 'AudioComponent' for k in ('sound', 'sound2', 'hiss')}},
        [*SPEEDS, *vec('touch', -1, 1), *vec('spin0', -12, 12, far=False), *vec('spin1', -12, 12, far=False), F('now', 'f'), *vec('self.Location', -5000, 5000), *[F(f'self.Rotation+{4 * k}', 'i', -30000, 30000) for k in range(3)],
         F(f'{mine}.PhysMaterialOverride', 'r:stuff', choices=[1]), F('self.ImpactEffectComponent', 'r:sparks', choices=[0, 1, 1]), F('self.ImpactSoundComponent', 'r:sound', choices=[0, 1, 1]), F('self.ImpactSoundComponent2', 'r:sound2', choices=[0, 1, 1]),
         F('self.SlideEffectComponent', 'r:trail', choices=[0, 1, 1]), F('self.SlideSoundComponent', 'r:hiss', choices=[0, 1, 1]), F('self.bCurrentSlide', 'b'), F('self.bSlideActive', 'b', choices=[0, 0, 1]), F('self.LastImpactTime', 'f'), F('self.LastSlideTime', 'f'),
         F('stuff.ImpactThreshold', 'f', choices=[bits(x) for x in (.4, 20., 200.)]), F('stuff.ImpactReFireDelay', 'f', choices=[bits(x) for x in (0., .2, .4)]), F('stuff.SlideThreshold', 'f', choices=[bits(x) for x in (0., 10., 100.)]), F('stuff.SlideReFireDelay', 'f', choices=[bits(x) for x in (0., .2)])],
        [('event.trail', 'i'), ('event.hit', 'f'), ('event.slide', 'f'), ('self.bCurrentSlide', 'b'), ('self.bSlideActive', 'b'), ('self.LastImpactTime', 'f'),
         *[(f'{p}.Translation+{4 * k}', 'f') for p in ('sparks', 'trail') for k in range(3)], *[(f'{p}.Rotation+{4 * k}', 'i') for p in ('sparks', 'trail') for k in range(3)]],
        title=f'AKActor::OnRigidBodyCollision, he is the {side}', host=f'prop_contact_{side}', shape=hit, edges=False,
        blocks={'info0': 16, 'info1': 16, 'list': 12, 'touch': 0x34, 'body0': 0x80, 'body1': 0x80, 'engine': 0x1DC}, refs={**refs, 'info0+4': 'mesh0', 'info1+4': 'mesh1', 'list+0': 'touch', 'self.StaticMeshComponent': mine, 'engine+472': 'stuff'},
        **{**INFO, 'readable': INFO['readable'] + ['engine']}, globals={0x1FF8B20: 'engine', 0x1FFBCA4: 0x3000, 0x1F67254: 1}, scratch={0x1F67254: 1}, code=[(0x116E670, 0x116E6CE)],
        near={**{f'{p}.Translation+{4 * k}': .1 for p in ('sparks', 'trail') for k in range(3)}, **{f'{p}.Rotation+{4 * k}': 64 for p in ('sparks', 'trail') for k in range(3)}},
        stubs={0xEA6840: Stub('what every actor hears', 3, lambda *a: 0), GET_BODY: Stub('the body', 0, body_of), 0xBD6E90: Stub('its spin', 1, spin), 0xB83190: Stub('time', 0, lambda m, this, args: real(m.log['values']['now']), 'f'),
               'KActor+0x190': Stub('its matrix', 1, place), 0x44A940: Stub('the inverse', 1, inverse), 0xC16A00: Stub('place the part', 0, lambda *a: 0), 0xD58B00: Stub('a number for the sparks', 3, number), 0xB688D0: Stub('a number for the sound', 3, number),
               0xD5D110: Stub('sparks', 1, asked(1)), 0xB6A240: Stub('sound', 0, asked(1)), 0xB6A300: Stub('fade in', 2, asked(2))},
        note='the material is the one of the component. Which of the two sounds plays is not compared: they take turns. Ours turns with a quaternion, the PC with a matrix'))


# The push of a force field on one point: a loose thing, or a particle. `this` is the shape of the field, no object of the scripts.
def in_field(r, v, base, axis, wide):
    """Mostly a point in the field, else one a little outside or anywhere."""
    if r.random() < .15:
        return
    along, size = r.uniform(-.05, 1.05), math.sqrt(sum(x * x for x in axis)) or 1.
    way = [r.gauss(0, 1) for _ in range(3)]
    on = sum(a * b for a, b in zip(way, axis)) / size / size
    way = [w - on * a for w, a in zip(way, axis)] if any(axis) else way
    far = math.sqrt(sum(x * x for x in way)) or 1.
    s = r.choice((0., r.uniform(0, 1.05), r.uniform(0, 1.05), r.uniform(0, 1.05))) * wide
    for k in range(3):
        v[f'place+{4 * k}'] = bits(base[k] + along * axis[k] + way[k] / far * s)


def funnel(v, r):
    if r.random() < .5:  # upright, as most of the game
        v['field+16'] = v['field+20'] = 0
    if r.random() < .3:
        v['field+48'] = v['field+28']
    at = lambda first: [real(v[f'field+{first + 4 * k}']) for k in range(3)]
    in_field(r, v, at(4), at(16), min(real(v['field+28']), real(v['field+48'])))


def ball(v, r):
    in_field(r, v, [real(v[f'origin+{4 * k}']) for k in range(3)], [0., 0., 0.], real(v['field+8']))


ASKED = dict(this='field', args=['&place', '&speed', '&push'], host_args=[], ret='i', readable=['field', 'place', 'speed'])
POINT_IN = [*vec('place', -3000, 3000, far=False), *vec('speed', -400, 400, far=False)]
PUSH = [('ret', 'i'), *[(f'push+{4 * k}', 'f') for k in range(3)]]
CASES.append(Case('field_cylinder', 0xEA79E0, 0xEA7E36, 'src/core/me_force_field.h:me_field_push', {'self': 'RB_CylindricalForceActor'},
    [*vec('field', -2000, 2000, 4, far=False), *vec('field', -800, 800, 16, far=False), F('field+28', 'f', 20, 1200, far=False), F('field+48', 'f', 20, 1200, far=False), F('field+32', 'f', -1500, 1500, far=False),
     F('field+36', 'f', -100, 100, far=False), F('field+40', 'f', -100, 100, far=False), F('field+44', 'f', choices=[bits(x) for x in (0., 100., 300., 10000.)]), F('field+52', 'f', choices=[bits(x) for x in (0., .5, .9)]),
     F('field+56', 'i', choices=[0, 0, 1]), *POINT_IN], PUSH, title='the push of a cylinder of force on one point', shape=funnel, blocks={'field': 0x3C, 'place': 12, 'speed': 12, 'push': 12}, edges=False, **ASKED))
CASES.append(Case('field_round', 0xEA6DD0, 0xEA6F35, 'src/core/me_force_field.h:me_field_push', {'self': 'RB_RadialForceActor'},
    [*vec('origin', -2000, 2000, far=False), F('field+8', 'f', 50, 2000, far=False), F('field+12', 'f', -1700, 1700, far=False), F('field+16', 'f', -30, 30, far=False), F('field+24', 'y', 0, 1), *POINT_IN],
    PUSH, title='the push of a round field on one point', shape=ball, blocks={'field': 0x1C, 'origin': 12, 'place': 12, 'speed': 12, 'push': 12}, refs={'field+4': 'origin'}, edges=False,
    code=[(0x4250E0, 0x42519E)], same_estimate=True, **{**ASKED, 'readable': ASKED['readable'] + ['origin']}))
