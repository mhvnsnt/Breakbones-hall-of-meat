"""Two actors that begin or cease to touch: who hears of it, and in which order. Addresses and field names only."""
import math
import struct
from bench import Case, F, bits, real
import hulls
import cases_anim as anim
from bot_pawn import on_stack
from pcfn import Stub

CASES = []
LISTS = ('self', 'other')


def note(m, what, who):
    m.log['event.trail'] = (m.log.get('event.trail', 0) * 8 + what * 2 + who) & 0xFFFFFFFF


def partner(m, name):
    return m.objects['other' if name == 'self' else 'self']


def ready(m):
    """What each of the two touches already, and the event of the level that hangs on it."""
    given, at = m.log['values'], m.spans_by_label
    for name in LISTS:
        m.uc.mem_write(at['list_' + name], struct.pack('<2I', partner(m, name), 0))
        m.uc.mem_write(m.objects[name] + 0xC4, struct.pack('<Iii', at['list_' + name], given['has_' + name], 2))
        m.uc.mem_write(at['events_' + name], struct.pack('<I', m.objects['sign_' + name]))
        m.uc.mem_write(m.objects[name] + 0x1A8, struct.pack('<Iii', at['events_' + name], 1, 1))


def one_more(m, this, args):
    count = struct.unpack('<i', m.uc.mem_read(this + 4, 4))[0]
    m.uc.mem_write(this + 4, struct.pack('<i', count + args[0]))
    return count


def one_less(m, this, args):
    count = struct.unpack('<i', m.uc.mem_read(this + 4, 4))[0]
    m.uc.mem_write(this + 4, struct.pack('<i', count - args[1]))
    return 0


def level(what):
    def told(m, this, args):
        note(m, what, int(this == m.objects['sign_other']))
        return 1
    return told


def script(what):
    def ran(m, this, args):
        note(m, what, int(this == m.objects['other']))
        if m.log['values']['leaves'] and what == 1:  # a script that ends the pair
            m.uc.mem_write(this + 0xC8, bytes(4))
        return 0
    return ran


def left(m):
    for name in LISTS:
        m.log['event.has.' + name] = struct.unpack('<i', m.uc.mem_read(m.objects[name] + 0xC8, 4))[0]


def one_list(values, r):
    if not values['has_other']:
        values['has_self'] = 1  # nobody ends a touch that neither of the two has


CODE = [(0xB966C0, 0xB967D8), (0xB8F0A0, 0xB8F0F5), (0x5EE270, 0x5EE2DA), (0xB927C0, 0xB927FC)]
for _name, _pc, _end, _what, _args in (('touch_pair', 0xB967E0, 0xB96821, 'AActor touches another', ['&other', 0, '&at', '&at']), ('touch_left', 0xB93F10, 0xB940C0, 'AActor::EndTouch', ['&other', 0])):
    for _with, _other in (('', 'Trigger'), ('_volume', 'TriggerVolume')):
        CASES.append(Case(_name + _with, _pc, _end, 'src/core/actor_collision.cpp:' + ('begin_pair' if _name == 'touch_pair' else 'end_pair'),
             {'self': 'TdPlayerPawn', 'other': _other, 'sign_self': 'SeqEvent_Touch', 'sign_other': 'SeqEvent_Touch'},
             [F('has_self', 'i', choices=[0, 0, 1] if _name == 'touch_pair' else [1, 1, 0]), F('has_other', 'i', choices=[0, 0, 1] if _name == 'touch_pair' else [1, 1, 0]), F('leaves', 'i', choices=[0, 0, 1] if _name == 'touch_pair' else [0]), F('self.bDeleteMe', 'b', choices=[0]), F('other.bDeleteMe', 'b', choices=[0])],
             [('event.trail', 'i'), ('event.has.self', 'i'), ('event.has.other', 'i')], title=_what, host=_name, args=_args, blocks={'list_self': 8, 'list_other': 8, 'events_self': 4, 'events_other': 4, 'at': 12}, readable=['list_self', 'list_other', 'events_self', 'events_other', 'at'],
             shape=None if _name == 'touch_pair' else one_list, scratch={'list_self': 8, 'list_other': 8}, lists={f'{n}.{a}': (b + n, 1) for n in LISTS for a, b in (('Touching', 'list_'), ('GeneratedEvents', 'events_'))}, empty=['self.CollisionComponent', 'other.StateFrame'], setup=ready, after=left, globals={0x2027FD8: 1, 0x1FF9310: 0, 0x1FF9314: 0}, classes={'sign_self': 0x1FFD550, 'sign_other': 0x1FFD550}, code=CODE, rows=64,
             ignored={f'{n}.Touching+4': 'compared as event.has' for n in LISTS},
             stubs={0x40ADC0: Stub('one entry more', 3, one_more), 0x5AEBA0: Stub('entries less', 2, one_less), 0x10DE6C0: Stub('entries less', 4, one_less), 0xB8F5A0: Stub('Touch', 8, script(1)), 0xB8F550: Stub('UnTouch', 1, script(1)),
                    0x11090D0: Stub('find a script', 3, lambda m, this, args: 0), _other + '+0xf4': Stub('UnTouch', 3, script(1)), 'SeqEvent_Touch+0x190': Stub('the event of the level begins', 3, level(2)), 'SeqEvent_Touch+0x194': Stub('the event of the level ends', 3, level(2))},
             note='the mover is self. The place and the normal of the contact are other cases. Ours takes the partner off both lists before the first script'))


