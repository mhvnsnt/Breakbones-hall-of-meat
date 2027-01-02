"""How the pawns move: speed, step, walk. Addresses, field names and thresholds only."""
import math
import struct
import numpy as np
import unicorn.x86_const as ux
from bench import Case, F, bits, our_sines, real
from pcfn import Stub, our_estimate
from cases_moves import find, fire, fired

CASES = []


def case(*a, **k):
    CASES.append(Case(*a, **k))


def axes(key, lo, hi, **k):
    return [F(f'{key}+{4 * n}', 'f', lo, hi, **k) for n in range(3)]


def off(*keys, kind='b'):
    """Fields that both sides read and that stay 0 here."""
    return [F(k, kind, choices=[0]) for k in keys]


def direction(values, key):
    """The unit vector that a physics step makes of the acceleration before it asks for the speed."""
    v = np.array([values[f'{key}+{4 * k}'] for k in range(3)], np.uint32).view(np.float32)
    if (abs(v.astype(np.float64)) < np.float32(1e-4)).all():
        return [bits(float(c)) for c in v]
    q = v[0] * v[0] + v[1] * v[1] + v[2] * v[2]
    if q == 1:
        return [int(c) for c in v.view(np.uint32)]
    if q < np.float32(1e-8):
        return [0, 0, 0]
    root = np.uint32(our_estimate(int(q.view(np.uint32)), True)).view(np.float32)
    scale = (np.float32(3) - root * q * root) * (root * np.float32(.5))
    return [int((c * scale).view(np.uint32)) for c in v]


def runs(values, r):
    """What a person does: she runs, she brakes, or she pushes against her own run."""
    kind = r.random()
    if kind < .15:
        for k in range(3):
            values[f'self.Acceleration+{4 * k}'] = 0
    elif kind < .2:
        for k in range(3):
            values[f'self.Acceleration+{4 * k}'] = values[f'self.Velocity+{4 * k}'] = 0
    elif kind < .4:
        for k in range(3):
            values[f'self.Acceleration+{4 * k}'] = bits(-3. * real(values[f'self.Velocity+{4 * k}']))
    if r.random() < .8:
        values['self.Velocity+8'] = values['self.Acceleration+8'] = 0
    with np.errstate(all='ignore'):
        for k, v in enumerate(direction(values, 'self.Acceleration')):
            values[f'way+{4 * k}'] = v


SPEED = ['Velocity', 'Acceleration', 'RMVelocity']
case('calc_velocity', 0x12B3050, 0x12B3E4C, 'src/core/movement.cpp:1760', {'self': 'TdPlayerPawn', 'move': 'TdMove', 'mesh': 'TdSkeletalMeshComponent', 'controller': 'TdPlayerController'},
     [F('dt', 'f', .001, .1, far=False), F('limit', 'f', 0, 900), F('friction', 'f', 0, 12, far=False), F('brake', 'i', choices=[0, 1, 1]), *axes('self.Velocity', -700, 700), *axes('self.Acceleration', -3000, 3000),
      *[F(f'way+{4 * k}', 'f') for k in range(3)], *axes('self.RMVelocity', -700, 700), *axes('self.AngularVelocity', -9, 9), F('self.AccelRate', 'f', 0, 6144), F('self.TaserDamageLevel', 'f', 0, 120),
      F('move.SpeedModifier', 'f', 0, 2, edges=[1]), F('move.bUsePreciseLocation', 'b', choices=[0, 0, 0, 1]), *axes('move.RootMotionScale', -1, 1, choices=[bits(1.)]), F('self.BrakingFrictionStrength', 'f', 0, 3),
      F('self.Physics', 'y', choices=[1, 1, 2, 12, 13]), F('self.bForceMaxAccel', 'b', choices=[0, 0, 0, 1]), F('self.bForceMaxAccelOneFrame', 'b', choices=[0, 0, 0, 1]), *[F(f'self.Rotation+{4 * k}', 'i', -70000, 70000) for k in range(3)],
      F('mesh.RootMotionMode', 'y', choices=[2, 2, 2, 0, 1, 3]), F('mesh.PreviousRMM', 'y', choices=[0, 1, 2, 3]), *[F(f'mesh.RootMotionDelta+{16 + 4 * k}', 'f', -30, 30) for k in range(3)], F('self.bForceRMVelocity', 'b', choices=[0, 0, 0, 0, 0, 0, 0, 1]),
      F('self.bForceRegularVelocity', 'b', choices=[0, 0, 0, 1]), F('self.Controller', 'r:controller', choices=[1]), F('self.bIsCrouched', 'b'), F('self.bIsWalking', 'b'), F('self.CrouchedPct', 'f', 0, 1),
      F('self.WalkingPct', 'f', 0, 1), *off('controller.bPreciseDestination'), F('self.MovementState', 'y', choices=[0])],
     [*[(f'self.{v}+{4 * k}', 'f') for v in SPEED for k in range(3)], *[(f'self.AngularVelocity+{4 * k}', 'f') for k in range(3)], ('self.bForceMaxAccelOneFrame', 'b'),
      *[(f'mesh.RootMotionDelta+{16 + 4 * k}', 'f') for k in range(3)]],
     title='ATdPawn::vf_410', args=['&way', 'dt', 'limit', 'friction', 0, 'brake', 0], host='calc_velocity', arrays={'self.Moves': 1}, refs={'self.Moves[0]': 'move', 'self.Mesh': 'mesh', 'move.PawnOwner': 'self'},
     blocks={'way': 12}, readable=['way'], ignored={f'way+{4 * k}': 'ours works the direction out again for each part of the step' for k in range(3)}, code=[(0xEFC460, 0xEFD79E), (0x545E00, 0x545E37), (0x1172060, 0x117208E), (0x4A0D70, 0x4A0F10), (0x12B4870, 0x12B48B4), (0x11FAAD0, 0x11FAAD4), (0xEF9190, 0xEF9201)],
     stubs={0xF2DFE0: Stub('IsHumanControlled', 0, lambda m, this, args: 1)}, tables={0x2028088: our_sines}, shape=runs, same_estimate=True, note='nobody asks for a precise destination: only a game over the network sets it')


