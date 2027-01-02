"""Movers that come to stand in a pawn. Addresses, field names and thresholds only."""
import math
import struct
import numpy as np
from bench import Case, F, bits, our_sines, real
from cases_walk import drawn, fresh, CYLINDER, MOVED, MOVES, SIDE, WALL_EVENT, WORLD, axes, flag, off, steps, triple, wall_hit
from pcfn import Stub

CASES = []
PAWNS = ('she', 'he')


def place(m, at):
    return struct.unpack('<3f', m.uc.mem_read(at, 12))


def who(m, actor):
    return next(n for n in PAWNS if m.objects[n] == actor)


def told(m, what, name):
    m.log['event.trail'] = (m.log.get('event.trail', 0) * 31 + what * 2 + (name == 'she')) & 0xFFFFFFFF


def contacts(m, this, args):
    """The hash of the world: the pawns in the new place of the mover, she before he."""
    first, before = 0, None
    for n, name in enumerate(PAWNS):
        if m.log['values'][f'{name}_reached']:
            at = m.contacts + n * 0x50
            m.uc.mem_write(at, struct.pack('<II', 0, m.objects[name]) + bytes(0x28) + struct.pack('<I', m.objects['body']))
            if before:
                m.uc.mem_write(before, struct.pack('<I', at))
            first, before = first or at, at
    return first


def blocked(m, this, args):
    return m.log['values'][who(m, args[0]) + '_blocked']


def overlaps(m, this, args):
    name = who(m, this)
    told(m, 1, name)
    n = m.log[f'event.asked.{name}'] = m.log.get(f'event.asked.{name}', 0) + 1
    return m.log['values'][name + ('_still' if n == 1 else '_held')]


def line(m, this, args):
    hit, end, start, extent, flags = args
    for name, at in (('end', end), ('start', start)):
        for k, v in enumerate(place(m, at)):
            m.log[f'event.line.{name}+{4 * k}'] = bits(v)
    if m.log['values']['met']:
        m.uc.mem_write(hit + 0x14, struct.pack('<3I', *(m.log['values'][f'normal+{4 * k}'] for k in range(3))))
        m.uc.mem_write(hit + 0x20, struct.pack('<f', .5))
    return int(not m.log['values']['met'])


def moved(m, what, pawn, delta):
    name = who(m, pawn)
    told(m, what, name)
    n = m.log[f'event.moves.{name}'] = m.log.get(f'event.moves.{name}', 0) + 1
    for k, v in enumerate(delta):
        m.log[f'event.{name}.move{n}+{4 * k}'] = bits(v)
    at, _, _, bit = m.layout.fields('InterpActor')['bBlockActors']
    open_ = struct.unpack('<I', m.uc.mem_read(m.objects['self'] + at, 4))[0] >> bit & 1
    m.log['event.open'] = (m.log.get('event.open', 0) * 2 + open_) & 0xFFFFFFFF
    there = place(m, pawn + 0xE8)
    m.uc.mem_write(pawn + 0xE8, struct.pack('<3f', *(float(np.float32(a) + np.float32(b)) for a, b in zip(there, delta))))
    return 1


def tells(what, answer=None):
    def note(m, this, args):
        name = who(m, args[0] if this == m.objects['self'] else this)
        told(m, what, name)
        return m.log['values'][f'{name}_{answer}'] if answer else 0
    return note


def table(m):
    """The world with its hash of actors, whose fifth and next functions are ours."""
    at = m.spans_by_label
    m.contacts = at['contacts']
    m.uc.mem_write(at['world'] + 0x11C, struct.pack('<I', at['hash']))
    m.uc.mem_write(at['hash'], struct.pack('<I', at['hash'] + 0x10))
    m.uc.mem_write(at['hash'] + 0x10 + 0x1C, struct.pack('<I', 0xC0F2F0))


def doors(values, r):
    """A mover that goes a short way or turns a little, with pawns a few steps from its middle."""
    for k in range(3):
        here = real(values[f'self.Location+{4 * k}'])
        values[f'to+{4 * k}'] = bits(np.float32(here + r.choice([0, 0, r.uniform(-30, 30)])))
        values[f'turn+{4 * k}'] = values[f'self.Rotation+{4 * k}'] + r.choice([0, 0, 0, r.randint(-900, 900)]) & 0xFFFFFFFF
        for name in PAWNS:
            values[f'{name}.Location+{4 * k}'] = bits(np.float32(here + r.uniform(-250, 250)))