# The flash of the slow time when it is full again.
CHARGED = [f'self.PP{k}Charged' for k in ('FadeInTimer', 'PeakDurationTimer', 'FadeOutTimer', 'TargetStrength', 'CurrentStrength')]
CASES.append(Case('activate_charged', 0x12613C0, 0x126140E, 'src/core/me_parkour.cpp:activate_charged', {'self': 'TdHudEffect_ReactionTime', 'effect': 'PostProcessEffect'},
     [*[F(f'self.PPStrengthCharged+{k}', 'f', 0, 2) for k in (8, 12, 16)], F('self.bIsActive', 'b'), F('effect.bShowInGame', 'b')], [*[(k, 'f') for k in CHARGED], ('self.bIsActive', 'b'), ('effect.bShowInGame', 'b')],
     title='UTdHudEffect_ReactionTime::ActivateCharged', host='native:ActivateCharged', refs={'self.Effect': 'effect'}, rows=400))

# The volume a pawn is in. Its touches say which volumes ask. The head has a volume too: nothing in this game asks for it.
VOLUMES = ('one', 'two', 'three')


def touched(m):
    given, at = m.log['values'], m.spans_by_label
    inside = [m.objects[name] for n, name in enumerate(VOLUMES) if given[f'touches{n}']]
    m.uc.mem_write(at['touched'], struct.pack('<4I', *(inside + [0] * 4)[:4]))
    m.uc.mem_write(m.objects['self'] + 0xC4, struct.pack('<Iii', at['touched'], len(inside), 4))


def holds(m, this, args):
    return m.log['values'][f'inside{[m.objects[name] for name in VOLUMES].index(this)}']


def heard(what):
    def told(m, this, args):
        order = [m.objects[name] for name in VOLUMES + ('plain',)]
        m.log['event.trail'] = (m.log.get('event.trail', 0) * 32 + what * 6 + (order.index(this) + 1 if this in order else 5)) & 0xFFFFFFFF
        return 0
    return told


def solid(values, r):
    if not values['self.bCollideActors']:
        values['self.bCollideWorld'] = 0