# The step. The world answers by the number of the question, so both programs must ask the same things in the same order.
def place_of(m, at):
    return struct.unpack('<3f', m.uc.mem_read(at, 12))


NEAR = [0, 128, 209, 213, 265, 267]  # the last four are heights around 1.9 and 2.4 of a way down of 37


def drawn(values, n):
    """What stands in the way at question `n`. The same rule is `NumberedWorld` in host_movement.cpp."""
    h = (values['world'] + n * 0x9E3779B9) & 0xFFFFFFFF
    def draw():
        nonlocal h
        h = (h * 0x0019660D + 0x3C6EF35F) & 0xFFFFFFFF
        return h >> 16
    draw()
    if draw() % 8 >= values['world.often']:
        return None
    kind, t = draw() % 8, draw() % 65 / 64.
    return dict(time=bits(NEAR[kind] / 4096. if kind < 6 else t), wall=draw() % 4, guard=draw() % 8 == 0)


def fresh(m, at, answer, way):
    """A new record of a contact, with the answer in it. The wall looks at the one who comes."""
    given = m.log['values']
    words = [0] * 19
    words[8], words[9], words[16] = bits(1.), 0xFFFFFFFF, 0xFFFFFFFF
    if answer:
        words[1] = m.objects['guard' if answer['guard'] else 'wall']
        normal = [real(given[f'world.wall{answer["wall"]}+{4 * k}']) for k in range(3)]
        words[5:8] = [bits(-v if sum(a * b for a, b in zip(normal, way)) > 0. else v) for v in normal]
        words[8] = answer['time']
        words[17] = given.get('inside', 0)
    m.uc.mem_write(at, struct.pack('<19I', *words))


def asks(m):
    m.log['event.asks'] = n = m.log.get('event.asks', 0) + 1
    return drawn(m.log['values'], n)


def go(m, this, args):
    """UWorld::MoveActor: the pawn goes as far as the answer lets it."""
    pawn, delta, rotation, flags, hit = args
    by, at = place_of(m, delta), pawn + 0xE8
    if by == (0., 0., 0.):
        m.uc.mem_write(hit + 4, bytes(4))
        m.uc.mem_write(hit + 0x20, struct.pack('<f', 1.))
        return 1
    answer = asks(m)
    n = m.log['event.moves'] = m.log.get('event.moves', 0) + 1
    if n <= 12:
        for k in range(3):
            m.log[f'event.move{n}+{4 * k}'] = bits(by[k])
    fresh(m, hit, answer, by)
    time = np.float32(real(answer['time']) if answer else 1.)
    m.uc.mem_write(at, struct.pack('<3f', *(float(np.float32(v) * time + np.float32(p)) for v, p in zip(by, place_of(m, at)))))
    return int(not answer)


def look(m, this, args):
    """UWorld::SingleLineCheck: gives 1 for a free way."""
    hit, source, end, start, flags, extent, light = args
    answer = asks(m)
    for name, at in (('end', end), ('start', start), ('extent', extent)):
        for k, v in enumerate(place_of(m, at)):
            m.log[f'event.look.{name}+{4 * k}'] = bits(v)
    fresh(m, hit, answer, [b - a for a, b in zip(place_of(m, start), place_of(m, end))])
    return int(not answer)


def wall_hit(m, this, args):
    if args[3] == m.objects['guard']:
        return 0  # APawn::HitWall: a pawn is no wall
    n = m.log['event.HitWall'] = m.log.get('event.HitWall', 0) + 1
    for k in range(3):
        m.log[f'event.wall+{4 * k}'] = args[k]
    if n == m.log['values']['falls_at']:  # what a script may do at a wall
        m.uc.mem_write(this + 0x68, bytes([m.log['values']['falls_to']]))
    return 0