INPUTS = [F('self.bCollideActors', 'b', choices=[1, 1, 1, 1, 1, 1, 0]), F('self.Physics', 'y', choices=[7]), F('self.bBlockActors', 'b', choices=[1]), *axes('self.Location', -9000, 9000, far=False), *[F(f'self.Rotation+{4 * k}', 'i', -32768, 32768, far=False) for k in range(3)],
          F('self.DrawScale', 'f', choices=[bits(1.), bits(1.), bits(.75)]), *[F(f'self.DrawScale3D+{4 * k}', 'f', choices=[bits(1.), bits(1.), bits(2.)]) for k in range(3)], *axes('self.PrePivot', -50, 50, far=False, choices=[0, 0, bits(16.)]),
          *axes('to', -10000, 10000, far=False), *[F(f'turn+{4 * k}', 'i', -40000, 40000, far=False) for k in range(3)], F('met', 'b'), *axes('normal', -1, 1, far=False), F('body.CollisionRadius', 'f', choices=[bits(30.), bits(34.)]), F('body.BlockNonZeroExtent', 'b', choices=[1]),
          *[f for n in PAWNS for f in (*axes(f'{n}.Location', -9000, 9000, far=False), F(f'{n}_reached', 'b', choices=[1, 1, 1, 0]), F(f'{n}_blocked', 'b', choices=[1, 1, 1, 0]), F(f'{n}_still', 'b'), F(f'{n}_held', 'b'), F(f'{n}_no', 'b', choices=[0, 0, 0, 1]),
                                        F(f'{n}.bPushedByEncroachers', 'b', choices=[1, 1, 1, 0]), F(f'{n}.bCollideActors', 'b', choices=[1, 1, 1, 0]), F(f'{n}.Physics', 'y', choices=[1, 1, 2, 10, 7]), F(f'{n}.Base', 'r:self', choices=[0, 0, 0, 0, 1]), F(f'{n}.bForceFloorCheck', 'b'), *off(f'{n}.bWorldGeometry', f'{n}.bDeleteMe'))]]
CASES.append(Case('mover_push', 0xC12F50, 0xC139B2, 'src/core/mover_push.cpp:142', {'self': 'InterpActor', 'she': 'TdPlayerPawn', 'he': 'TdBotPawn', 'body': 'CylinderComponent'}, INPUTS,
     [('ret', 'b'), *triple('self.Location'), *triple('self.Rotation', 'i'), ('self.bBlockActors', 'b'), ('event.trail', 'i'), ('event.open', 'i'), *triple('event.line.start'), *triple('event.line.end'),
      *[o for n in PAWNS for o in (*triple(f'{n}.Location'), (f'{n}.bForceFloorCheck', 'b'), (f'event.moves.{n}', 'i'), *[t for k in (1, 2, 3) for t in triple(f'event.{n}.move{k}')])]],
     title='UWorld::CheckEncroachment for a mover', ret='i', this='world', args=['&self', 'to+0', 'to+4', 'to+8', 'turn+0', 'turn+4', 'turn+8', 0], blocks={'world': 0x140, 'hash': 0x80, 'contacts': 0xA0}, readable=['world', 'hash', 'contacts'],
     refs={'she.CylinderComponent': 'body', 'he.CylinderComponent': 'body'}, globals={0x1FFBCA4: 'world', 0x20186E0: 0x1000, 0x20186EC: 0x2000}, setup=table, shape=doors, tables={0x2028088: our_sines}, scratch={0x20186E0: 4, 0x20186EC: 4},
     code=[(0xB5F1F0, 0xB5F57A), (0xB5F870, 0xB5FABB), (0x583920, 0x583B92), (0x4465B0, 0x446800), (0xB900B0, 0xB900CD), (0xB51760, 0xB51787), (0x48DAB0, 0x48DB0D), (0xF2E450, 0xF2E45D), (0xB99630, 0xB99633), (0x4FCE80, 0x4FD007)],
     stubs={0xC0F2F0: Stub('the actors in the place', 9, contacts), 0xB91DB0: Stub('IsBlockedBy', 2, blocked), 0xB93A80: Stub('IsOverlapping', 3, overlaps), 0xC17320: Stub('ActorLineCheck', 5, line), 0xEFA280: Stub('MoveSmooth', 3, lambda m, this, args: moved(m, 2, this, [real(v) for v in args])),
            0xC12050: Stub('MoveActor', 5, lambda m, this, args: moved(m, 3, args[0], place(m, args[1]))), 0xC0F4A0: Stub('EncroachingOn', 1, tells(4, 'no')), 0xC0F410: Stub('RanInto', 1, tells(5)), 0xC0F450: Stub('EncroachedBy', 1, tells(6)),
            0xC18BB0: Stub('ForceUpdateComponents', 2, lambda m, this, args: 0), 0xB965E0: Stub('GetBoundingCylinder', 2, lambda m, this, args: [m.uc.mem_write(a, struct.pack('<f', 40.)) for a in args] and 0),
            0xB822C0: Stub('GetWorldInfo', 0, lambda m, this, args: 0), 0x61D120: Stub('the end of the list', 0, lambda m, this, args: 0)},
     note='the world answers by the number of the pawn; the search for the pawns and the touches are not in it'))