for _name, _who in (('pawn_zone', 'TdPlayerPawn'), ('pawn_zone_guard', 'TdBotPawn')):
    CASES.append(Case(_name, 0xC13C20, 0xC13D4C, 'src/core/actor_collision.cpp:resolve_pawn_zone', {'self': _who, 'one': 'PhysicsVolume', 'two': 'PhysicsVolume', 'three': 'PhysicsVolume', 'plain': 'DefaultPhysicsVolume', 'part': 'SkeletalMeshComponent', 'ride': 'InterpActor', 'mind': 'TdPlayerController'},
         [F('self.bDeleteMe', 'b', choices=[0]), F('self.bCollideActors', 'b', choices=[1, 1, 1, 0]), F('self.bCollideWorld', 'b', choices=[1, 1, 0]), F('self.Base', 'r:ride', choices=[0, 1]), F('self.BaseSkelComponent', 'r:part', choices=[0, 0, 0, 1]), F('ride.PhysicsVolume', 'r:one,plain', choices=[0, 1, 2]),
          F('self.PhysicsVolume', 'r:one,two,three,plain', choices=[0, 1, 2, 3, 4, 4]), F('self.HeadVolume', 'r:plain', choices=[1]), F('self.Controller', 'r:mind', choices=[0, 1]), *[F(f'self.Location+{4 * k}', 'f', -900, 900) for k in range(3)], F('self.BaseEyeHeight', 'f', choices=[0]),
          *[F(f'{n}.Priority', 'i', choices=[0, 0, 1, 5, 0xFFFFFFFF]) for n in VOLUMES], F('plain.Priority', 'i', choices=[-1000000 & 0xFFFFFFFF]), *[F(f'{n}.bPhysicsOnContact', 'b', choices=[0, 0, 1]) for n in VOLUMES], *[F(f'{n}.bCollideActors', 'b', choices=[1]) for n in VOLUMES], *[F(f'{n}.bDeleteMe', 'b', choices=[0]) for n in VOLUMES + ('plain',)],
          *[F(f'touches{n}', 'i', choices=[0, 1, 1]) for n in range(3)], *[F(f'inside{n}', 'i', choices=[0, 1, 1]) for n in range(3)]],
         [('self.PhysicsVolume', 'r'), ('event.trail', 'i')], title='APawn::SetZone', host='pawn_zone', args=[0, 0], blocks={'level': 0x180, 'touched': 16}, readable=['level', 'touched'], lists={'self.Touching': ('touched', 1)}, setup=touched, shape=solid, globals={0x1FFBCA4: 'level', 0x2027FD8: 1},
         ignored={'self.HeadVolume': 'the volume of the head: no script of this game asks for it'}, code=[(0xC11CB0, 0xC11E4B)],
         stubs={0xB822C0: Stub('the world info', 0, lambda m, this, args: 0), 0xB831D0: Stub('the plain volume', 0, lambda m, this, args: m.objects['plain']), 0xC10CB0: Stub('is it a volume with physics', 0, lambda m, this, args: on_stack(m, 0)), 0xF03FE0: Stub('Encompasses', 3, holds),
                0xC0F6C0: Stub('PawnLeavingVolume', 1, heard(1)), 0xC0F590: Stub('PhysicsVolumeChange', 1, heard(2)), 0xC10290: Stub('NotifyPhysicsVolumeChange', 1, heard(3)), 0xC0F710: Stub('PawnEnteredVolume', 1, heard(4)),
                0xC10220: Stub('NotifyHeadVolumeChange', 1, lambda m, this, args: 1), 0xC10350: Stub('HeadVolumeChange', 1, lambda m, this, args: 0)},
         note='the touches of the pawn are given, and which volume holds its place'))


# A ray at one body of a bone: who is hit. The matrix is that of the body in the world.
def aimed(v, r):
    """Rays that pass near the skin of the body, some that begin inside and some that end before it."""
    rows = hulls.turned(r)
    if any(abs(sum(x * x for x in row) - 1.) > 1e-6 for row in rows):
        rows = [[1., 0., 0.], [0., 1., 0.], [0., 0., 1.]]  # a body has no scale in its matrix
    at = [r.uniform(-3000, 3000) for _ in range(3)]
    for a, row in enumerate(rows + [at]):
        for k in range(4):
            v[f'matrix+{16 * a + 4 * k}'] = bits(row[k] if k < 3 else float(a == 3))
    scale = real(v['scale'])
    size = [real(v.get(f'elem+{64 + 4 * k}', 0)) * scale for k in range(3)]
    reach = max(size)
    skin = [r.gauss(0, 1) for _ in range(3)]
    n = math.sqrt(sum(x * x for x in skin)) or 1.
    near = [at[k] + skin[k] / n * reach * r.choice([0., .3, .5, .7, .95, 1., 1.05]) for k in range(3)]
    way = [r.gauss(0, 1) for _ in range(3)] if r.random() < .7 else r.choice(rows)
    n = math.sqrt(sum(x * x for x in way)) or 1.
    back, on = r.choice([0., .5, 1.5, 4., 30.]) * reach, r.choice([-.5, .2, 1., 4., 30.]) * reach
    for k in range(3):
        v[f'start+{4 * k}'] = bits(near[k] - way[k] / n * back)
        v[f'end+{4 * k}'] = bits(near[k] + way[k] / n * on)