def shifted(m, this, args):
    """The offset of the meshes, for a pawn that looks along x."""
    for at, k in ((m.objects[n] + 0x180 + 4 * k, k) for n in ('mesh', 'below') if n in m.objects for k in range(2)):
        m.uc.mem_write(at, struct.pack('<f', max(-32., min(32., struct.unpack('<f', m.uc.mem_read(at, 4))[0] + real(args[k])))))
    return 0


def steps(values, r):
    """Walls that stand straight or almost, ramps and floors, before a step of a usual length."""
    away, long = r.uniform(0, 2 * math.pi), r.choice([1, 5, 11, 13, 25, 60])
    ahead = [math.cos(away) * long, math.sin(away) * long, 0.]
    for k in range(3):
        values[f'delta+{4 * k}'], values[f'want+{4 * k}'] = bits(ahead[k]), bits(ahead[k] / long)
    for n, key in enumerate(('hit', 'world.wall0', 'world.wall1', 'world.wall2', 'world.wall3')):
        turn = away + math.pi + r.choice([0, 0, .2, -.2, .7, -.7, .9, -.9, 1.2, -1.2, 1.5, -1.5, 2.5, 3.1])
        z = r.choice([0., 0., 0., .05, .079, .081, .3, .6, .72, .9, 1., -.3])
        side = math.sqrt(1 - z * z)
        for k, v in enumerate((math.cos(turn) * side, math.sin(turn) * side, z)):
            values[f'{key}+{4 * k + (20 if key == "hit" else 0)}'] = bits(v)


def triple(key, out='f'):
    return [(f'{key}+{4 * k}', out) for k in range(3)]


# A move tells an actor that is not the level of the bump. That is another case.
WALL_EVENT = [F('falls_at', 'i', choices=[0, 0, 0, 0, 1, 2]), F('falls_to', 'i', choices=[2, 2, 0]), F('wall.bWorldGeometry', 'b', choices=[1]), F('guard.bWorldGeometry', 'b', choices=[1])]
WORLD = [F('world', 'i', 1, 0x7FFFFFFF, far=False), F('world.often', 'i', choices=[2, 4, 6, 7, 8]), *[f for n in range(4) for f in axes(f'world.wall{n}', -1, 1, far=False)]]
CYLINDER = [*axes('body.Translation', -10, 10, far=False, choices=[0, 0, bits(-8.)]), F('body.CollisionHeight', 'f', choices=[bits(90.)]), F('body.CollisionRadius', 'f', choices=[bits(30.)])]
MOVED = [*triple('self.Location'), ('event.asks', 'i'), ('event.moves', 'i'), *[o for n in range(1, 13) for o in triple(f'event.move{n}')], *[o for n in ('start', 'end', 'extent') for o in triple(f'event.look.{n}')],
         ('event.HitWall', 'i'), *triple('event.wall'), ('self.Physics', 'y')]
SIDE = (0x12B0EC0, 0x12B160B)
MOVES = {0xC12050: Stub('MoveActor', 5, go), 0xC14910: Stub('SingleLineCheck', 7, look), 0xB93830: Stub('the box of the pawn', 1, lambda m, this, args: m.uc.mem_write(args[0], struct.pack('<3f', 30., 30., 90.)) or args[0]),
         'TdPlayerPawn+0x1f0': Stub('HitWall', 5, wall_hit), 'TdPlayerPawn+0x424': Stub('the offset of the meshes', 4, shifted)}
case('step_up', 0x12B7860, 0x12B8A24, 'src/core/movement.cpp:2126', {'self': 'TdPlayerPawn', 'body': 'CylinderComponent', 'move': 'TdMove', 'wall': 'StaticMeshActor', 'guard': 'TdBotPawn', 'mesh': 'TdSkeletalMeshComponent'},
     [*WORLD, *CYLINDER, *axes('self.Location', -5000, 5000, far=False), *[F(f'down+{4 * k}', 'f', choices=[bits(v)]) for k, v in enumerate((0., 0., -1.))], *axes('want', -1, 1), *axes('delta', -60, 60), *[F(f'hit+{20 + 4 * k}', 'f', -1, 1) for k in range(3)], F('hit+32', 'f', 0, 1, choices=[0, 0, bits(.25)]),
      F('hit+4', 'r:wall', choices=[1]), F('hit+48', 'i', choices=[0]), F('self.MaxStepHeight', 'f', choices=[bits(35.), bits(24.)]), F('self.WalkableFloorZ', 'f', choices=[bits(.7), bits(.71)]), *[F(f'self.Rotation+{4 * k}', 'i', choices=[0]) for k in range(3)],
      F('mesh.Translation+0', 'f', choices=[0]), F('mesh.Translation+4', 'f', choices=[0]), F('self.bCollideWorld', 'b', choices=[1]), F('self.Physics', 'y', choices=[1]), F('self.MovementState', 'y', choices=[0]), F('move.bUseCustomCollision', 'b'), F('self.bJustTeleported', 'b'), *WALL_EVENT],
     [*MOVED, ('mesh.Translation+0', 'f'), ('mesh.Translation+4', 'f'), ('self.bJustTeleported', 'b'), ('self.EvadeTimer', 'f'), *[(f'hit+{20 + 4 * k}', 'f') for k in range(3)], ('hit+32', 'f')], title='ATdPawn::stepUp with AActor::TwoWallAdjust and ATdPawn::sideProbe', host='step_up',
     args=['&down', '&want', '&delta', '&hit'], arrays={'self.Moves': 1}, refs={'self.Moves[0]': 'move', 'move.PawnOwner': 'self', 'self.CylinderComponent': 'body', 'self.CollisionComponent': 'body', 'self.Mesh1p': 'mesh'},
     blocks={'down': 12, 'want': 12, 'delta': 12, 'hit': 76}, readable=['down', 'want', 'delta', 'hit'], code=[SIDE, (0xEF9AA0, 0xEF9DC4), (0x12C3790, 0x12C37F4)], globals={0x1FFBCA4: 0x3000}, classes={'guard': 0x205678C, 'wall': 0}, stubs=MOVES, shape=steps,
     ignored={f'hit+{k}': 'copied whole' for k in [*range(0, 20, 4), *range(36, 76, 4)]}, same_estimate=True, note='the world answers by the number of the question')