# A move of a pawn. The world gives one contact. The search for it, the touches and the zone are other cases.
def contact(m, this, args):
    way = place(m, m.spans_by_label['delta'])
    m.log['event.moves'] = m.log.get('event.moves', 0) + 1
    m.log['event.asks'] = m.log.get('event.asks', 0) + 1
    answer = drawn(m.log['values'], 1)
    if not answer:
        return 0
    fresh(m, m.spans_by_label['met'], answer, way)
    return m.spans_by_label['met']


def far(m, this, args):
    if m.log['values']['fits']:
        m.uc.mem_write(this + 0xE8, struct.pack('<3I', *args[:3]))
    return m.log['values']['fits']


def bump(m, this, args):
    number = next(n for n, name in ((1, 'self'), (2, 'wall'), (3, 'guard')) if m.objects[name] == this)
    if number == 2:
        return 0  # the event of a placed mesh is empty, ours does not call it
    m.log['event.bumps'] = m.log.get('event.bumps', 0) * 4 + number
    for k in range(3):
        m.log[f'event.bump+{4 * k}'] = args[2 + k]
    return 0


def found(m):
    actor = struct.unpack('<I', m.uc.mem_read(m.spans_by_label['hit'] + 4, 4))[0]
    m.log['event.actor'] = 0 if not actor else 1 if actor == m.objects['wall'] else 2


def moving(values, r):
    steps(values, r)
    values['delta+8'] = values['up']
    if r.random() < .05:
        values.update({f'delta+{4 * k}': 0 for k in range(3)})
    values.update({f'rot+{4 * k}': values[f'self.Rotation+{4 * k}'] for k in range(3)})


for _name, _who, _she in (('move_actor', 'TdPlayerPawn', 1), ('move_actor_guard', 'TdBotPawn', 0)):
    CASES.append(Case(_name, 0xC12050, 0xC12F4A, 'src/core/movement.cpp:move', {'self': _who, 'body': 'CylinderComponent', 'wall': 'StaticMeshActor', 'guard': 'TdBotPawn'},
         [*WORLD, *CYLINDER, *axes('self.Location', -5000, 5000, far=False), *axes('delta', -60, 60), *axes('want', -1, 1), F('up', 'f', -30, 30, far=False, choices=[0, 0, bits(-37.)]), F('flags', 'i', choices=[0, 0, 1]), *[F(f'rot+{4 * k}', 'i') for k in range(3)], F('inside', 'b', choices=[0, 0, 0, 1]), F('fits', 'b', choices=[1, 1, 0]),
          *[F(f'self.Rotation+{4 * k}', 'i', -32768, 32768, far=False) for k in range(3)], F('self.bCollideWorld', 'b', choices=[1, 1, 1, 1, 0]), F('self.bCollideActors', 'b', choices=[0]), F('self.bBlockActors', 'b', choices=[1]), F('self.bDeleteMe', 'b', choices=[0]), F('self.bStatic', 'b', choices=[0]),
          F('self.bMovable', 'b', choices=[1]), F('self.bAlwaysEncroachCheck', 'b', choices=[0]), F('self.Physics', 'y', choices=[1, 1, 2, 10, 13]), F('self.Base', 'r:wall', choices=[0, 1]), F('self.bHardAttach', 'b', choices=[0, 0, 0, 1]), F('self.BaseSkelComponent', 'r:body', choices=[0, 0, 0, 1]), F('self.Controller', 'r:wall', choices=[0]), F('guard.Controller', 'r:wall', choices=[0]), *axes('self.RelativeLocation', -90, 90, far=False),
          *axes('wall.Location', -5000, 5000, far=False), F('wall.Base', 'r:self', choices=[0]), F('guard.Base', 'r:self', choices=[0]), F('wall.bWorldGeometry', 'b'), F('guard.bWorldGeometry', 'b', choices=[0]), F('wall.bDeleteMe', 'b', choices=[0]), F('guard.bDeleteMe', 'b', choices=[0]), *[F(f'hit+{20 + 4 * k}', 'f', choices=[0]) for k in range(3)]],
         [*triple('self.Location'), *triple('self.Rotation', 'i'), *triple('self.RelativeLocation'), ('hit+32', 'f'), ('event.actor', 'i'), ('event.asks', 'i'), ('event.bumps', 'i'), *triple('event.bump')], title='UWorld::MoveActor of ' + ('Faith' if _she else 'a policeman'), this='level', args=['&self', '&delta', '&rot', 'flags', '&hit'],
         host='move_actor', blocks={'level': 0x180, 'delta': 12, 'rot': 12, 'hit': 76, 'met': 76}, readable=['level', 'delta', 'rot', 'hit', 'met'], refs={'self.CylinderComponent': 'body', 'self.CollisionComponent': 'body'}, globals={0x1FFBCA4: 'level', 0x20186E0: 0x1000, 0x20186EC: 0x2000},
         scratch={0x20186E0: 4, 0x20186EC: 4}, shape=moving, after=found, same_estimate=True, code=[(0x48DAB0, 0x48DB0D), (0x4250E0, 0x4251C0), (0xB52710, 0xB52730), (0xB51760, 0xB51787), (0xC103E0, 0xC1043E), (0xC103B0, 0xC103DD), (0xC0F0F0, 0xC0F0F3)],
         stubs={0xC160B0: Stub('is the body attached', 0, lambda m, this, args: 0), 0xC10F70: Stub('MultiLineCheck', 7, contact), 0xB93830: Stub('the box of the pawn', 1, lambda m, this, args: m.uc.mem_write(args[0], struct.pack('<3f', 30., 30., 90.)) or args[0]), 0xB91DB0: Stub('IsBlockedBy', 2, lambda m, this, args: 1), 0xEEDBF0: Stub('SetLocation', 3, far),
                0xC0F510: Stub('Bump', 5, bump), 0xB96660: Stub('the touches that end', 0, lambda m, this, args: 0), _who + '+0x114': Stub('ForceUpdateComponents', 2, lambda m, this, args: 0), _who + '+0x1cc': Stub('SetZone', 2, lambda m, this, args: 0),
                _who + '+0x244': Stub('the place of the lights', 0, lambda m, this, args: 0), _who + '+0x150': Stub('is it the player', 0, lambda m, this, args, she=_she: she), 0x61D120: Stub('the end of the list', 0, lambda m, this, args: 0), 0x11731B0: Stub('the end of the block', 1, lambda m, this, args: 0)},
         ignored={f'hit+{k}': 'copied whole' for k in range(0, 76, 4) if k != 32}, arrays={'self.Attached': 0}, note='one contact for each move; nothing hangs on the pawn'))