for _name, _pc, _end, _sizes, _what, _code in (
        ('ray_sphere', 0xDCF160, 0xDCF27A, 1, 'FKSphereElem::LineCheck', []), ('ray_box', 0xDCFB80, 0xDD0A49, 3, 'FKBoxElem::LineCheck', [(0x116F870, 0x116FC20)]), ('ray_sphyl', 0xDD1310, 0xDD1B05, 2, 'FKSphylElem::LineCheck', [(0x4250E0, 0x4251C0)])):
    CASES.append(Case(_name, _pc, _end, 'src/core/actor_collision.cpp:physics_element_line_check', {}, [F('scale', 'f', .5, 1.5, far=False, edges=[1.]), *[F(f'elem+{64 + 4 * k}', 'f', 2, 60, far=False) for k in range(_sizes)], *[F(f'matrix+{4 * k}', 'f', choices=[0]) for k in range(16)],
         *[F(f'{n}+{4 * k}', 'f', choices=[0]) for n in ('start', 'end', 'extent') for k in range(3)], F('hit+32', 'f', choices=[bits(1.)]), *[F(f'hit+{k}', 'f', choices=[0]) for k in (8, 12, 16, 20, 24, 28)]],
         [('ret', 'b'), ('hit+32', 'f'), *[(f'hit+{k}', 'f') for k in (20, 24, 28)]], title=_what + ' for a ray', this='elem', args=['&hit', '&matrix', 'scale', '&end', '&start', '&extent'], ret='b', edges=False, shape=aimed, host=_name,
         blocks={'elem': 0x60, 'matrix': 64, 'hit': 0x4C, 'start': 12, 'end': 12, 'extent': 12}, readable=['elem', 'matrix', 'hit', 'start', 'end', 'extent'], code=[(0xDCEE70, 0xDCF157), *_code], ignored={f'hit+{k}': 'the place, which follows from the time' for k in (8, 12, 16)},
         near={**{f'hit+{k}': 1e-2 for k in (20, 24, 28)}, 'hit+32': 2e-4}, note='rays only: a ray of a shot or of the sight has no width. Ours computes the place relative to the body, so the last bits differ'))


# The same ray at a whole body: a hull, a ball, a box and a capsule, each there or not. Which of them is hit, and equal times.
PARTS, SIDES = {'ball': ('geom+0', 1), 'box': ('geom+12', 3), 'pill': ('geom+24', 2), 'hull': ('geom+36', 0)}, 9