# The walk. Its speed is `calc_velocity`, its step is `step_up`. The rest of the tick goes to startNewPhysics.
def ledge(m, this, args):
    """The look for a ledge changes nothing for a pawn who does not avoid them."""
    m.uc.mem_write(args[0], struct.pack('<3I', *args[4:7]))
    return args[0]


def tell(name, then=None):
    def note(m, this, args):
        m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
        if then:
            then(m, this, args)
        return 0
    return note


def field(m, this, key, layout):
    at = this + m.layout.fields('TdPlayerPawn')[key][0]
    return at, struct.unpack(layout, m.uc.mem_read(at, struct.calcsize(layout)))[0]


def flag(m, this, key, value):
    at, _, _, bit = m.layout.fields('TdPlayerPawn')[key]
    word = struct.unpack('<I', m.uc.mem_read(this + at, 4))[0]
    m.uc.mem_write(this + at, struct.pack('<I', word & ~(1 << bit) | value << bit))


def may_fall(m, this, args):
    if m.log['values']['may_jump']:
        flag(m, m.objects['self'], 'bCanJump', int(m.log['values']['may_jump'] == 1))


def falling(m, this, args):
    if m.log['values']['after_fall'] != 1:
        m.uc.mem_write(this + 0x68, bytes([m.log['values']['after_fall']]))


def set_base(m, this, args):
    """AActor::SetBase, for a pawn without a skeleton below her."""
    at, before = field(m, this, 'Base', '<I')
    if args[0] != before:
        m.uc.mem_write(at, struct.pack('<I', args[0]))
        m.log['event.BaseChange'] = m.log.get('event.BaseChange', 0) + 1
    m.uc.mem_write(field(m, this, 'Floor', '<I')[0], struct.pack('<3I', *args[1:4]))
    return 0


def set_physics(m, this, args):
    """ATdPawn::setPhysics, only for the fall."""
    m.uc.mem_write(this + 0x68, bytes([args[0]]))
    m.uc.mem_write(field(m, this, 'EnterFallingHeight', '<I')[0], bytes(m.uc.mem_read(this + 0xF0, 4)))
    if field(m, this, 'Base', '<I')[1]:
        set_base(m, this, [0, *args[2:5]])
    m.log['event.PhysicsChangedFor'] = m.log.get('event.PhysicsChangedFor', 0) + 1
    return 0


def goes_on(m, this, args):
    m.log['event.goes_on'], m.log['event.left'], m.log['event.iteration'] = 1, args[0], args[1]
    return 0


def back(m, this, args):
    """UWorld::FarMoveActor to a free place."""
    flag(m, args[0], 'bJustTeleported', 1)
    set_base(m, args[0], [0, 0, 0, bits(1.)])
    m.uc.mem_write(args[0] + 0xE8, bytes(m.uc.mem_read(args[1], 12)))
    return 1


def strolls(values, r):
    """A pawn who walks on a floor or a ramp, mostly with a base that is where she thinks it is."""
    steps(values, r)
    away, speed = r.uniform(0, 2 * math.pi), r.choice([0, 0, 90, 300, 600])
    for k, v in enumerate((math.cos(away) * speed, math.sin(away) * speed, 0.)):
        values[f'self.Velocity+{4 * k}'] = bits(v)
        values[f'self.Acceleration+{4 * k}'] = bits(r.choice([0, 0, 3, 8]) * v)
    for key in ('self.Floor', 'world.wall1', 'world.wall2'):
        z = r.choice([1., 1., .995, .985, .97, .8, .72, .6])
        turn = r.uniform(0, 2 * math.pi)
        side = math.sqrt(1 - z * z)
        for k, v in enumerate((math.cos(turn) * side, math.sin(turn) * side, z)):
            values[f'{key}+{4 * k}'] = bits(v)
    if values['self.Base'] and r.random() < .8:
        for k in range(3):
            values[f'self.RelativeLocation+{4 * k}'] = bits(real(values[f'self.Location+{4 * k}']) - np.float32(real(values[f'wall.Location+{4 * k}'])))