CASES.append(Case('move_smooth', 0xEFA280, 0xEFA7B6, 'src/core/movement.cpp:2811', {'self': 'TdPlayerPawn', 'body': 'CylinderComponent', 'move': 'TdMove', 'wall': 'StaticMeshActor', 'guard': 'TdBotPawn', 'mesh': 'TdSkeletalMeshComponent'},
     [*WORLD, *CYLINDER, *axes('self.Location', -5000, 5000, far=False), *axes('want', -1, 1), *axes('delta', -60, 60), *[F(f'hit+{20 + 4 * k}', 'f', -1, 1) for k in range(3)],
      F('self.MaxStepHeight', 'f', choices=[bits(35.), bits(24.)]), F('self.WalkableFloorZ', 'f', choices=[bits(.7), bits(.71)]), *[F(f'self.Rotation+{4 * k}', 'i', choices=[0]) for k in range(3)],
      F('mesh.Translation+0', 'f', choices=[0]), F('mesh.Translation+4', 'f', choices=[0]), F('self.bCollideWorld', 'b', choices=[1]), F('self.Physics', 'y', choices=[1]), F('self.MovementState', 'y', choices=[0]), F('move.bUseCustomCollision', 'b'), F('self.bJustTeleported', 'b'), *off('self.bDeleteMe'), F('up', 'f', choices=[0, 0, bits(6.), bits(-6.), bits(60.)]), *WALL_EVENT],
     [*MOVED, ('mesh.Translation+0', 'f'), ('mesh.Translation+4', 'f'), ('self.bJustTeleported', 'b'), ('self.EvadeTimer', 'f')], title='AActor::MoveSmooth of a pawn', args=['delta+0', 'delta+4', 'delta+8'], arrays={'self.Moves': 1},
     refs={'self.Moves[0]': 'move', 'move.PawnOwner': 'self', 'self.CylinderComponent': 'body', 'self.CollisionComponent': 'body', 'self.Mesh1p': 'mesh'}, code=[(0x12B7860, 0x12B8A24), SIDE, (0xEF9AA0, 0xEF9DC4), (0x12C3790, 0x12C37F4)],
     globals={0x1FFBCA4: 0x3000}, classes={'guard': 0x205678C, 'wall': 0}, stubs={**MOVES, 'TdPlayerPawn+0x20c': Stub('processHitWall', 4, wall_hit)}, shape=lambda values, r: (steps(values, r), values.update({'delta+8': values['up']})), same_estimate=True, near={f'event.move3+{4 * k}': 1e-6 for k in range(3)},  # the sign of what is left of a step in a corner
     note='the world answers by the number of the question'))