def a_body(v, r):
    aimed(v, r)
    at = [real(v[f'matrix+{48 + 4 * k}']) for k in range(3)]
    for part in ('ball', 'box', 'pill'):
        rows = hulls.turned(r) if r.random() < .7 else [[1., 0., 0.], [0., 1., 0.], [0., 0., 1.]]
        if any(abs(sum(x * x for x in row) - 1.) > 1e-6 for row in rows):
            rows = [[1., 0., 0.], [0., 1., 0.], [0., 0., 1.]]
        for a, row in enumerate(rows + [[r.choice([0., r.uniform(-40, 40)]) for _ in range(3)]]):
            for k in range(4):
                v[f'{part}+{16 * a + 4 * k}'] = bits(row[k] if k < 3 else float(a == 3))
    for n in range(SIDES):  # a box, cut by three more planes
        way = [float(n // 2 == k) * (1 - 2 * (n % 2)) for k in range(3)] if n < 6 else hulls.unit([r.gauss(0, 1) for _ in range(3)])
        for k in range(3):
            v[f'planes+{16 * n + 4 * k}'] = bits(way[k])
        v[f'planes+{16 * n + 12}'] = bits(r.uniform(5, 50))
    v['hull+64'] = SIDES
    for n in range(3):  # nearer to the middle of the level: the place of the hull is found by an inverse matrix
        v[f'matrix+{48 + 4 * n}'] = bits(at[n] / 10)
        for key in ('start', 'end'):
            v[f'{key}+{4 * n}'] = bits(real(v[f'{key}+{4 * n}']) - at[n] + real(v[f'matrix+{48 + 4 * n}']))
        v[f'size+{4 * n}'] = v['scale']


CASES.append(Case('ray_body', 0xDD3A30, 0xDD4C10, 'src/core/actor_collision.cpp:aggregate_line_check', {'part': 'BrushComponent'},
     [F('scale', 'f', .5, 1.5, far=False, edges=[1.]), *[F(f'elem+{64 + 4 * k}', 'f', 20, 60, far=False) for k in range(3)], *[F(f'{n}+{4 * k}', 'f', choices=[0]) for n in ('matrix', 'ball', 'box', 'pill') for k in range(16)],
      *[F(f'{p}+{64 + 4 * k}', 'f', 4, 60, far=False) for p, (_, sizes) in PARTS.items() for k in range(sizes)], *[F(f'{p}+{64 + 4 * sizes}', 'i', choices=[0]) for p, (_, sizes) in PARTS.items() if sizes],
      *[F(at[:5] + str(int(at[5:]) + 4), 'i', choices=[0, 1, 1]) for at, _ in PARTS.values()], F('hull+28', 'i', choices=[1]), F('hull+64', 'i', choices=[SIDES]), *[F(f'planes+{4 * k}', 'f', choices=[0]) for k in range(4 * SIDES)],
      *[F(f'{n}+{4 * k}', 'f', choices=[0]) for n in ('start', 'end', 'extent', 'size') for k in range(3)], F('hit+32', 'f', choices=[bits(1.)]), *[F(f'hit+{k}', 'f', choices=[0]) for k in (8, 12, 16, 20, 24, 28)]],
     [('ret', 'b'), ('hit+32', 'f'), *[(f'hit+{k}', 'f') for k in (8, 12, 16, 20, 24, 28)]], title='FKAggregateGeom::LineCheck for a ray', this='geom', args=['&hit', '&matrix', '&size', '&end', '&start', '&extent', 0, 0], ret='b', edges=False, shape=a_body,
     blocks={'geom': 0x30, 'elem': 0x60, 'ball': 0x50, 'box': 0x60, 'pill': 0x60, 'hull': 0x64, 'planes': 16 * SIDES, 'matrix': 64, 'hit': 0x4C, 'start': 12, 'end': 12, 'extent': 12, 'size': 12},
     refs={**{at: p for p, (at, _) in PARTS.items()}, 'hull+60': 'planes'}, readable=['geom', 'ball', 'box', 'pill', 'hull', 'planes', 'matrix', 'hit', 'start', 'end', 'extent', 'size'],
     code=[(0xDCF160, 0xDCF27A), (0xDCEE70, 0xDCF157), (0xDCFB80, 0xDD0A49), (0x116F870, 0x116FC20), (0xDD1310, 0xDD1B05), (0x4250E0, 0x4251C0), (0xDD2000, 0xDD2F50), (0x4465B0, 0x446800), (0x116EC80, 0x116EFFD), (0x5A5490, 0x5A55CD)],
     near={**{f'hit+{k}': 1e-2 for k in (20, 24, 28)}, 'hit+32': 2e-4, **{f'hit+{k}': .5 for k in (8, 12, 16)}}, ignored={f'hit+{k}': 'the rest of the answer, copied empty' for k in (0, 4, *range(36, 76, 4))}, stubs={0x44A940: Stub('the inverse', 1, anim.inverse)}, note='no part is marked for triangles only: UPhysicsAsset::LineCheck never asks for that'))