def fixed(**k):
    return [F(key.replace('__', '.'), kind, choices=[v]) for key, (kind, v) in k.items()]


SURFACES = [f for n in ('wall', 'guard') for f in [*axes(f'{n}.Location', -600, 600, far=False), F(f'{n}.bCollideActors', 'b', choices=[1, 1, 1, 0]), F(f'{n}.bStatic', 'b'), F(f'{n}.bMovable', 'b')]]
FRICTIONS = [F(f'self.{k}{way}FrictionScale', 'f', 0, 2, far=False) for k in ('Upward', 'Downward') for way in ('Walk', 'Slide')]
case('walk', 0x12BEF70, 0x12C097C, 'src/core/movement.cpp:2210', {'self': 'TdPlayerPawn', 'body': 'CylinderComponent', 'move': 'TdMove', 'wall': 'StaticMeshActor', 'guard': 'TdBotPawn', 'mesh': 'TdSkeletalMeshComponent', 'below': 'TdSkeletalMeshComponent',
      'controller': 'TdPlayerController', 'volume': 'GravityVolume'},
     [F('self.bMovable', 'b', choices=[1]), *off('self.bStatic'), F('dt', 'f', .001, .2, far=False, edges=[.05, .1]), F('iteration', 'i', choices=[0, 0, 0, 1, 6]), *WORLD, *CYLINDER, *axes('self.Location', -600, 600, far=False), *axes('self.RelativeLocation', -600, 600), *SURFACES, *axes('self.Floor', -1, 1), *axes('self.Velocity', -700, 700),
      *axes('self.Acceleration', -3000, 3000), F('self.GroundSpeed', 'f', 100, 720), F('volume.GroundFriction', 'f', 0, 12, choices=[bits(v) for v in (8, 8, 3.25, 3.3, 3.35, 3.5, 4, 1, .2)]), *axes('volume.ZoneVelocity', -10, 10, choices=[0, 0, 0, bits(3.)]), F('volume.GravityZ', 'f', choices=[bits(-950.)]),
      F('self.GravityModifier', 'f', choices=[bits(1.), bits(.7)]), F('self.Base', 'r:wall', choices=[0, 1, 1, 1]), F('self.Controller', 'r:controller', choices=[0, 1, 1, 1, 1, 1]), F('self.bRunPhysicsWithNoController', 'b'), F('self.bForceFloorCheck', 'b', choices=[0, 0, 0, 1]), F('controller.MoveTimer', 'f', choices=[0, 0, 0, bits(-1.)]),
      *FRICTIONS, F('self.MinWalkFrictionModify', 'f', 0, .9, far=False), F('self.MaxWalkFrictionModify', 'f', 1, 2, far=False), F('move.FrictionModifier', 'f', 0, 2, edges=[1]), F('self.MaxStepHeight', 'f', choices=[bits(35.), bits(24.)]), F('self.WalkableFloorZ', 'f', choices=[bits(.7), bits(.71)]),
      F('self.bCanJump', 'b'), F('self.bCanWalkOffLedges', 'b'), F('self.bIsWalking', 'b'), F('self.bIsCrouched', 'b'), F('may_jump', 'i', choices=[0, 0, 1, 2]), F('after_fall', 'i', choices=[1, 1, 1, 0, 2]), *WALL_EVENT, F('self.Physics', 'y', choices=[1]), F('self.MovementState', 'y', choices=[0, 0, 0, 16, 38, 48]),
      F('self.TargetMeshTranslationZ', 'f', -10, 10, choices=[0, bits(-8.)]), *[F(f'{m}.Translation+{4 * k}', 'f', choices=[0, bits(-5.)] if k == 2 else [0]) for m in ('mesh', 'below') for k in range(3)], F('move.bUseCustomCollision', 'b'), F('self.bCollideWorld', 'b', choices=[1]), F('self.EvadeTimer', 'f', choices=[0]),
      *[F(f'self.Rotation+{4 * k}', 'i', choices=[0]) for k in range(3)], F('self.bJustTeleported', 'b'), F('self.AccelRate', 'f', choices=[bits(6144.)]), F('self.BrakingFrictionStrength', 'f', choices=[bits(1.)]), F('move.SpeedModifier', 'f', choices=[bits(1.)]), F('mesh.RootMotionMode', 'y', choices=[2]), F('mesh.PreviousRMM', 'y', choices=[2]),
      *off('self.bAvoidLedges', 'move.bAvoidLedges', 'self.bLockBase', 'self.bDeleteMe'), *fixed(self__bDirectHitWall=('b', 1), self__TaserDamageLevel=('f', 0), self__bForceMaxAccel=('b', 0), self__bForceMaxAccelOneFrame=('b', 0), self__bForceRMVelocity=('b', 0), self__bForceRegularVelocity=('b', 0), controller__bPreciseDestination=('b', 0), self__CrouchedPct=('f', bits(.4)), self__WalkingPct=('f', bits(.5)), move__bUsePreciseLocation=('b', 0))],
     [*MOVED, *triple('self.Velocity'), *triple('self.RMVelocity'), *triple('self.Acceleration'), *triple('self.Floor'), ('self.Base', 'r'), ('self.bForceFloorCheck', 'b'), ('self.bJustTeleported', 'b'), ('self.EvadeTimer', 'f'), ('self.EnterFallingHeight', 'f'), *triple('mesh.Translation'), *triple('below.Translation'), ('controller.MoveTimer', 'f'),
      ('self.bCanJump', 'b'), *[(f'event.{k}', 'i') for k in ('MayFall', 'Falling', 'BaseChange', 'PhysicsChangedFor', 'PostPhysWalking', 'goes_on', 'iteration')], ('event.left', 'f'), *fired('SetMove')],
     title='ATdPawn::physWalking', host='walk', args=['dt', 'iteration'], arrays={'self.Moves': 49}, shape=strolls, same_estimate=True, classes={'guard': 0x205678C, 'wall': 0},
     refs={**{f'self.Moves[{n}]': 'move' for n in (0, 16, 38, 48)}, 'move.PawnOwner': 'self', 'self.CylinderComponent': 'body', 'self.CollisionComponent': 'body', 'self.Mesh': 'mesh', 'self.Mesh1p': 'mesh', 'self.Mesh3p': 'below', 'self.PhysicsVolume': 'volume', 'controller.Pawn': 'self'},
     globals={0x1FFBCA4: 0x3000, 0x2020740: 0, 0x20555D0: 0x20555D0, 0x20555D4: 0},
     code=[(0x12B7860, 0x12B8A24), SIDE, (0xEF9AA0, 0xEF9DC4), (0x12C3790, 0x12C37F4), (0x12BA240, 0x12BA2D2), (0x11C29D0, 0x11C29DC), (0x12B0E90, 0x12B0EA0), (0x12B3050, 0x12B3E4C), (0xEFC460, 0xEFD79E), (0x545E00, 0x545E37), (0x12B4870, 0x12B48B4), (0x11FAAD0, 0x11FAAD4), (0xEF9190, 0xEF9201)],
     stubs={**MOVES, 0xF2DFE0: Stub('IsHumanControlled', 0, lambda m, this, args: 1), 0xEF90F0: Stub('AActor::GetGravityZ', 0, lambda m, this, args: real(m.log['values']['volume.GravityZ']), 'f'), 'TdPlayerPawn+0x3e4': Stub('CheckLedge', 12, ledge),
            0x446A20: Stub('IsProbing', 2, lambda m, this, args: 1), 0xEF9FD0: Stub('MayFall', 0, tell('MayFall', may_fall)), 0xEF99D0: Stub('Falling', 0, tell('Falling', falling)), 0xC15290: Stub('FarMoveActor', 5, back), 0xB822C0: Stub('GetWorldInfo', 0, lambda m, this, args: 0),
            0x11F3660: Stub('is she a guard', 0, lambda m, this, args: 0), 0x12BEB80: Stub('the material of a slide', 1, lambda m, this, args: 0), 'TdPlayerPawn+0x1ac': Stub('SetBase', 8, set_base), 'TdPlayerPawn+0x1e0': Stub('setPhysics', 5, set_physics), 'TdPlayerPawn+0x3e8': Stub('startNewPhysics', 2, goes_on),
            'TdPlayerController+0x3b4': Stub('PostPhysWalking', 1, tell('PostPhysWalking')), 0x11090D0: Stub('find a script function', 3, find), 0xB8E5D0: Stub('run a script function', 3, fire)},
     near={f'event.move{n}+{4 * k}': 0. for n in range(1, 13) for k in range(3)},  # the sign of a zero in a move of no length
     tables={0x2028088: our_sines}, note='the world answers by the number of the question. She avoids no ledge and does not swim. The material of an uncontrolled slide, SetBase and setPhysics are answered')


# Which movement a tick starts, and what goes before it.
def none(m, this, args):
    m.uc.mem_write(this + 0x68, bytes([args[0]]))
    return 0


ELSEWHERE = lambda name, words: Stub(name, words, lambda m, this, args: 0)
case('start_physics', 0x12B0960, 0x12B0ADB, 'src/core/movement.cpp:2963', {'self': 'TdPlayerPawn', 'body': 'CylinderComponent', 'move': 'TdMove', 'wall': 'StaticMeshActor', 'guard': 'TdBotPawn'},
     [F('dt', 'f', 0, .2, edges=[.0003]), F('iteration', 'i', 0, 9, edges=[7]), F('self.Physics', 'y', choices=[0, 3, 4, 5, 6, 7, 8, 9, 10, 11]), F('self.bUncontrolledSlide', 'b'), F('self.MovementState', 'y', choices=[0]), F('world', 'i', choices=[1]), F('world.often', 'i', choices=[0]), *off('self.bDeleteMe'),
      *off(*[f'self.{k}+{4 * n}' for k in ('Velocity', 'Acceleration') for n in range(3)], kind='f'), F('self.Base', 'r:wall', choices=[0]), F('self.bCollideWorld', 'b', choices=[1])],
     [('self.Physics', 'y'), ('self.bUncontrolledSlide', 'b')], title='ATdPawn::startNewPhysics', host='start_physics', args=['dt', 'iteration'], arrays={'self.Moves': 1}, refs={'self.Moves[0]': 'move', 'self.CylinderComponent': 'body', 'self.CollisionComponent': 'body'},
     stubs={'TdPlayerPawn+0x1e0': Stub('setPhysics', 5, none), 0xF04AB0: ELSEWHERE('physSwimming', 2), 0xF00C30: ELSEWHERE('physFlying', 2), 0xF057E0: ELSEWHERE('physSpider', 2), 0xF02030: ELSEWHERE('physLadder', 2),
            'TdPlayerPawn+0x230': ELSEWHERE('physRigidBody', 1), 'TdPlayerPawn+0x220': ELSEWHERE('physInterpolating', 1)},
     note='walk, fall and both wall movements are other cases. Ours has none for the rest: the moves fly by themselves')
case('perform_physics', 0x12B2D50, 0x12B2E13, 'src/core/me_parkour.cpp:3195', {'self': 'TdPlayerPawn'},
     [F('dt', 'f', .001, .2), F('self.bIsPlayingSlideEffect', 'b', choices=[0, 1, 1, 1]), F('self.SlideEffectUpdateTimer', 'f', -.1, .2), F('self.MovementState', 'y', choices=[0]), F('self.Physics', 'y', choices=[1]), *off('self.bDeleteMe')],
     [('self.SlideEffectUpdateTimer', 'f'), ('event.UpdateSlideEffect', 'i')], title='ATdPawn::performPhysics', host='perform_physics', args=['dt'], arrays={'self.Moves': 0},
     globals={0x20555F8: 0x20555F8, 0x20555FC: 0}, stubs={0xEFAD60: ELSEWHERE('APawn::performPhysics', 1), 0x11090D0: Stub('find a script function', 3, find), 0xB8E5D0: Stub('run a script function', 3, tell('UpdateSlideEffect'))},
     note='she is in no move: the two calls of a move are other cases, and so is the movement below')


# The acceleration that the stick asks for.
def power(m, this, args):
    return math.pow(m.x87(1), m.x87(0))


def floor(m, this, args):
    return math.floor(struct.unpack('<d', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4, 8))[0])  # the caller cleans up


SLOPES = [*[F(f'self.Rotation+{4 * k}', 'i', -70000, 70000) for k in range(3)]]
case('walk_acceleration', 0x12B57F0, 0x12B5DED, 'src/core/me_player.cpp:421', {'self': 'TdPlayerPawn', 'volume': 'PhysicsVolume'},
     [F('forward', 'f', -1, 1, choices=[0, 0, bits(1.), bits(-1.), bits(.5), bits(.03), bits(.71)]), F('strafe', 'f', -1, 1), F('turn', 'i', -3000, 3000), F('dt', 'f', .001, .1, far=False), *SLOPES, *axes('self.Velocity', -700, 700), F('self.SpeedSprintEnergy', 'f', 0, 320),
      F('self.SpeedMaxBaseVelocity', 'f', 200, 400), F('self.SpeedMinBaseVelocity', 'f', 0, 10), F('self.SpeedStrafeVelocityAccelerationFactor', 'f', 5, 10), F('self.SpeedWalkVelocityAccelerationFactor', 'f', 5, 10), F('self.SpeedEnergyDecelerationTime', 'f', 1, 3, far=False),
      F('self.SpeedEnergyDecelerationExponent', 'f', choices=[bits(.5), bits(4.), bits(1.)]), F('self.GroundSpeed', 'f', 100, 720), F('volume.GroundFriction', 'f', 0, 12), F('self.Physics', 'y', choices=[1, 1, 2])],
     [*triple('out'), ('self.SpeedSprintEnergy', 'f')], title='ATdPawn::GetWalkAcceleration', host='walk_acceleration', args=['&out', 'forward', 'strafe', 'turn', 'dt'], blocks={'out': 12}, refs={'self.PhysicsVolume': 'volume'}, code=[(0x4A0D70, 0x4A0F10)],
     tables={0x2028088: our_sines}, stubs={0x131172C: Stub('floor', 0, floor, 'd'), 0x1311720: Stub('pow', 0, power, '2')}, same_estimate=True)


# What an actor stands on.
def told(name, base):
    """Attach and Detach go to the base. A script that hears one sees the base of this moment."""
    def note(m, this, args):
        m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
        m.log[f'event.{name}.base'] = struct.unpack('<I', m.uc.mem_read(m.objects['self'] + 0x74, 4))[0] == m.objects[base]
        m.log[f'event.{name}.place'] = struct.unpack('<I', m.uc.mem_read(m.objects['self'] + 0x13C, 4))[0]
        m.log[f'event.{name}.listed'] = m.log.get('event.listed', 0) > 0 if name == 'Attach' else not m.log.get('event.struck', 0)
        assert args[0] == m.objects['self'] and this == m.objects[base], 'tells another actor'
        return 0
    return note


def listed(m, this, args):
    m.log['event.listed'] = m.log.get('event.listed', 0) + 1
    data = struct.unpack('<I', m.uc.mem_read(this, 4))[0]
    return -(data // 4) & 0xFFFFFFFF  # no place to write to


def struck(m, this, args):
    m.log['event.struck'] = m.log.get('event.struck', 0) + 1
    return 1


PLACE = lambda who: [F(f'{who}.Location+{4 * k}', 'f', -30000, 30000) for k in range(3)] + [F(f'{who}.Rotation+{4 * k}', 'i', -70000, 70000, choices=[0] if k else None) for k in range(3)]
for name, old, cls in (('set_base', 'guard', 'TdPlayerPawn'), ('set_base_again', 'wall', 'TdPlayerPawn'), ('set_base_actor', 'guard', 'InterpActor'), ('set_base_floor', 'guard', 'TdBotPawn')):
    man = cls != 'InterpActor'
    case(name, {'TdPlayerPawn': 0x12B2550, 'TdBotPawn': 0xB94730}.get(cls, 0xB94230), {'TdPlayerPawn': 0x12B2593, 'TdBotPawn': 0xB94780}.get(cls, 0xB94729), 'src/core/natives_engine.cpp:636', {'self': cls, 'wall': 'InterpActor', 'guard': 'InterpActor'},
         [*off('self.bDeleteMe'), F('new', 'b'), *axes('floor', -1, 1), *PLACE('self'), *PLACE('wall'), F('self.Base', 'r:' + old), F('wall.Base', 'r:self', choices=[0, 0, 0, 0, 0, 0, 0, 1]), F('guard.Base', 'r:self', choices=[0]),
          F('self.bHardAttach', 'b'), F('self.Role', 'y', choices=[3, 3, 3, 1]), F('self.bStatic', 'b', choices=[0, 0, 0, 0, 1]), F('self.bMovable', 'b', choices=[1, 1, 1, 0]), F('wall.bStatic', 'b'), F('wall.bMovable', 'b'),
          F('wall.bDeleteMe', 'b', choices=[0, 0, 0, 1]), F('wall.bWorldGeometry', 'b', choices=[0, 0, 0, 1]), F('guard.bWorldGeometry', 'b', choices=[0, 0, 0, 1]), F('self.BaseSkelComponent', 'i', choices=[0]), F('self.BaseBoneName+0', 'i', choices=[0]), F('self.BaseBoneName+4', 'i', choices=[0]),
          *([F('self.bLockBase', 'b', choices=[0, 0, 0, 1])] if cls == 'TdPlayerPawn' else [])],
         [('self.Base', 'r:' + old), ('self.BaseSkelComponent', 'i'), ('self.BaseBoneName+0', 'i'), ('self.BaseBoneName+4', 'i'), *triple('self.RelativeLocation'), *triple('self.RelativeRotation', 'i'), *(triple('self.Floor') if man else []), *[(f'event.{e}.{k}', t) for e in ('Attach', 'Detach') for k, t in (('base', 'i'), ('listed', 'i'), ('place', 'f'))],
          *[(f'event.{e}', 'i') for e in ('Attach', 'Detach', 'BaseChange')], ('event.listed', 'i'), ('event.struck', 'i')],
         title={'TdPlayerPawn': 'ATdPlayerPawn::SetBase with APawn::SetBase and AActor::SetBase', 'TdBotPawn': 'APawn::SetBase'}.get(cls, 'AActor::SetBase'), host='set_base', args=[('new', 'wall'), 'floor+0', 'floor+4', 'floor+8', 1, 0, 0, 0],
         code=[(0xB94730, 0xB94780), (0xB94230, 0xB94729), (0xB91D10, 0xB91DAA), (0x4A0D70, 0x4A0F10), (0x4FCE80, 0x4FD007), (0x583920, 0x583B92), (0x4465B0, 0x446800), (0x116F0A0, 0x116F1BC), (0xB8E500, 0xB8E56D)], tables={0x2028088: our_sines},
         globals={0x1FF8BD0: 0x1FF8BD0, 0x1FF8BD4: 0},
         stubs={0x5EE270: Stub('strike off the list', 1, struck), 0x40ADC0: Stub('add to the list', 3, listed), 0xB8F460: Stub('Detach', 1, told('Detach', old)), 0xB8F4B0: Stub('Attach', 1, told('Attach', 'wall')),
                0x11090D0: Stub('find a script function', 3, find), 0xB8E5D0: Stub('run a script function', 3, tell('BaseChange'))},
         arrays={'wall.Attached': 2, 'guard.Attached': 2}, empty=['self.StateFrame'],
         note='without a skeleton below, and outside a state of the script')
