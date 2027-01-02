"""The moves of Faith and of the policemen (TdMove and below). Addresses, field names and thresholds only."""
import math
import struct
from bench import Case, F, bits, our_sines, real
import contacts
from pcfn import BenchFailure, Stub

CASES = []

# A script function that a move calls: where the program keeps its name, and the small function that makes the call.
EVENTS = {
    'OnMoveTimer': (0x2055704, 0x11F1F30, 0x11F1F5E), 'FailedToReachPreciseLocation': (0x20556C4, 0x11F1FD0, 0x11F1FFE),
    'ReachedPreciseLocationAndRotation': (0x2055734, 0x11F1FA0, 0x11F1FCE), 'ReachedPreciseLocation': (0x205572C, 0x11F2000, 0x11F202E),
    'ReachedPreciseRotation': (0x205573C, 0x11F2030, 0x11F205E), 'AbortMove': (0x2055694, 0x11F20C0, 0x11F20EE),
    'CloseToGround': (0x20556BC, 0x11F2550, 0x11F257E), 'Falloff': (0x20556D4, 0x11F2310, 0x11F233E), 'AbortBarge': (0x205568C, 0x11F2350, 0x11F237E),
    'StopClimbDownFast': (0x2055784, 0x11F24E0, 0x11F250E), 'AbortShimmy': (0x205569C, 0x11F25E0, 0x11F2620),
    'StartShimmyAroundCorner': (0x205577C, 0x11F2620, 0x11F265B), 'CanShimmyAroundCorner': (0x20556B4, 0x11F2660, 0x11F26AD),
    'UpdateGrabType': (0x20557C4, 0x11F26B0, 0x11F26F0), 'TriggerDamage': (0x20557AC, 0x11F2760, 0x11F279B),
    'SetPawnRotation': (0x2055754, 0x11F2810, 0x11F2850), 'PerformDoubleJump': (0x205570C, 0x11F2870, 0x11F289E),
    'FoundPossibleHandPlant': (0x20556DC, 0x11F28A0, 0x11F28CE), 'PrepareForForwardImpact': (0x205571C, 0x11F2910, 0x11F293E),
    'PlayForwardImpact': (0x2055714, 0x11F2940, 0x11F296E), 'SetMove': (0x20555D0, 0, 0), 'FallingOffWall': (0x2055510, 0x11F36F0, 0x11F371E),
    'StartAnticipation': (0x205576C, 0x11F2160, 0x11F218E), 'PrepareForGrab': (0x2055724, 0, 0), 'AbortSlide': (0x20556A4, 0, 0),
    'FoundReachableHandPlant': (0x20556E4, 0x11F2100, 0x11F212E),
}
# The arguments that a case compares, and where a script function finds them.
ARGUMENTS = {'SetMove': {'NewMove': (0, 'y'), 'bCheckCanDo': (8, 'b')}, 'AbortShimmy': {'bForceVelStop': (0, 'b')}, 'SetPawnRotation': {'RadAngle': (0, 'f')},
             'StartShimmyAroundCorner': {'ShimmyAction': (0, 'y')}, 'CanShimmyAroundCorner': {'ShimmyAction': (0, 'y')}, 'UpdateGrabType': {'bMovingLeft': (0, 'b')}, 'TriggerDamage': {'TracePawn': (0, 'r')}}
ANSWERS = {'CanShimmyAroundCorner': 4}
BASE, PHYSICS_BASE = 0x11FCE10, 0x1206DF0  # UTdMove::TickMove and UTdPhysicsMove::TickMove
LOCAL_TRACE, BLOCKING_TRACE, CAN_UNCROUCH = (0x11F3F40, 0x11F4047), (0x11F97E0, 0x11F9857), (0x11FA8D0, 0x11FA9CF)
ROTATION, UNIT_AXES = (0x116E670, 0x116E6CE), (0x4A0D70, 0x4A0F10)


def vector(m, at):
    return struct.unpack('<3I', m.uc.mem_read(at, 12))


def axes(key, lo, hi, **k):
    return [F(f'{key}+{4 * n}', 'f', lo, hi, **k) for n in range(3)]


def angles(key, lo=-70000, hi=70000, **k):
    return [F(f'{key}+{4 * n}', 'i', lo, hi, **k) for n in range(3)]


def off(*keys, kind='b'):
    """Fields that both sides read and that stay 0 here."""
    return [F(k, kind, choices=[0]) for k in keys]


def find(m, this, args):
    if args[1]:
        raise BenchFailure(f'looks for the script function {args[0]:x}, {args[1]}')
    return args[0]


def fire(m, this, args):
    name = next((k for k, v in EVENTS.items() if v[0] == args[0]), None)
    key = f'event.{name}'
    m.log[key] = m.log.get(key, 0) + 1
    for argument, (at, kind) in ARGUMENTS.get(name, {}).items() if args[1] else ():  # a class can have the event without the argument
        v = struct.unpack('<I', m.uc.mem_read(args[1] + at, 4))[0]
        m.log[f'{key}.{argument}'] = v & 0xFF if kind == 'y' else v & 1 if kind == 'b' else 1 + sorted(m.objects).index(next(k for k, o in m.objects.items() if o == v)) if kind == 'r' and v else v
    if name in ANSWERS:
        m.uc.mem_write(args[1] + ANSWERS[name], struct.pack('<I', m.log['values'][f'answer.{name}']))


def oracle(given, start, end, extent, flags):
    """An answer that depends on the question alone: two programs that ask in another order still get the same one. The same rule is in host_td_moves.inc."""
    h = given['oracle']
    for v in (*start, *end, *extent, flags):
        h = ((h ^ (0 if v == 0x80000000 else 0x7FC00000 if v & 0x7FFFFFFF > 0x7F800000 else v)) * 0x01000193 + 0x9E3779B9) & 0xFFFFFFFF
        h ^= h >> 15
    mesh = h >> 7 & 1
    def draw():
        nonlocal h
        h = (h * 0x0019660D + 0x3C6EF35F) & 0xFFFFFFFF
        return h >> 16
    odd, a, b = given['oracle.odd'], *([real(v) for v in at] for at in (start, end))
    if draw() % 8 >= given['oracle.often'] or not odd and a[:2] == b[:2] and a[2] < b[2]:
        return None  # in a tidy world the room above her is free
    t = draw() % 64 / 64.
    if draw() % 4 or not odd:
        t = given['oracle.time'] / 64.  # mostly one distance for all the questions of a row
    kind = draw() % 8 if odd else 0
    if not odd and a[:2] != b[:2]:  # a tidy world: one wall, at one place
        wall, place = [real(given[f'oracle.wall+{4 * k}']) for k in (0, 1)], real(given['oracle.place'])
        gone = wall[0] * (b[0] - a[0]) + wall[1] * (b[1] - a[1])
        t = (place - (wall[0] * a[0] + wall[1] * a[1])) / gone if gone < 0. else -1.
        if not 0. <= t <= 1.:
            return None
    other = [draw() % 257 / 128. - 1. for _ in range(3)]
    flat = [real(given[f'oracle.wall+{4 * k}']) for k in range(3)]
    normal = other if kind == 7 else [0., 0., 1.] if a[0] == b[0] and a[1] == b[1] else flat
    long = math.sqrt((b[0] - a[0]) ** 2 + (b[1] - a[1]) ** 2)
    if 2 < kind < 7 and long > 0.:
        normal = [(a[0] - b[0]) / long, (a[1] - b[1]) / long, 0.]  # a wall that stands straight before the trace
    if sum(n * (y - x) for n, x, y in zip(normal, a, b)) > 0.:
        normal = [-v for v in normal]  # a contact looks at the start of the trace
    time, place = contacts.reported(bits(t) | mesh, start, end, flags) or (bits(t), [bits(x + (y - x) * t) for x, y in zip(a, b)])
    return dict(time=time, location=place, normal=[bits(v) for v in normal])


def traced(m, end, start, extent, flags):
    """One question to the world. Gives the number of the question, or 0 for no hit."""
    if 'oracle' in m.log['values']:
        m.log['answer'] = oracle(m.log['values'], vector(m, start), vector(m, end), vector(m, extent), flags)
        return int(m.log['answer'] is not None)
    n = m.log['traces'] = m.log.get('traces', 0) + 1
    for name, at in (('end', end), ('start', start), ('extent', extent)):
        for k, v in enumerate(vector(m, at)):
            m.log[f'trace{n}.{name}+{4 * k}'] = v
    m.log[f'trace{n}.flags'] = flags
    m.log['contact'] = contacts.reported(m.log['values'].get(f'trace{n}.time', 0), vector(m, start), vector(m, end), flags)
    if f'trace{n}.hit' not in m.log['values']:
        raise BenchFailure(f'asks the world a question of number {n}')
    return n if m.log['values'][f'trace{n}.hit'] else 0


def write_hit(m, n, at):
    given = m.log['values']
    if 'oracle' in given:
        a = m.log['answer']
        m.uc.mem_write(at + 8, struct.pack('<7I', *a['location'], *a['normal'], a['time']))
        return
    for key, to in (('location', 8), ('normal', 0x14)):
        m.uc.mem_write(at + to, struct.pack('<3I', *(given.get(f'trace{n}.{key}+{4 * k}', 0) for k in range(3))))
    m.uc.mem_write(at + 0x20, struct.pack('<I', given.get(f'trace{n}.time', bits(.5))))
    if m.log['contact']:
        time, place = m.log['contact']
        m.uc.mem_write(at + 8, struct.pack('<3I', *place))
        m.uc.mem_write(at + 0x20, struct.pack('<I', time))


def many(m, this, args):
    """UWorld::MultiLineCheck: a record in the temporary memory for a hit."""
    _, end, start, extent, flags, source, light = args
    n = traced(m, end, start, extent, flags)
    if not n:
        return 0
    at = m.spans_by_label['record']
    write_hit(m, n, at)
    return at


def one(m, this, args):
    """UWorld::SingleLineCheck: gives 1 for a free way."""
    hit, source, end, start, flags, extent, light = args
    n = traced(m, end, start, extent, flags)
    if n:
        write_hit(m, n, hit)
    return int(not n)


def count(key, answer=0):
    def note(m, this, args):
        m.log[key] = m.log.get(key, 0) + 1
        return answer
    return note


def hits(*numbers, place=5000, **k):
    """What the world answers."""
    out = []
    for n in numbers:
        out += [F(f'trace{n}.hit', 'b'), F(f'trace{n}.time', 'f', 0, 1, far=False), *axes(f'trace{n}.location', -place, place), *axes(f'trace{n}.normal', -1, 1, far=False)]
    return out


def walls(often=(3, 6, 7, 8)):
    """A world that answers each question by its content. Most of its walls look the same way."""
    return [F('oracle.odd', 'i', choices=[0, 1]), F('oracle', 'i', 1, 0x7FFFFFFF), F('oracle.often', 'i', choices=list(often)), F('oracle.time', 'i', 0, 64), F('oracle.place', 'f', -5000, 5000, far=False), F('oracle.wall+0', 'f', -1, 1, far=False), F('oracle.wall+4', 'f', -1, 1, far=False),
            F('oracle.wall+8', 'f', choices=[0, 0, 0, bits(.1), bits(.3)])]


def scene(values, r):
    """Half of the rows are a tidy place: a wall that she faces and nears, with a ledge at the height of her hands. The rest stays as drawn."""
    if r.random() < .5:
        return
    yaw = r.uniform(0, 2 * math.pi)
    put = lambda key, v: values.__setitem__(key, bits(v)) if key in values else None
    near = lambda v, by: v + r.uniform(-by, by)
    face = [math.cos(yaw), math.sin(yaw)]
    for key, turn in (('pawn.Rotation', r.choice([0, 0, 0, .3, -.3, .9, -.9])), ('controller.Rotation', r.choice([0, 0, .5, -.5]))):
        if key + '+4' in values:
            values[key + '+0'], values[key + '+8'] = r.choice([0, 0, 1500, 64000]), 0
            values[key + '+4'] = int((yaw + turn) * 32768 / math.pi) & 0xFFFF
    for key in ('oracle.wall', 'pawn.MoveNormal'):
        for k in (0, 1):
            put(f'{key}+{4 * k}', -face[k])
        put(f'{key}+8', 0.)
    if 'oracle.odd' in values:
        values['oracle.odd'], values['oracle.often'] = 0, 8
        values['oracle.time'] = r.randint(8, 56)
        at = 'pawn.Location' if 'pawn.Location+0' in values else 'pawn.MoveLedgeLocation'
        here = [real(values[f'{at}+{4 * k}']) for k in (0, 1)]
        values['oracle.place'] = bits(-face[0] * here[0] - face[1] * here[1] - r.uniform(5, 70))
    speed = r.uniform(100, 700)
    for k in (0, 1):
        put(f'pawn.Velocity+{4 * k}', near(face[k] * speed, 60))
    put('pawn.Velocity+8', r.uniform(-300, 300))
    put('pawn.bIllegalLedgeTimer', 0.)
    put('pawn.EvadeTimer', 0.)
    if 'pawn.Location+0' in values and 'pawn.MoveLedgeLocation+0' in values:
        gap = r.uniform(5, 120)
        for k in (0, 1):
            put(f'pawn.MoveLedgeLocation+{4 * k}', real(values[f'pawn.Location+{4 * k}']) + face[k] * gap)
        put('pawn.MoveLedgeLocation+8', real(values['pawn.Location+8']) + r.uniform(0, 160))
    put('pawn.MoveLedgeNormal+0', 0.)
    put('pawn.MoveLedgeNormal+4', 0.)
    put('pawn.MoveLedgeNormal+8', 1.)
    put('self.GrabDesiredLedgeOffset+8', r.uniform(40, 100))
    put('self.IntoGrabMinInitialAlignSpeed', r.uniform(-100, 150))
    for key in ('trace1.normal',):
        for k in (0, 1):
            put(f'{key}+{4 * k}', -face[k])


def asked(*numbers):
    return [('traces', 'i')] + [(f'trace{n}.{k}+{4 * i}', 'f') for n in numbers for k in ('start', 'end', 'extent') for i in range(3)] + [(f'trace{n}.flags', 'i') for n in numbers]


def fired(*names):
    return [(f'event.{n}', 'i') for n in names] + [(f'event.{n}.{a}', kind) for n in names for a, (_, kind) in ARGUMENTS.get(n, {}).items()]


WORLD = dict(stubs={0xC10F70: Stub('MultiLineCheck', 7, many), 0xC14910: Stub('SingleLineCheck', 7, one), 0x11731B0: Stub('free the chunks', 1, lambda m, this, args: 0)},
             globals={0x20186E0: 0x1000, 0x20186EC: 0x2000, 0x1FFBCA4: 0x3000, 0x1FFA334: 0x4000}, scratch={0x20186E0: 4, 0x1F75CE0: 0x4C})


def move(name, pc, end, ours, cls, inputs, outputs, title, events=(), world=False, code=(), stubs=None, objects=None, refs=None, globals=None, scratch=None,
         blocks=None, readable=(), args=('dt',), pawn='TdPlayerPawn', **k):
    """A function of a move, with its pawn. `events` are the script functions that it may call."""
    given = {EVENTS[e][0] + 4 * i: v for e in events for i, v in enumerate((EVENTS[e][0], 0))}
    calls = {0x11090D0: Stub('find a script function', 3, find), 0x114AB80: Stub('run a script function', 3, fire), 0xB8E5D0: Stub('run a script function', 3, fire)} if events else {}
    code = [*code, *[EVENTS[e][1:] for e in events if EVENTS[e][1] and EVENTS[e][1] != pc]]
    if world:
        given.update(WORLD['globals'])
        calls.update(WORLD['stubs'])
        scratch = {**WORLD['scratch'], **(scratch or {})}
        blocks, readable = {**(blocks or {}), 'record': 0x4C}, [*readable, 'record']
    given.update(globals or {})
    calls.update(stubs or {})
    CASES.append(Case(name, pc, end, ours, {'self': cls, 'pawn': pawn, **(objects or {})}, inputs, outputs, title=title, args=list(args), code=code,
                      stubs=calls, globals=given, scratch=scratch, blocks=blocks, readable=readable, refs={'self.PawnOwner': 'pawn', **(refs or {})}, same_estimate=True, **k))


DT = F('dt', 'f', .001, .1)
# The tick of the class above is answered on the side of the PC. In ours these switches make it do nothing.
QUIET = off('self.bUsePreciseLocation', 'self.bUsePreciseRotation', 'self.bReachedPreciseLocation', 'self.bReachedPreciseRotation')
QUIET_PHYSICS = QUIET + off('self.bCheckForSoftLanding', 'self.bCheckExitToFalling', 'self.bCheckExitToUncontrolledFalling')
ABOVE = {BASE: Stub('tick of the class above', 1, count('base')), PHYSICS_BASE: Stub('tick of the class above', 1, count('base'))}
ABOVE_NOTE = 'the tick of the class above is answered'
PRE = dict(host='pre_move', stubs=ABOVE, note=ABOVE_NOTE)

move('fall_tick', 0x12077B0, 0x12077F5, 'src/core/me_parkour.cpp:2168', 'TdMove_Falling',
     [DT, F('self.AirTime', 'f', 0, 5), F('self.StickyAimAfterAirTime', 'f', 0, 5), F('self.bStickyAim', 'b'), *QUIET_PHYSICS],
     [('self.AirTime', 'f'), ('self.bStickyAim', 'b')], 'UTdMove_Falling::TickMove', **PRE)
move('barge_tick', 0x12090D0, 0x1209109, 'src/core/me_parkour.cpp:2180', 'TdMove_Barge',
     [DT, F('pawn.MoveActionHint', 'y', 0, 6), F('self.bHasDealtDamage', 'b'), F('self.bBargeWithHands', 'b'), *QUIET_PHYSICS],
     fired('AbortBarge'), 'UTdMove_Barge::TickMove', events=['AbortBarge'], **PRE)
move('turn_in_air_tick', 0x120C120, 0x120C1A0, 'src/core/me_parkour.cpp:2186', 'TdMove_180TurnInAir',
     [DT, F('self.MoveActiveTime', 'f', 0, 1, edges=[.3]), F('pawn.VelocityMagnitude', 'f', 0, 1, edges=[.1]), F('pawn.MovementState', 'y', choices=[27]), *QUIET_PHYSICS],
     fired('SetMove'), 'UTdMove_180TurnInAir::TickMove', events=['SetMove'], **PRE)
move('cover_tick', 0x11FE0D0, 0x11FE15F, 'src/core/me_parkour.cpp:1927', 'TdMove_EnterCover',
     [DT, F('self.bPerformedPhysics', 'b'), F('self.bCheckFailCondition', 'b'), F('self.PreciseLocationSpeed', 'f', 0, 600), *axes('self.PreviousLocation', -30, 30),
      *axes('pawn.Location', -30, 30), *QUIET],
     [('self.bPerformedPhysics', 'b'), *[(f'self.PreviousLocation+{4 * k}', 'f') for k in range(3)], *fired('FailedToReachPreciseLocation')],
     'UTdMove_EnterCover::TickMove', events=['FailedToReachPreciseLocation'], **PRE)


# The height and the radius that the class of the pawn stands with, wherever he is. The scripts give them.
def standing(m, this, args):
    return m.objects['standing']


def on_stack(m, this, args):
    """A cast: it leaves its argument on the stack and gives it back."""
    from unicorn import x86_const as ux
    return struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4, 4))[0]


STANDING = [F('stand.CollisionHeight', 'f', choices=[bits(90.)]), F('stand.CollisionRadius', 'f', choices=[bits(30.)])]
UNCROUCH = dict(world=True, objects={'standing': 'TdPawn', 'stand': 'CylinderComponent'}, refs={'standing.CylinderComponent': 'stand'}, globals={0x205678C: 0x5000},
                stubs={0x10FC960: Stub('GetDefaultObject', 1, standing), 0x11C3390: Stub('cast', 0, on_stack)}, code=[BLOCKING_TRACE, LOCAL_TRACE])
PLACE = axes('pawn.Location', -5000, 5000)
AIR = [F('body.CollisionHeight', 'f', 20, 100, far=False), F('body.CollisionRadius', 'f', 10, 40, far=False)]
BODY = dict(objects={'body': 'CylinderComponent'}, refs={'pawn.CylinderComponent': 'body', 'pawn.CollisionComponent': 'body'})


def also(a, b):
    """Two sets of options in one."""
    out = dict(a)
    for k, v in b.items():
        out[k] = {**out[k], **v} if isinstance(out.get(k), dict) else list(dict.fromkeys([*out[k], *v])) if isinstance(out.get(k), list) else v
    return out


move('can_uncrouch', 0x11FA8D0, 0x11FA9CF, 'src/core/me_parkour.cpp:457', 'TdMove_Crouch', [*PLACE, F('pawn.bCollideWorld', 'b'), *STANDING, *hits(1)],
     [('ret', 'b'), ('pawn.bCollideWorld', 'b'), *asked(1)], 'UTdMove::TestCanUnCrouch', args=(), ret='b', host='can_uncrouch', **UNCROUCH)
move('crouch_tick', 0x11FE160, 0x11FE180, 'src/core/me_parkour.cpp:2158', 'TdMove_Crouch', [DT, F('pawn.bCanUnCrouch', 'b'), *PLACE, F('pawn.bCollideWorld', 'b'), *STANDING, *hits(1)],
     [('pawn.bCanUnCrouch', 'b'), ('pawn.bCollideWorld', 'b'), *asked(1)], 'UTdMove_Crouch::TickMove', host='pre_move', **also(UNCROUCH, dict(code=[CAN_UNCROUCH])))
move('too_steep', 0x11F30A0, 0x11F30D8, 'src/core/me_parkour.cpp:501', 'TdMove_Slide', axes('pawn.Floor', -1, 1, edges=[.72]), [('ret', 'b')],
     'UTdMove_Slide::FloorDeclineTooSteep', args=(), ret='b', host='native:FloorDeclineTooSteep')
move('hanging_free', 0x11F2E90, 0x11F2EA9, 'src/core/me_parkour.cpp:1005', 'TdMove_Grab', [F('self.GrabType', 'y', 0, 3), F('self.bSlopedLedge', 'b')], [('ret', 'b')],
     'UTdMove_Grab::IsHangingFree', args=(), ret='b', host='native:IsHangingFree')
TIMER = [F('self.Timer', 'f', -.1, 2), F('self.MoveActiveTime', 'f', 0, 60)]
TIMER_OUT = [('self.Timer', 'f'), ('self.MoveActiveTime', 'f'), ('event.OnMoveTimer', 'i')]
SPEED = axes('pawn.Velocity', -900, 900)
move('fall_after', 0x11F7750, 0x11F7968, 'src/core/me_parkour.cpp:2398', 'TdMove_Falling',
     [DT, *TIMER, F('self.bCloseToGround', 'b'), *off('pawn.bDeleteMe'), *axes('pawn.Velocity', -900, 900, edges=[10]), *PLACE, *AIR, *hits(1)],
     [*TIMER_OUT, ('self.bCloseToGround', 'b'), *fired('CloseToGround'), *asked(1)], 'UTdMove_Falling::vf_11C, after the physics', events=['OnMoveTimer', 'CloseToGround'],
     world=True, host='post_move', **BODY)
move('rump_after', 0x11FA1C0, 0x11FA36E, 'src/core/me_parkour.cpp:2424', 'TdMove_RumpSlide',
     [DT, *TIMER, F('pawn.bUncontrolledSlide', 'b'), F('self.TimeFalling', 'f', 0, .3, edges=[.1]), *off('pawn.bDeleteMe'), *PLACE, F('pawn.bCollideWorld', 'b'), F('pawn.MovementState', 'y', choices=[38]), *hits(1)],
     [*TIMER_OUT, ('self.TimeFalling', 'f'), ('pawn.bCollideWorld', 'b'), *fired('SetMove'), *asked(1)], 'UTdMove_RumpSlide::vf_11C, after the physics', events=['OnMoveTimer', 'SetMove'],
     world=True, host='post_move', code=[BLOCKING_TRACE, LOCAL_TRACE])
move('rump_tick', 0x1208D70, 0x12090C7, 'src/core/me_parkour.cpp:1889', 'TdMove_RumpSlide',
     [DT, F('pawn.bUncontrolledSlide', 'b', choices=[0, 1, 1, 1]), F('pawn.MoveActionHint', 'y', 0, 6), *SPEED, *axes('pawn.UncontrolledSlideNormal', -1, 1), F('self.SideControl', 'f', 0, 2000),
      F('self.MaxSlideSpeed', 'f', 0, 2000), F('self.bTouchedFallHeightVolume', 'b'), F('pawn.Location+8', 'f', -5000, 5000), F('pawn.EnterFallingHeight', 'f', -5000, 5000),
      F('pawn.Controller', 'r:controller'), F('controller.ActualAccelX', 'f', -1, 1), *QUIET_PHYSICS],
     [*[(f'pawn.Velocity+{4 * k}', 'f') for k in range(3)], ('pawn.EnterFallingHeight', 'f')], 'UTdMove_RumpSlide::TickMove', host='pre_move', objects={'controller': 'TdPlayerController'},
     stubs={**ABOVE, 0x410D50: Stub('cast', 0, on_stack)}, note=ABOVE_NOTE)

def parameter(m, this, args):
    m.log['event.SetScalarParameterValue'] = m.log.get('event.SetScalarParameterValue', 0) + 1
    m.log['event.SetScalarParameterValue.Value'] = args[2]


SINE = 0x2028088
SINES = {SINE: our_sines}
move('landing_after', 0x11F7970, 0x11F7A4D, 'src/core/me_parkour.cpp:2379', 'TdMove_Landing', [DT, *TIMER, F('self.SoftLandingMaterialInstance', 'r:material')],
     [*TIMER_OUT, ('event.SetScalarParameterValue', 'i'), ('event.SetScalarParameterValue.Value', 'f')], 'UTdMove_Landing::vf_11C, after the physics', events=['OnMoveTimer'], host='post_move',
     objects={'material': 'MaterialInstanceConstant'},
     stubs={0x1117920: Stub('make a name', 3, lambda m, this, args: m.uc.mem_write(this, bytes(8)) or this), 'MaterialInstanceConstant+0x16c': Stub('SetScalarParameterValue', 3, parameter)})
EDGE = [F('self.bPerformedDoubleJump', 'b', choices=[0, 0, 0, 1]), F('self.bFoundPossibleHandPlant', 'b', choices=[0, 1, 1, 1]), F('self.MinUpwardsVelocityToDoubleJump', 'f', -900, 900),
        *axes('self.PossibleEdgeDestination', -600, 600), F('self.GroundZLoc', 'f', -600, 600), F('self.WallClimbingGravity', 'f', 0, 1500)]
JUMPED = [('pawn.Velocity+8', 'f'), *[(f'pawn.Acceleration+{4 * k}', 'f') for k in range(3)], ('self.bPerformedDoubleJump', 'b'), *fired('PerformDoubleJump')]
LOW = [*axes('pawn.Location', -600, 600), *AIR]
move('double_jump', 0x11F5820, 0x11F5A01, 'src/core/me_parkour.cpp:514', 'TdMove_WallClimb', [*EDGE, *SPEED, *LOW], JUMPED, 'UTdMove_WallClimb::CheckDoubleJump', args=(),
     events=['PerformDoubleJump'], host='native_in_world:CheckDoubleJump', **BODY)

# The search for a ledge to put the hands on. The PC side runs the whole search.
FLAT = [(math.cos(a * math.pi / 8), math.sin(a * math.pi / 8)) for a in range(16)]
SEARCH = [*walls(), F('pawn.LedgeFindDepth', 'f', 0, 20, far=False), F('self.HandPlantExtentCheckWidth', 'f', 4, 30, far=False), F('self.HandPlantExtentCheckHeight', 'f', 4, 60, far=False),
          F('self.HandPlantCheckHeight', 'f', 40, 140, far=False), F('self.HandPlantCheckDistance', 'f', 20, 200, far=False), F('self.bCheckForEdgeInVelDir', 'b'), *SPEED,
          F('pawn.bFoundLedgeExcludesHandMoves', 'b'), F('pawn.bFoundLedgeExcludesFootMoves', 'b'),           F('pawn.bIllegalLedgeTimer', 'f', choices=[0, 0, bits(1.)]), *axes('pawn.IllegalLedgeNormal', -1, 1, far=False), F('pawn.bCollideWorld', 'b'), *angles('pawn.Rotation')]
FOUND = [('pawn.MovementActor', 'r'), ('pawn.MovementExclusionVolume', 'r'), ('pawn.bFoundLedgeExcludesHandMoves', 'b'), ('pawn.bFoundLedgeExcludesFootMoves', 'b'), ('pawn.bCollideWorld', 'b')]
PLANT = also(UNCROUCH, dict(tables=SINES, classes={'pawn': 0}, code=[(0x12053A0, 0x12062BF), (0x11F47A0, 0x11F4FF9), (0x11F4050, 0x11F4158), (0x1172060, 0x117208E), UNIT_AXES],
                            stubs={0x1205010: Stub('the volume that forbids a ledge', 3, lambda m, this, args: 0)}))
move('hand_plant', 0x12062C0, 0x12063E9, 'src/core/me_parkour.cpp:1186', 'TdMove_WallClimb',
     [*SEARCH, *STANDING, *axes('pawn.MoveLedgeLocation', -600, 600), *axes('pawn.MoveNormal', -1, 1, far=False), F('body.CollisionRadius', 'f', 10, 40, far=False)],
     [('ret', 'b'), ('pawn.MoveLedgeResult', 'i'), *[(f'self.PossibleEdgeDestination+{4 * k}', 'f') for k in range(3)], *FOUND], 'UTdMove_WallClimb::DetectPossibleHandPlant', args=(), ret='b',
     shape=scene, host='native_in_world:DetectPossibleHandPlant', **also(PLANT, BODY))


def moved(m, this, args):
    """UWorld::MoveActor, where nothing is in the way."""
    world, pawn, delta, rotation, flags, hit = this, *args
    at = m.objects['pawn'] + 0xE8
    m.uc.mem_write(at, struct.pack('<3f', *(real(a) + real(b) for a, b in zip(vector(m, at), vector(m, delta)))))
    m.uc.mem_write(at + 12, bytes(m.uc.mem_read(rotation, 12)))
    return 1


FREE = {0xC12050: Stub('MoveActor', 5, moved)}
FREE_NOTE = ABOVE_NOTE + '. The world lets the pawn move: UWorld::MoveActor is another function'
BOOST = [F('self.HeightBoostLeft', 'f', -20, 60), F('self.TotalHeightBoost', 'f', 0, 200), F('self.HeightBoostDuration', 'f', .05, 2, far=False)]
RISEN = [('self.HeightBoostLeft', 'f'), *[(f'pawn.Location+{4 * k}', 'f') for k in range(3)]]
SHAPE = [*AIR, *off('pawn.bCollideWorld', 'pawn.bCollideActors', 'pawn.bDeleteMe')]
move('coil_tick', 0x120BF70, 0x120C05A, 'src/core/movement.cpp:3384', 'TdMove_Coil', [DT, *BOOST, *PLACE, *SHAPE, *QUIET_PHYSICS], RISEN, 'UTdMove_Coil::TickMove',
     host='coil', stubs={**ABOVE, **FREE}, globals={0x1FFBCA4: 0x3000}, note=FREE_NOTE, **BODY)


def point(m, this, args):
    hit, at, extent, flags = args
    for name, p in (('at', at), ('extent', extent)):
        for k, v in enumerate(vector(m, p)):
            m.log[f'point.{name}+{4 * k}'] = v
    return m.log['values']['point.hit']  # EncroachingWorldGeometry: 1 when something is there


move('airbarge_tick', 0x1209110, 0x1209400, 'src/core/me_parkour.cpp:1852', 'TdMove_AirBarge',
     [DT, F('pawn.MoveActionHint', 'y', 0, 6), F('self.bHasDealtDamage', 'b'), F('self.bBargeWithHands', 'b'), *BOOST, *axes('self.PreCollisionVelocity', -600, 600, choices=[0, 0, bits(-250.), bits(400.)]),
      *SPEED, F('point.hit', 'b'), *PLACE, *SHAPE, *QUIET_PHYSICS],
     [*RISEN, *[(f'pawn.Velocity+{4 * k}', 'f') for k in range(3)], *[(f'self.PreCollisionVelocity+{4 * k}', 'f') for k in range(3)], *fired('AbortBarge'),
      *[(f'point.{n}+{4 * k}', 'f') for n in ('at', 'extent') for k in range(3)]],
     'UTdMove_AirBarge::TickMove', events=['AbortBarge'], host='pre_move', stubs={**ABOVE, **FREE, 0xC13B00: Stub('point check', 4, point), 0xB83130: Stub('is this the editor', 0, lambda m, this, args: 0)}, globals={0x1FFBCA4: 0x3000},
     code=[(0xF31E10, 0xF31E90)], note=FREE_NOTE, **BODY)

# The view over the shoulder, on a ledge and on a ladder.
VIEW = [F('check', 'b', choices=[0, 1, 1, 1]), F('self.AimMode', 'y', 0, 4), F('pawn.Controller', 'r:controller'), *angles('controller.Rotation'), *angles('pawn.Rotation')]
AIM = dict(args=['check'], ret='y', host='native:GetAimMode', objects={'controller': 'TdPlayerController'}, code=[(0xEEDC30, 0xEEDC93)])
move('grab_aim', 0x11F2DD0, 0x11F2E82, 'src/core/me_parkour.cpp:825', 'TdMove_Grab', [*VIEW, F('self.StartTurningAngle', 'f', 0, 33000, edges=[8192]), F('self.GrabType', 'y', 0, 3), F('self.bSlopedLedge', 'b')],
     [('ret', 'y')], 'UTdMove_Grab::vf_114, GetAimMode', **also(AIM, dict(code=[(0x11F2E90, 0x11F2EA9)])))
move('climb_aim', 0x11F30E0, 0x11F316D, 'src/core/me_parkour.cpp:825', 'TdMove_Climb', [*VIEW, F('self.StartTurningAngle', 'i', 0, 33000)], [('ret', 'y')], 'UTdMove_Climb::vf_114, GetAimMode', **AIM)
# The answer without a look at the view: the field of the class, and always both arms in a jump.
move('plain_aim', 0x11F2D70, 0x11F2D76, 'src/core/me_parkour.cpp:get_aim_mode', 'TdMove:TdMove_Walking', VIEW, [('ret', 'y')], 'UTdMove::vf_114, GetAimMode', **AIM)
move('jump_aim', 0x11F3640, 0x11F3645, 'src/core/me_parkour.cpp:get_aim_mode', 'TdMove_Jump', VIEW, [('ret', 'y')], 'UTdMove_Jump::vf_114, GetAimMode', **AIM)

# Down a ladder.
GRAVITY = [F('volume.GravityZ', 'f', -1200, -200), F('pawn.GravityModifier', 'f', 0, 2, edges=[1])]
PULL = dict(objects={'volume': 'GravityVolume'}, refs={'pawn.PhysicsVolume': 'volume'}, code=[(0x12B0E90, 0x12B0EA0)],
            stubs={0xEF90F0: Stub('AActor::GetGravityZ', 0, lambda m, this, args: real(m.log['values']['volume.GravityZ']), 'f')})
RUNGS = [F(f'ladder.PawnLadderLocations[{n}]+{4 * k}', 'f', -5000 if k < 2 else 40 * n - 20, 5000 if k < 2 else 40 * n + 20, far=False) for n in range(6) for k in range(3)]
move('climb_tick', 0x120ABE0, 0x120ACBA, 'src/core/me_ladder.cpp:123', 'TdMove_Climb',
     [DT, F('pawn.Role', 'y', choices=[3]), F('pawn.bClimbDownFast', 'b', choices=[0, 1, 1, 1]), F('pawn.MoveActionHint', 'y', choices=[4, 4, 4, 0, 3]), F('pawn.bMoveActionMax', 'b', choices=[0, 1, 1, 1]),
      F('self.bIsPlayingAnimation', 'b'), *SPEED, F('pawn.Location+0', 'f', -5000, 5000), F('pawn.Location+4', 'f', -5000, 5000), F('pawn.Location+8', 'f', 0, 220), *GRAVITY,
      *RUNGS, *axes('ladder.WallNormal', -1, 1, far=False), *axes('ladder.MoveDirection', -1, 1, far=False), F('ladder.LadderType', 'y', 0, 1), F('ladder.XYOffsetPipe', 'f', 0, 60), F('ladder.XYOffsetLadder', 'f', 0, 60),
      F('ladder.ZOffsetPipe', 'f', 0, 60), F('ladder.ZOffsetLadder', 'f', 0, 60), *QUIET_PHYSICS, *off('ladder.bDeleteMe', 'pawn.bCollideWorld')],
     [*[(f'pawn.Velocity+{4 * k}', 'f') for k in range(3)], *fired('StopClimbDownFast')], 'UTdMove_Climb::TickMove', events=['StopClimbDownFast'], host='climb_tick',
     **also(PULL, dict(objects={'ladder': 'TdLadderVolume'}, refs={'self.Ladder': 'ladder'}, arrays={'ladder.PawnLadderLocations': 6}, elements={'ladder.PawnLadderLocations': 'Core.Object.Vector'},
                       code=[(0x12A9FE0, 0x12AA073), (0x12AB3B0, 0x12AB49C)], stubs=ABOVE, note=ABOVE_NOTE)))


# What she lands on. The world answers one trace: a material (an instance or a plain one), a physical material, an actor and a mesh, or none of them.
def on_surface(m, this, args):
    """UWorld::MultiLineCheck with the things that the hit names."""
    at = many(m, this, args)
    if at:
        given = m.log['values']
        for what, to in (('actor', 4), ('material', 0x28), ('touch', 0x2C), ('mesh', 0x30)):
            which = given[f'surface.{what}']
            m.uc.mem_write(at + to, struct.pack('<I', m.objects[what if which == 1 else f'{what}{which}'] if which else 0))
    return at


def as_a(*labels):
    """A cast: only these objects are of the class."""
    def cast(m, this, args):
        at = on_stack(m, this, args)
        return at if at in [m.objects[k] for k in labels] else 0
    return cast


def held(*fields):
    """A virtual function that gives an object: the field of the case that holds it for each `this`."""
    def give(m, this, args):
        label = next(k for k, v in m.objects.items() if v == this)
        return m.objects[fields[0]] if m.log['values'][f'{label}.{fields[1]}'] else 0
    return give


def upward(values, r):
    """A floor under her looks up."""
    values['trace1.normal+8'] &= 0x7FFFFFFF


def falling(values, r):
    """The same at the end of a fall: the line meets the side of the floor that looks at it, so it goes down."""
    upward(values, r)
    get = lambda key: real(values[key])
    pull = get('volume.GravityZ') * get('pawn.GravityModifier')
    way = [2 * get(f'pawn.Velocity+{4 * k}') + 2 * (get(f'pawn.Acceleration+{4 * k}') if k < 2 else pull) for k in range(3)]
    if sum(a * get(f'trace1.normal+{4 * k}') for k, a in enumerate(way)) > 0:
        values['trace1.normal+0'] = values['trace1.normal+4'] = bits(0.)
        if way[2] > 0:
            values['trace1.hit'] = 0


SOFT = also(BODY, dict(objects={'material': 'MaterialInstanceConstant', 'material2': 'Material', 'touch': 'PhysicalMaterial', 'actor': 'StaticMeshActor', 'actor2': 'KActor', 'mesh': 'StaticMeshComponent', 'own': 'StaticMeshComponent',
                     'kind': 'TdPhysicalMaterialProperty', 'first': 'MaterialInstanceConstant', 'second': 'MaterialInstanceConstant'},
            refs={'actor.StaticMeshComponent': 'own'}, arrays={'own.Materials': 1, 'mesh.Materials': 1}, code=[LOCAL_TRACE, (0xB93830, 0xB93870)],
            stubs={0xC10F70: Stub('MultiLineCheck', 7, on_surface), 0xB92990: Stub('cast', 0, on_stack), 0x11F9620: Stub('cast', 0, as_a('kind')), 0x525700: Stub('cast', 0, as_a('material', 'first', 'second')), 0x42DAE0: Stub('cast', 0, as_a('actor')),
                   0x5682F0: Stub('cast', 0, as_a('mesh', 'own')), 0x51E2C0: Stub('cast', 0, as_a('material', 'first', 'second')), 'MaterialInstanceConstant+0x134': Stub('GetMaterial', 1, lambda m, this, args: m.objects['material2']), 'Material+0x134': Stub('GetMaterial', 1, lambda m, this, args: this),
                   'Material+0x140': Stub('GetPhysicalMaterial', 0, held('touch', 'PhysMaterial')),
                   'StaticMeshComponent+0x210': Stub('GetMaterial', 1, lambda m, this, args: m.objects['first' if this == m.objects['own'] else 'second'] if m.log['values']['own.Materials[0]' if this == m.objects['own'] else 'mesh.Materials[0]'] else 0)}))
UNDER = [F('surface.material', 'i', choices=[0, 1, 1, 2]), F('surface.touch', 'i', choices=[0, 1]), F('surface.actor', 'i', choices=[0, 1, 1, 2]), F('surface.mesh', 'i', choices=[0, 1, 1]), F('material.PhysMaterial', 'r:touch'), F('material2.PhysMaterial', 'r:touch'), F('touch.PhysicalMaterialProperty', 'r:kind', choices=[0, 1, 1, 1]), F('kind.bEnableSoftLanding', 'b', choices=[0, 1, 1]),
          F('own.Materials[0]', 'r:first'), F('mesh.Materials[0]', 'r:second'), F('material.Parent', 'r:material2', choices=[1]), *off('material.ReentrantFlag')]
move('soft_landing', 0x11F9FC0, 0x11FA1B2, 'src/core/me_parkour.cpp:650', 'TdMove_Landing',
     [*PLACE, F('pawn.bCollideWorld', 'b'), *AIR, *hits(1), *UNDER, F('self.bLastLandingWasOnSoftObject', 'b')],
     [('ret', 'b'), ('self.bLastLandingWasOnSoftObject', 'b'), ('self.SoftLandingMaterialInstance', 'r'), ('pawn.bCollideWorld', 'b'), *asked(1)], 'UTdMove_Landing::IsLandingOnSoftObject', args=(), ret='b', shape=upward, host='soft_landing', world=True,
     **SOFT)

# From a grip to a ladder or a pipe: up to three of them on the way.
def pipes(m, this, args):
    """UWorld::MultiLineCheck: the pipes on the way, in the order that the C library's qsort gives the hits (0x10F2DA0), nearest first."""
    _, end, start, extent, flags, source, light = args
    m.log['traces'] = 1
    for name, at in (('end', end), ('start', start), ('extent', extent)):
        for k, v in enumerate(vector(m, at)):
            m.log[f'trace1.{name}+{4 * k}'] = v
    if flags != 8:
        raise BenchFailure(f'asks for {flags:x}')
    given, at = m.log['values'], m.spans_by_label['records']
    found = [(real(given[f'answer{n}.time']), n) for n in range(3) if given[f'answer{n}.hit']]
    for last in range(len(found) - 1, 0, -1):  # below nine records qsort moves the first of the largest to the end
        top = max(range(last + 1), key=lambda k: (found[k][0], -k))
        found[top], found[last] = found[last], found[top]
    for k, (time, n) in enumerate(found):
        m.uc.mem_write(at + 0x4C * k, struct.pack('<19I', at + 0x4C * (k + 1) if k + 1 < len(found) else 0, m.objects[f'pipe{n}'], *[0] * 6, bits(time), *[0] * 10))
    return at if found else 0


THREE = range(3)
PIPE = [f for n in THREE for f in (*axes(f'pipe{n}.Center', -5000, 5000), *axes(f'pipe{n}.WallNormal', -1, 1, far=False), *axes(f'pipe{n}.MoveDirection', -1, 1, far=False), F(f'pipe{n}.LadderType', 'y', 0, 1),
        *[F(f'pipe{n}.{k}', 'f', 0, 60) for k in ('XYOffsetPipe', 'XYOffsetLadder', 'ZOffsetPipe', 'ZOffsetLadder')], F(f'answer{n}.hit', 'b', choices=[0, 1, 1, 1]), F(f'answer{n}.time', 'f', choices=[bits(v / 8) for v in range(9)]),
        *[F(f'pipe{n}.PawnLadderLocations[{i}]+{4 * k}', 'f', -5000 if k < 2 else 40 * i - 20, 5000 if k < 2 else 40 * i + 20, far=False) for i in range(6) for k in THREE])]
move('transfer_to_pipe', 0x1208520, 0x1208A07, 'src/core/me_ladder.cpp:161', 'TdMove_GrabTransfer',
     [F('self.TransferHint', 'y', choices=[0, 1, 2]), F('pawn.MovementState', 'y', choices=[21, 21, 3]), F('climb.Ladder', 'r:pipe1'), *angles('pawn.Rotation'), *angles('controller.Rotation'), F('pawn.Location+0', 'f', -5000, 5000),
      F('pawn.Location+4', 'f', -5000, 5000), F('pawn.Location+8', 'f', -20, 260), *AIR, *STANDING, *[F(f'self.{k}', 'f', lo, hi) for k, lo, hi in (('HandPlantExtentCheckHeight', 1, 30), ('HandPlantExtentCheckWidth', 1, 30),
      ('HandPlantCheckHeight', 0, 200), ('Allowed2DTransferDistance', 50, 400))], *PIPE, *[F(f'pipe{n}.bCollideActors', 'b', choices=[1]) for n in THREE], *off(*[f'pipe{n}.bDeleteMe' for n in THREE])],
     [('ret', 'b'), ('self.TransferLadder', 'r'), *[(f'out{n}+{4 * k}', 'f') for n in THREE for k in THREE], *[(f'trace1.{n}+{4 * k}', 'f') for n in ('start', 'end', 'extent') for k in THREE]], 'UTdMove_GrabTransfer: the ladder on the way',
     args=['&out0', '&out1', '&out2'], ret='b', classes={'pawn': 0}, host='transfer_to_ladder', world=True, blocks={'out0': 12, 'out1': 12, 'out2': 12, 'records': 3 * 0x4C}, readable=['records'],
     **also(dict(objects={'standing': 'TdPawn', 'stand': 'CylinderComponent', **BODY['objects']}, refs={**UNCROUCH['refs'], **BODY['refs']}, globals=UNCROUCH['globals'], stubs=UNCROUCH['stubs']), dict(objects={'controller': 'TdPlayerController', 'climb': 'TdMove_Climb', **{f'pipe{n}': 'TdLadderVolume' for n in THREE}}, refs={'pawn.Controller': 'controller', 'pawn.Moves[21]': 'climb'},
                                arrays={'pawn.Moves': 22, **{f'pipe{n}.PawnLadderLocations': 6 for n in THREE}}, elements={f'pipe{n}.PawnLadderLocations': 'Core.Object.Vector' for n in THREE}, tables=SINES,
                                code=[(0x1172060, 0x117208E), UNIT_AXES, (0xB93830, 0xB93870), (0x11F85A0, 0x11F8638), (0x12AA0E0, 0x12AA10F), (0x12A9FE0, 0x12AA073), (0x12AB3B0, 0x12AB49C)],
                                stubs={0xC10F70: Stub('MultiLineCheck', 7, pipes), 0xB92990: Stub('cast', 0, on_stack), 0x1206AF0: Stub('cast', 0, on_stack), 0x11F9680: Stub('cast', 0, on_stack)})))
# A flight: every tick of a zipline, of a fast slide on a ladder and of a move to a precise place.
FLIGHT = [DT, *PLACE, *SPEED, *axes('pawn.Acceleration', -2500, 2500), F('pawn.AirSpeed', 'f', 100, 2500), F('pawn.AccelRate', 'f', 500, 7000), F('volume.FluidFriction', 'f', 0, 2, edges=[bits(.3)]), *axes('volume.ZoneVelocity', -100, 100, choices=[0, 0, 0, bits(50.)]),
          F('self.SpeedModifier', 'f', .2, 1.5), F('pawn.MovementState', 'y', choices=[2]), F('pawn.bJustTeleported', 'b'), *off('pawn.Controller', 'pawn.Mesh', kind='r:self'), F('pawn.Physics', 'y', choices=[4]), F('pawn.TaserDamageLevel', 'f', 0, 120, edges=[0]), *axes('pawn.Floor', -1, 1), *AIR, *off('pawn.bCollideWorld', 'pawn.bCollideActors', 'pawn.bDeleteMe'),
          *off('pawn.bForceMaxAccelOneFrame', 'pawn.bForceMaxAccel', 'pawn.bForceRMVelocity')]
FLOWN = [(f'{n}+{4 * k}', 'f') for n in ('pawn.Location', 'pawn.Velocity', 'pawn.Floor', 'pawn.Acceleration', 'pawn.RMVelocity') for k in range(3)] + [('pawn.bJustTeleported', 'b'), ('pawn.bForceMaxAccelOneFrame', 'b')]
for name, cls, ours, precise in (('climb_flight', 'TdMove_Climb', 'src/core/movement.cpp:2918', 0), ('zipline_flight', 'TdMove_ZipLine', 'src/core/movement.cpp:2918', 0), ('precise_flight', 'TdMove_IntoGrab', 'src/core/movement.cpp:2918', 1)):
    move(name, 0xF00C30, 0xF0150C, ours, cls, [*FLIGHT, F('self.bUsePreciseLocation', 'b', choices=[precise])], FLOWN, f'APawn::physFlying, {cls}', args=('dt', 0), this='pawn', host=name, globals={0x1FFBCA4: 0x3000},
         **also(BODY, dict(objects={'volume': 'PhysicsVolume'}, refs={'pawn.PhysicsVolume': 'volume', 'pawn.Moves[2]': 'self'}, arrays={'pawn.Moves': 3}, stubs=FREE, note='the way is free',
                                       code=[(0x12B3050, 0x12B3E4C), (0x12B4870, 0x12B48B4), (0x11FAAD0, 0x11FAAD4)])))

# The same flight with everything that comes before her own speed: the speed that a script forces, a clip that carries her, the scale of
# the move. The goal of the move has set a speed before, which a clip then replaces.
CLIP = [F('dt', 'f', .001, .1, far=False), *[f for f in FLIGHT if f.key not in ('dt', 'pawn.Mesh', 'pawn.bForceRMVelocity', 'pawn.bForceMaxAccel', 'pawn.bForceMaxAccelOneFrame')]]
move('clip_flight', 0xF00C30, 0xF0150C, 'src/core/movement.cpp:3040', 'TdMove_IntoGrab',
     [*CLIP, F('self.bUsePreciseLocation', 'b'), F('mesh.RootMotionMode', 'y', choices=[0, 1, 2, 3, 3, 3]), F('mesh.PreviousRMM', 'y', choices=[0, 1, 2, 3, 3]), *[F(f'mesh.RootMotionDelta+{16 + 4 * k}', 'f', -20, 20) for k in range(3)], *axes('self.RootMotionScale', -2, 2, choices=[bits(1.), bits(1.), 0]),
      F('pawn.bForceRMVelocity', 'b', choices=[0, 0, 0, 1]), *axes('pawn.RMVelocity', -900, 900), F('pawn.bForceMaxAccel', 'b', choices=[0, 0, 0, 1]), F('pawn.bForceMaxAccelOneFrame', 'b', choices=[0, 0, 0, 1]), F('pawn.bForceRegularVelocity', 'b', choices=[0, 0, 0, 1]), F('pawn.DesiredSpeed', 'f', .2, 1.5), F('pawn.CrouchedPct', 'f', .2, 1), F('pawn.WalkingPct', 'f', .2, 1), F('pawn.bIsCrouched', 'b', choices=[0, 0, 1]), F('pawn.bIsWalking', 'b', choices=[0, 0, 1]), *angles('pawn.Rotation')],
     [*FLOWN, *[(f'pawn.AngularVelocity+{4 * k}', 'f') for k in range(3)], *[(f'mesh.RootMotionDelta+{16 + 4 * k}', 'f') for k in range(3)]], 'APawn::physFlying, with a clip', args=('dt', 0), this='pawn', host='climb_flight', globals={0x1FFBCA4: 0x3000},
     **also(BODY, dict(objects={'volume': 'PhysicsVolume', 'mesh': 'TdSkeletalMeshComponent'}, refs={'pawn.PhysicsVolume': 'volume', 'pawn.Moves[2]': 'self', 'pawn.Mesh': 'mesh'}, arrays={'pawn.Moves': 3}, stubs={**FREE, 0xF2DFE0: Stub('IsHumanControlled', 0, lambda m, this, args: 0)}, note='the way is free', tables=SINES,
                       code=[(0x12B3050, 0x12B3E4C), (0x12B4870, 0x12B48B4), (0x11FAAD0, 0x11FAAD4), (0xEFC460, 0xEFD7C0), (0xEF9190, 0xEF9201), (0x545E00, 0x545E37), (0x1172060, 0x1172120), (0x4A0D70, 0x4A0F10)])))

SLIDE = [DT, F('pawn.Controller', 'r:controller'), F('pawn.Health', 'i', -20, 100), F('pawn.MoveActionHint', 'y', 0, 6), F('self.SlideAbortSpeed', 'f', 0, 400), *SPEED, *angles('controller.Rotation'),
         *angles('pawn.Rotation'), *axes('pawn.Floor', -1, 1), F('pawn.bCanUnCrouch', 'b'), F('pawn.bCollideWorld', 'b'), *PLACE, *STANDING, *hits(1), *QUIET]
move('slide_tick', 0x11FDDE0, 0x11FDFCE, 'src/core/me_parkour.cpp:1954', 'TdMove_Slide',
     [*SLIDE, F('pawn.SwingControl1p', 'r:first'), *angles('first.BoneRotation'), *angles('third.BoneRotation')],
     [*[(f'pawn.Velocity+{4 * k}', 'f') for k in range(3)], *[(f'pawn.Rotation+{4 * k}', 'i') for k in range(3)], ('self.SlideAngleTarget', 'i'), ('first.BoneRotation+8', 'i'), ('third.BoneRotation+8', 'i'),
      ('pawn.bCanUnCrouch', 'b'), ('pawn.bCollideWorld', 'b'), *fired('AbortMove'), *asked(1)], 'UTdMove_Slide::TickMove', events=['AbortMove'], host='pre_move',
     **also(UNCROUCH, dict(objects={'controller': 'TdPlayerController', 'first': 'SkelControlSingleBone', 'third': 'SkelControlSingleBone'}, refs={'pawn.SwingControl3p': 'third'}, tables=SINES,
                           code=[CAN_UNCROUCH, (0x11F8640, 0x11F86A1), ROTATION, (0x1172060, 0x117208E), UNIT_AXES], stubs=ABOVE, note=ABOVE_NOTE)))

# The tick of a wall climb and of a wall run.
WALL = [('self.FrictionModifier', 'f'), *[(f'pawn.Velocity+{4 * k}', 'f') for k in range(3)], *[(f'pawn.Acceleration+{4 * k}', 'f') for k in range(3)]]
FLOOR = axes('pawn.Floor', -1, 1, choices=[0, bits(1.), bits(-1.), bits(.6), bits(.8), bits(-.6), bits(-.8)])
move('wall_climb_tick', 0x12071F0, 0x12073B8, 'src/core/me_parkour.cpp:2091', 'TdMove_WallClimb',
     [DT, *SEARCH, *STANDING, *axes('pawn.MoveLedgeLocation', -600, 600), *axes('pawn.MoveNormal', -1, 1, far=False), F('pawn.Physics', 'y', choices=[12, 12, 12, 2, 1]), *LOW,
      *[f for f in EDGE if not f.key.startswith('self.PossibleEdge')], *axes('self.PossibleEdgeDestination', -600, 600), F('self.bHasReachedWall', 'b'), F('self.WallClimbingVerticalFriction', 'f', 0, 3), *FLOOR,
      *QUIET_PHYSICS],
     [*WALL, ('pawn.MoveLedgeResult', 'i'), *[(f'self.PossibleEdgeDestination+{4 * k}', 'f') for k in range(3)], ('self.bPerformedDoubleJump', 'b'), *FOUND,
      *fired('SetMove', 'FoundPossibleHandPlant', 'PerformDoubleJump')], 'UTdMove_WallClimb::TickMove', events=['SetMove', 'FoundPossibleHandPlant', 'PerformDoubleJump'], shape=scene, host='pre_move',
     **also(also(PLANT, BODY), dict(code=[(0x12062C0, 0x12063E9), (0x11F5820, 0x11F5A01)], stubs=ABOVE, note=ABOVE_NOTE)))


def physics(m, this, args):
    m.uc.mem_write(this + 0x68, bytes([args[0]]))


move('wall_run_tick', 0x12073C0, 0x12077A2, 'src/core/me_parkour.cpp:2091', 'TdMove_WallRun',
     [DT, F('pawn.Physics', 'y', choices=[12, 12, 12, 2, 1]), F('pawn.VelocityMagnitude', 'f', 0, 900, edges=[.1]), F('pawn.MovementState', 'y', choices=[4, 5, 4, 5, 1]), F('self.bChangedConstraints', 'b'),
      F('self.MoveActiveTime', 'f', 0, 1, edges=[.3]), *axes('self.WallNormal', -1, 1), F('self.bHasReachedWall', 'b'), F('self.bStartMovingIntoWall', 'b'), *SPEED, *FLOOR,
      F('self.WallRunningVelocityStopLimit', 'f', -900, 0), F('self.WallRunningHorisontalFriction', 'f', 0, 3), F('self.WallRunningHorisontalAcceleration', 'f', 0, 1500),
      F('self.WallRunningHorisontalDeceleration', 'f', 0, 1500), F('self.MaxContraintWorld', 'i', -70000, 70000), F('self.MinContraintWorld', 'i', -70000, 70000), *off('pawn.bDeleteMe'), *QUIET_PHYSICS],
     [*WALL, ('pawn.Physics', 'y'), ('self.MaxContraintWorld', 'i'), ('self.MinContraintWorld', 'i'), ('self.bChangedConstraints', 'b'), *fired('SetMove', 'FallingOffWall')],
     'UTdMove_WallRun::TickMove', events=['SetMove', 'FallingOffWall'], host='pre_move', code=[ROTATION], stubs={**ABOVE, 'TdPlayerPawn+0x1e0': Stub('setPhysics', 5, physics)}, note=ABOVE_NOTE)

# May she take the wall, may she take the ledge.
move('can_wall_climb', 0x11F5000, 0x11F5820, 'src/core/me_parkour.cpp:1438', 'TdMove_WallClimb',
     [F('pawn.Controller', 'r:controller', choices=[0, 1, 1, 1, 1, 1, 1, 1]), F('pawn.MoveActionHint', 'y', choices=[3, 3, 3, 3, 3, 3, 0, 4]), *axes('pawn.Location', -100, 100), *axes('pawn.MoveLedgeLocation', -100, 100),
      F('self.WallClimbingMaxDistance2D', 'f', 50, 400), F('pawn.MoveLedgeResult', 'i', choices=[2, 2, 1, 0]), F('self.MinWallHeight', 'f', -100, 150), *AIR, *angles('pawn.Rotation'),
      *axes('pawn.MoveNormal', -1, 1), F('pawn.bCollideWorld', 'b'), F('trace1.hit', 'b', choices=[0, 1, 1, 1, 1]), *SPEED, F('self.WallClimbingVelocityStartLimit', 'f', 0, 700), *angles('controller.Rotation'),
      F('self.WallClimbingVerticalStartAngle', 'f', 20, 100)],
     [('ret', 'b'), ('pawn.bCollideWorld', 'b'), *asked(1)], 'UTdMove_WallClimb::vf_128', args=(), ret='b', shape=scene, host='can_wall_climb', world=True,
     **also(BODY, dict(objects={'controller': 'TdPlayerController'}, tables=SINES, code=[LOCAL_TRACE, (0x1172060, 0x117208E), UNIT_AXES, (0x409430, 0x409456), (0x48DAB0, 0x48DB0D)])))
REACH = [F('pawn.EvadeTimer', 'f', choices=[0, 0, 0, 0, 0, 0, bits(1.), bits(-1.)]), *axes('pawn.MoveLedgeLocation', -100, 100), *axes('self.GrabDesiredLedgeOffset', -20, 100), F('self.IntoGrabMaxDistance', 'f', 50, 600),
         F('pawn.MovementState', 'y', choices=[6, 6, 2]), F('self.GrabMinGrabableZNormal', 'f', 0, 1), *axes('pawn.MoveLedgeNormal', -1, 1, choices=[bits(.1), bits(.95), bits(1.)]), F('self.IntoGrabMaxAngle', 'f', 60, 180),
         F('self.IntoGrabMinInitialAlignSpeed', 'f', -900, 300)]
NO_VOLUME = {0x11F9BA0: Stub('the volume at a point', 0, lambda m, this, args: 0), 0x11A75B0: Stub('the class APhysicsVolume', 0, lambda m, this, args: 0)}
AHEAD = dict(code=[(0x1172060, 0x117208E), UNIT_AXES], tables=SINES, stubs=NO_VOLUME)
move('can_reach_grab', 0x11F9C30, 0x11F9FBA, 'src/core/me_parkour.cpp:1469', 'TdMove_IntoGrab',
     [*REACH, *axes('pawn.Location', -100, 100), *AIR, *SPEED, *axes('pawn.MoveNormal', -1, 1), *angles('pawn.Rotation')], [('ret', 'b')], 'UTdMove_IntoGrab::vf_128', args=(), ret='b', shape=scene, host='can_reach_grab',
     note='no volume at the ledge', **also(BODY, AHEAD))
move('adjust_grab', 0x12063F0, 0x120676A, 'src/core/me_parkour.cpp:1501', 'TdMove_IntoGrab',
     [*SEARCH, *STANDING, *REACH, *axes('pawn.Location', -100, 100), *AIR, *axes('pawn.MoveNormal', -1, 1), F('pawn.OldMovementState', 'y', choices=[2, 2, 2, 31]), *axes('pawn.MoveLocation', -100, 100),
      F('self.MinGrabLedgeAdjustDistance', 'f', 0, 50), *axes('self.PreciseLocation', -100, 100)],
     [('pawn.MoveLedgeResult', 'i'), *[(f'{n}+{4 * k}', 'f') for n in ('pawn.MoveLedgeLocation', 'pawn.MoveLedgeNormal', 'pawn.MoveNormal', 'pawn.MoveLocation', 'self.PreciseLocation') for k in range(3)], *FOUND],
     'UTdMove_IntoGrab::vf_124', args=(), shape=scene, host='adjust_grab', note='no volume at the ledge', **also(also(PLANT, BODY), also(AHEAD, dict(code=[(0x11F9C30, 0x11F9FBA), (0x11F3C40, 0x11F3F35)]))))

# What a move in the air starts by itself: a run on the wall, a climb, a vault, a grip. The search for the ledge and the questions of the climb and of the grip run too.
def may_start(m, this, args):
    label = next(k for k, v in m.objects.items() if v == this)
    for key in (f'event.asks.{label}', 'event.OnCanDoMove'):
        m.log[key] = m.log.get(key, 0) + 1
    return m.log['values'][f'can.{label}']


def ahead(values, r):
    """The same tidy place. The grip and the climb get what a player gives them."""
    if r.random() < .03:
        for k in range(r.choice([1, 2, 3, 3])):
            values[f'pawn.Velocity+{4 * k}'] = bits(r.choice([0., -5e-5]))
    elif r.random() < .5:
        return
    else:
        scene(values, r)
    if values['oracle.odd'] == 0:
        values['grab.GrabDesiredLedgeOffset+8'] = bits(r.uniform(40, 100))
        values['pawn.MovementState'], values['pawn.MoveActionHint'] = 6, 3
        values['self.MoveActiveTime'], values['self.bDelayTimeCheckAutoMoves'] = bits(1.), bits(.1)


STARTS = {40: 'run', 6: 'climb', 81: 'board', 9: 'vault', 14: 'grab'}
move('auto_moves', 0x1206F60, 0x12071E2, 'src/core/me_parkour.cpp:1527', 'TdPhysicsMove:TdMove_Jump',
     [*SEARCH, *STANDING, *[F(REACH[0].key, 'f', choices=[0, 0, 0, bits(1.)])], *axes('grab.GrabDesiredLedgeOffset', -20, 100), F('grab.IntoGrabMaxDistance', 'f', 50, 600), F('pawn.MovementState', 'y', choices=[6, 6, 2]),
      F('grab.GrabMinGrabableZNormal', 'f', 0, 1), F('grab.IntoGrabMaxAngle', 'f', 60, 180), F('grab.IntoGrabMinInitialAlignSpeed', 'f', -900, 100), *axes('pawn.MoveLedgeNormal', -1, 1), *axes('pawn.MoveLedgeLocation', -100, 100),
      *axes('pawn.Location', -100, 100), *AIR, *axes('pawn.MoveNormal', -1, 1), F('pawn.MoveActionHint', 'y', choices=[3, 3, 3, 0]), F('climb.WallClimbingMaxDistance2D', 'f', 50, 400), F('climb.MinWallHeight', 'f', -100, 150),
      F('climb.WallClimbingVelocityStartLimit', 'f', 0, 400), F('climb.WallClimbingVerticalStartAngle', 'f', 20, 100), F('pawn.Controller', 'r:controller', choices=[0, 1, 1, 1, 1, 1, 1, 1]), *angles('controller.Rotation'),
      F('pawn.MyWeapon', 'r:weapon', choices=[0, 1, 1, 1]), F('weapon.WeaponType', 'y', choices=[0, 0, 0, 0, 0, 2, 1]), F('self.bCheckForWallClimb', 'b'), F('self.bCheckForVaultOver', 'b'), F('self.bCheckForGrab', 'b', choices=[0, 1, 1]), F('self.MoveActiveTime', 'f', 0, 1),
      F('self.bDelayTimeCheckAutoMoves', 'f', 0, .5), F('run.NextMove', 'y', choices=[4, 5]), *[F(f'can.{k}', 'i', choices=[0, 0, 1]) for k in ('run', 'board', 'vault')], F('pawn.MoveLedgeResult', 'i', 0, 2),
      F('pawn.bFoundLedge', 'b')],
     [('pawn.MoveLedgeResult', 'i'), *[(f'{n}+{4 * k}', 'f') for n in ('pawn.MoveLedgeLocation', 'pawn.MoveLedgeNormal', 'pawn.MoveNormal') for k in range(3)], *FOUND, ('pawn.bFoundLedge', 'b'),
      *[(f'event.asks.{k}', 'i') for k in ('run', 'board', 'vault')], ('event.OnCanDoMove', 'i'), *fired('SetMove', 'FoundReachableHandPlant')],
     'UTdPhysicsMove::vf_124', events=['SetMove', 'FoundReachableHandPlant'], args=(), shape=ahead, host='auto_moves', arrays={'pawn.Moves': 82}, note='no volume at the ledge. Whether a move may start is answered',
     **also(also(PLANT, BODY), also(AHEAD, dict(
         objects={'controller': 'TdPlayerController', 'weapon': 'TdWeapon', 'run': 'TdMove_WallRun', 'climb': 'TdMove_WallClimb', 'board': 'TdMove', 'vault': 'TdMove', 'grab': 'TdMove_IntoGrab'},
         refs={**{f'pawn.Moves[{n}]': k for n, k in STARTS.items()}, **{f'{k}.PawnOwner': 'pawn' for k in STARTS.values()}},
         code=[(0x12B0900, 0x12B0914), (0x11F5000, 0x11F5820), (0x11F9C30, 0x11F9FBA), LOCAL_TRACE, (0x409430, 0x409456), (0x48DAB0, 0x48DB0D)],
         stubs={0x11F1F60: Stub('OnCanDoMove', 0, may_start), 0x1206A30: Stub('is a TdMove_WallRun', 0, on_stack)}))))

def turned(values, by):
    """She runs along the wall, `by` away from facing it."""
    if values['oracle.odd']:
        return
    values['pawn.Rotation+4'] = values['pawn.Rotation+4'] + int(by * 32768 / math.pi) & 0xFFFF
    yaw = values['pawn.Rotation+4'] * math.pi / 32768
    for k, v in enumerate((math.cos(yaw), math.sin(yaw))):
        values[f'pawn.Velocity+{4 * k}'] = bits(v * 600.)


def side_on(values, r):
    scene(values, r)
    if not values['oracle.odd']:
        values['pawn.Rotation+0'] = 0
        turned(values, (-1 if values['side'] == 4 else 1) * r.uniform(1.0, 1.7))


def slanted(values, r):
    scene(values, r)
    if not values['oracle.odd']:
        values['pawn.Rotation+0'] = 0
        turned(values, r.choice([1, -1]) * r.uniform(.3, 1.3))


# The walls of a wall run. The world answers by the content of the question.
INFO = [(f'info+{4 * k}', 'f') for k in range(9)] + [('info+36', 'i'), ('info+40', 'i'), ('ret', 'i'), ('pawn.bCollideWorld', 'b')]
RUN = [F('info+36', 'i', choices=[0]), F('info+40', 'i', choices=[0]), *walls((5, 7, 8)), *PLACE, *SPEED, *angles('pawn.Rotation'), F('pawn.MaxStepHeight', 'f', 10, 60, far=False), F('self.WallRunningMinWallHeight', 'f', 40, 200, far=False),
       F('pawn.bIllegalLedgeTimer', 'f', choices=[0, 0, 0, bits(1.)]), *axes('pawn.IllegalLedgeNormal', -1, 1, far=False), F('pawn.bCollideWorld', 'b'), F('body.CollisionHeight', 'f', 40, 100, far=False)]
SEEK = dict(world=True, tables=SINES, blocks={'info': 44}, readable=['info'], code=[LOCAL_TRACE, (0x11F4050, 0x11F4158), (0x1172060, 0x117208E), UNIT_AXES, (0x409430, 0x409456), (0x4250E0, 0x42519E), (0xB93830, 0xB93870)],
            stubs={0xB92990: Stub('cast', 0, on_stack)}, **BODY)
move('wall_side', 0x11F5A10, 0x11F67A2, 'src/core/me_parkour.cpp:1076', 'TdMove_WallRun',
     [*RUN, F('side', 'y', choices=[4, 5]), F('self.WallRunningStrafeCheckDistance', 'f', 30, 200, far=False), F('self.WallRunningStrafeStartAngle', 'f', 20, 100), F('body.CollisionRadius', 'f', 10, 40, far=False),
      F('self.WallRunningHorisontalAlignSpeed', 'f', 0, 400), F('self.WallRunningVelocityStartLimit', 'f', 0, 600)],
     INFO, 'UTdMove_WallRun::vf_130, FindWallSide', args=['side', '&info'], ret='b', shape=side_on, host='wall_side', **SEEK)
move('wall_forward', 0x11F67B0, 0x11F7750, 'src/core/me_parkour.cpp:1076', 'TdMove_WallRun',
     [*RUN, F('self.WallRunningForwardCheckDistance', 'f', 30, 200, far=False), F('pawn.SpeedMaxBaseVelocity', 'f', 300, 500, far=False), F('self.ContextMoveDistanceMultiplier', 'f', 1, 3),
      F('pawn.GroundSpeed', 'f', 600, 800, far=False), F('self.WallRunningForwardMinStartAngle', 'f', 0, 40), F('self.WallRunningForwardMaxStartAngle', 'f', 40, 100),
      F('self.WallRunningMoveToIntoPositionDegreeThreshold', 'f', 0, 100), F('body.CollisionRadius', 'f', choices=[bits(30.)])],
     [*INFO[:-2], ('ret', 'y'), INFO[-1]], 'UTdMove_WallRun::FindWallForward', args=['&info'], ret='y', shape=slanted, host='wall_forward', scratch={0x2056160: 16}, globals={0x205616C: 0}, **SEEK)

# Along a ledge.
LEGS = [F('self.HangFreeZDistanceCheck', 'f', 0, 120, far=False), F('self.DistanceToWallFromFeet', 'f', 0, 100)]
FEET = dict(code=[(0x1172060, 0x117208E), UNIT_AXES, LOCAL_TRACE, (0x409430, 0x409456)], tables=SINES)
move('leg_placement', 0x11F7F40, 0x11F8598, 'src/core/me_parkour.cpp:976', 'TdMove_Grab',
     [*LEGS, *walls(), F('self.HandPlantExtentCheckWidth', 'f', 4, 30, far=False), *PLACE, *angles('pawn.Rotation'), *axes('pawn.MoveNormal', -1, 1), F('pawn.bCollideWorld', 'b'), *AIR],
     [('ret', 'y'), ('self.DistanceToWallFromFeet', 'f'), ('pawn.bCollideWorld', 'b')], 'UTdMove_Grab::CheckWallLegPlacement', args=(), ret='y', shape=scene, host='leg_placement', world=True, **also(FEET, BODY))
SHIMMY = ['AbortShimmy', 'StartShimmyAroundCorner', 'CanShimmyAroundCorner', 'UpdateGrabType']
move('grab_tick', 0x1207A70, 0x120805E, 'src/core/me_parkour.cpp:1569', 'TdMove_Grab',
     [DT, *LEGS, *SEARCH, *STANDING, F('self.CurrentShimmyMove', 'y', choices=[0, 1, 0, 1, 0, 2]), F('self.ShimmyVelocity', 'f', -100, 100, edges=[0]), F('self.ShimmyTime', 'f', -.1, 1), F('self.GrabType', 'y', 0, 1),
      F('self.PreviousGrabType', 'y', 0, 1), *axes('pawn.Location', -600, 600), *AIR, *axes('pawn.MoveNormal', -1, 1), *axes('pawn.MoveLedgeLocation', -600, 600), *axes('pawn.MoveLedgeNormal', -1, 1),
      F('answer.CanShimmyAroundCorner', 'b'), *axes('self.TargetLocation', -600, 600), F('self.TargetYaw', 'i', -70000, 70000), *axes('self.GrabDesiredLedgeOffset', -20, 100), F('self.RelativeExtent', 'f', 20, 50),
      F('node.NodeTotalWeight', 'f', 0, 1), *QUIET_PHYSICS],
     [('self.ShimmyVelocity', 'f'), ('self.ShimmyTime', 'f'), ('self.GrabType', 'y'), ('self.PreviousGrabType', 'y'), ('self.DistanceToWallFromFeet', 'f'),
      *[(f'{n}+{4 * k}', 'f') for n in ('pawn.Velocity', 'pawn.MoveNormal', 'pawn.MoveLedgeLocation', 'pawn.MoveLedgeNormal', 'self.TargetLocation') for k in range(3)], *FOUND, *fired(*SHIMMY)],
     'UTdMove_Grab::TickMove', events=SHIMMY, shape=scene, host='pre_move',
     **also(also(PLANT, BODY), also(FEET, dict(objects={'node': 'TdAnimNodeSlot'}, refs={'self.CustomAnimNode': 'node'}, code=[(0x11F7F40, 0x11F8598), (0x11F7D60, 0x11F7F37), (0xEEDC30, 0xEEDC93)],
                                              stubs=ABOVE, note=ABOVE_NOTE))))


# The tick of every move: to a place and a heading that the script gave.
def arrives(values, r):
    """Every other row is close to its goal, where the ways to arrive part."""
    if r.random() < .5:
        return
    far = r.choice([1., 3., 30., 200.])
    for k in range(3):
        values[f'self.PreciseLocation+{4 * k}'] = bits(real(values[f'pawn.Location+{4 * k}']) + r.uniform(-far, far))


FLAGS = ['bUsePreciseLocation', 'bUsePreciseRotation', 'bReachedPreciseLocation', 'bReachedPreciseRotation', 'bDelayRotationAndLocationCallback']
ARRIVED = ['FailedToReachPreciseLocation', 'ReachedPreciseLocation', 'ReachedPreciseRotation', 'ReachedPreciseLocationAndRotation']
move('move_tick', BASE, 0x11FDDC9, 'src/core/me_parkour.cpp:1646', 'TdMove',
     [DT, F('self.bUsePreciseLocation', 'b', choices=[0, 1, 1, 1]), F('self.bUsePreciseRotation', 'b'), F('self.bReachedPreciseLocation', 'b', choices=[0, 0, 0, 1]), F('self.bReachedPreciseRotation', 'b', choices=[0, 0, 0, 1]),
      F('self.bDelayRotationAndLocationCallback', 'b'), F('self.bDisableControllerFacingPawnYawRotation', 'b'), F('self.PreciseLocationInterpMode', 'y', 0, 5), *axes('self.PreciseLocation', -500, 500),
      F('self.PreciseLocationSpeed', 'f', 0, 1200), *angles('self.PreciseRotation'), F('self.PreciseRotationInterpolationTime', 'f', 0, 1), *axes('pawn.Location', -500, 500), *SPEED, *axes('pawn.Acceleration', -900, 900),
      *angles('pawn.Rotation'), *angles('pawn.DesiredRotation'), F('pawn.Controller', 'r:controller'), *angles('controller.Rotation'), *GRAVITY, *AIR, *off('pawn.bDeleteMe', 'pawn.bCollideActors'),
      F('pawn.bCollideWorld', 'b'), *hits(1)],
     [*[(f'self.{f}', 'b') for f in FLAGS], ('self.PreciseRotationInterpolationTime', 'f'), *[(f'pawn.{n}+{4 * k}', 'f') for n in ('Velocity', 'Acceleration', 'Location') for k in range(3)],
      *[(f'{n}.Rotation+{4 * k}', 'i') for n in ('pawn', 'controller') for k in range(3)], *[(f'pawn.DesiredRotation+{4 * k}', 'i') for k in range(3)], ('pawn.bCollideWorld', 'b'), *fired(*ARRIVED), *asked(1)],
     'UTdMove::TickMove', events=ARRIVED, host='pre_move', world=True, shape=arrives,
     note='UWorld::MoveActor, which turns the pawn here, is another function',
     **also(also(BODY, PULL), dict(objects={'controller': 'TdPlayerController'}, stubs={**FREE, 0xB92990: Stub('cast', 0, on_stack)},
                                   code=[(0x409400, 0x409426), (0x409430, 0x409456), (0xEEDC10, 0xEEDC26), (0xB93830, 0xB93870), BLOCKING_TRACE, LOCAL_TRACE])))


# Who else a barge hits. The world answers with up to three things on the way.
def on_the_way(m, this, args):
    """UWorld::MultiLineCheck: a chain of hits."""
    _, end, start, extent, flags, source, light = args
    m.log['traces'] = 1
    m.log['trace1.flags'] = flags
    for name, at in (('end', end), ('start', start), ('extent', extent)):
        for k, v in enumerate(vector(m, at)):
            m.log[f'trace1.{name}+{4 * k}'] = v
    given, at = m.log['values'], m.spans_by_label['records']
    found = [n for n in range(3) if given[f'answer{n}.hit']]
    for k, n in enumerate(found):
        write = [at + 0x4C * (k + 1) if k + 1 < len(found) else 0, m.objects[f'thing{n}'], *(given[f'answer{n}.{w}+{4 * j}'] for w in ('location', 'normal') for j in range(3))]
        m.uc.mem_write(at + 0x4C * k, struct.pack('<19I', *write, *[0] * 11))
    return at if found else 0


def grow(m, this, args):
    """FArray::Add on the list of the case, that has room."""
    count = struct.unpack('<I', m.uc.mem_read(this + 4, 4))[0]
    m.uc.mem_write(this + 4, struct.pack('<I', count + args[0]))
    return count


THINGS = range(3)
move('barge_targets', 0x11FA370, 0x11FA564, 'src/core/me_parkour.cpp:117', 'TdMove_Barge',
     [*axes('start', -5000, 5000), *axes('end', -5000, 5000), F('besides', 'b'), F('list+4', 'i', choices=[0]), *[f for n in THINGS for f in (F(f'answer{n}.hit', 'b', choices=[0, 1, 1]), F(f'thing{n}.bInteractable', 'b', choices=[0, 1, 1]),
      *axes(f'answer{n}.location', -5000, 5000), *axes(f'answer{n}.normal', -1, 1, far=False, edges=[0, bits(1.)]))]],
     [('list+4', 'i'), *[(f'rows+{0x20 * n + 4 * k}', 'f' if 0 < k < 7 else 'i' if k else 'r') for n in THINGS for k in range(8)], *asked(1)], 'UTdMove_Barge::FindAdditionalTargets',
     args=[*[f'{w}+{4 * k}' for w in ('start', 'end') for k in range(3)], ('besides', 'thing1'), '&list'], host='barge_targets', world=True, objects={f'thing{n}': 'KActor' for n in THINGS},
     blocks={'list': 12, 'rows': 0x60, 'records': 3 * 0x4C}, readable=['records', 'rows'], lists={'list': ('rows', 0)}, stubs={0xC10F70: Stub('MultiLineCheck', 7, on_the_way), 0x40ADC0: Stub('FArray::Add', 3, grow)})


# A blow. The hand is at the origin of the world: the place of a bone is another function.
def struck(m, this, args):
    """UWorld::SingleLineCheck, which adds the flag of a single result by itself."""
    free = one(m, this, args)
    m.log['trace1.flags'] |= 0x400
    if not free:
        which = m.log['values']['struck']
        m.uc.mem_write(args[0] + 4, struct.pack('<I', m.objects[('floor', 'victim')[which]]))
    return free


def at_origin(m, this, args):
    m.uc.mem_write(args[0], bytes(12))
    return args[0]


BLOW = ['TriggerDamage']
move('melee_tick', 0x1208A10, 0x1208D1F, 'src/core/me_parkour.cpp:2030', 'TdMove_MeleeBase',
     [DT, F('pawn.Controller', 'r:controller', choices=[0, 1, 1, 1, 1]), F('self.bTargeting', 'b'), F('self.TargetPawn', 'r:victim', choices=[1]), F('self.bHitDetection', 'b', choices=[0, 1, 1, 1]), *axes('self.TraceOffset', -100, 100), *angles('pawn.Rotation'),
      *axes('self.HitDetectionLastStart', -100, 100), *axes('self.TraceExtent', 0, 30), *off('self.HitDetectionBone+0', 'self.HitDetectionBone+4', kind='i'), *off('pawn.Mesh1p', kind='r:self'), *hits(1), F('struck', 'i', choices=[0, 1]), *QUIET_PHYSICS],
     [*[(f'self.{n}+{4 * k}', 'f') for n in ('HitDetectionStart', 'HitDetectionLastStart') for k in range(3)], *asked(1), *fired('TriggerDamage')], 'UTdMove_MeleeBase::TickMove', events=BLOW, host='pre_move', world=True,
     objects={'controller': 'TdPlayerController', 'victim': 'TdBotPawn', 'floor': 'StaticMeshActor'}, tables=SINES, note=ABOVE_NOTE + '. The bone is at the origin, and she has her target already',
     stubs={**ABOVE, 0xC14910: Stub('SingleLineCheck', 7, struck), 0xB82C30: Stub('the net mode', 0, lambda m, this, args: 0), 0xD1A9D0: Stub('GetBoneLocation', 4, at_origin), 0x11C3390: Stub('cast', 0, as_a('victim'))},
     code=[(0xF2E010, 0xF2E05B), (0x1172090, 0x11720B8), (0x116F1C0, 0x116F3DD), (0x695D40, 0x695E94), (0x11F2EB0, 0x11F309C), (0x1172060, 0x117208E), (0x4250E0, 0x42519E), UNIT_AXES])


# On a bar.
def near_the_bar(values, r):
    """Every other row she already hangs close to it."""
    if r.random() < .5:
        for k in range(3):
            values[f'pawn.Location+{4 * k}'] = bits(real(values[f'self.SwingLocation+{4 * k}']) + r.uniform(-60, 60) - 50 * (k == 2))


def arc_sine(m, this, args):
    """The asin of the C library, that takes its argument from the x87 stack."""
    return math.asin(m.x87(0))


def inverse(m, this, args):
    """D3DXMatrixInverse, of a rotation only."""
    to, _, of = args
    v = struct.unpack('<16I', m.uc.mem_read(of, 64))
    m.uc.mem_write(to, struct.pack('<16I', *(v[4 * (n % 4) + n // 4] for n in range(16))))
    return to


def holds(m, this, args):
    """AVolume::Encompasses."""
    for k in range(3):
        m.log[f'point+{4 * k}'] = args[k]
    return m.log['values']['holds']


def on_the_line(m, this, args):
    """UWorld::MultiLineCheck for movement volumes."""
    _, end, start, extent, flags, source, light = args
    n = m.log['traces'] = m.log.get('traces', 0) + 1
    if flags != 0x408:
        raise BenchFailure(f'asks for {flags:x}')
    if n < 3 or n == 11:
        for name, at in (('end', end), ('start', start), ('extent', extent)):
            for k, v in enumerate(vector(m, at)):
                m.log[f'trace{n}.{name}+{4 * k}'] = v
    given, at = m.log['values'], m.spans_by_label['record']
    which = given[f'way{min(n - 1, 2)}']
    if which:
        m.uc.mem_write(at, struct.pack('<5I', 0, m.objects[('volume', 'other', 'ladder')[which - 1]], *(given[f'place+{4 * k}'] for k in range(3))))
    return at if which else 0


SHIMMY_CODE = [(0x11F3290, 0x11F332B), (0x11F27E0, 0x11F280E)]
BAR = dict(objects={'volume': 'TdSwingVolume', 'node': 'AnimNodeSequence'}, refs={'self.Volume': 'volume', 'self.CustomAnimNode': 'node'}, stubs={0xF03FE0: Stub('AVolume::Encompasses', 3, holds)})
GRIP = [*axes('self.SwingLocation', -5000, 5000), *axes('self.BarDirection', -1, 1)]
SHIMMYING = [F('self.bIsShimmying', 'b'), F('node.NodeTotalWeight', 'f', 0, 1), F('self.ShimmyVelocity', 'f', -100, 100), F('self.ShimmyTime', 'f', -.1, 1), F('holds', 'i', choices=[0, 1, 1])]
POINT = [(f'point+{4 * k}', 'f') for k in range(3)]
SHIMMIED = [*[(f'self.SwingLocation+{4 * k}', 'f') for k in range(3)], ('self.ShimmyTime', 'f'), ('event.AbortShimmy', 'i'), *POINT]
SHAFT = [*axes('self.SwingDirection', -1, 1), F('self.SwingPendulumLength', 'f', 50, 150)]
LIVE = off('volume.bDeleteMe')
move('swing_shimmy', 0x11F3170, 0x11F3287, 'src/core/me_swing.cpp:85', 'TdMove_Swing', [DT, *SHIMMYING, *GRIP, *LIVE], SHIMMIED, 'UTdMove_Swing::UpdateShimmy', events=['AbortShimmy'], code=SHIMMY_CODE, host='swing_shimmy', **BAR)
move('swing_can_shimmy', 0x11F3290, 0x11F332B, 'src/core/me_swing.cpp:67', 'TdMove_Swing', [F('number', 'f', -20, 20), F('self.Volume', 'r:volume', choices=[0, 1, 1, 1]), *GRIP, F('holds', 'i', choices=[0, 1]), *LIVE], [('ret', 'b'), *POINT],
     'UTdMove_Swing::CanShimmy', args=['number'], ret='b', host='bar:CanShimmy', **{**BAR, 'refs': {}})
move('swing_place', 0x11F3330, 0x11F342F, 'src/core/me_swing.cpp:155', 'TdMove_Swing', [F('number', 'f', -3.2, 3.2), *GRIP[:3], *SHAFT], [(f'out+{4 * k}', 'f') for k in range(3)], 'UTdMove_Swing::GetPawnLocation',
     args=['&out', 'number'], blocks={'out': 12}, host='bar:GetPawnLocation', code=[(0x4250E0, 0x42519E)])
move('swing_angle', 0x11F8FB0, 0x11F91AA, 'src/core/me_swing.cpp:162', 'TdMove_Swing', [*axes('place', -5000, 5000), *GRIP[:3], *SHAFT[:3]], [('ret', 'f')], 'UTdMove_Swing::GetPawnAngle', args=[f'place+{4 * k}' for k in range(3)], ret='f',
     host='bar:GetPawnAngle', code=[(0x4250E0, 0x42519E), ROTATION, UNIT_AXES, (0x44A940, 0x44A95F)], tables=SINES, stubs={0x148E49C: Stub('D3DXMatrixInverse', 3, inverse), 0x13118EA: Stub('asin', 0, arc_sine, '1')},
     note='the inverse of a rotation is taken as exact, and asin is the one of this computer')
SWUNG = [('self.SwingVelocity', 'f'), ('self.SwingAngle', 'f'), ('self.bIsInterpolatingInto', 'b'), ('event.OnMoveTimer', 'i'), *[(f'pawn.Location+{4 * k}', 'f') for k in range(3)]]
move('swing_tick', 0x120B800, 0x120BBFD, 'src/core/me_swing.cpp:220', 'TdMove_Swing',
     [DT, F('pawn.Role', 'y', choices=[3]), F('self.SwingAngle', 'f', -3.2, 3.2, edges=[0]), F('self.SwingVelocity', 'f', -5, 5, edges=[0]), F('self.MaxSwingVelocity', 'f', 1, 6), F('pawn.MoveActionHint', 'y', choices=[0, 3, 4, 3, 4]), F('self.bIsInterpolatingInto', 'b'),
      F('self.bIsTurning', 'b'), *SHIMMYING, *GRIP, *SHAFT, *PLACE, F('self.MoveActiveTime', 'f', 0, 1), F('self.AnimBlendTime', 'f', .1, 1, far=False), F('volume.bSnapToCenter', 'b'), *axes('volume.Location', -5000, 5000), *SHAPE, *LIVE],
     [*SWUNG, *SHIMMIED], 'UTdMove_Swing::TickMove', events=['OnMoveTimer', 'AbortShimmy'], host='swing_tick', note='the class above is answered', shape=lambda values, r: near_the_bar(values, r),
     **also(also(BODY, BAR), dict(stubs={**ABOVE, 0xEEDBF0: Stub('AActor::SetLocation', 3, lambda m, this, args: m.uc.mem_write(this + 0xE8, struct.pack('<3I', *args)) or 1)}, code=[*SHIMMY_CODE, (0x11F3170, 0x11F3287), (0x11F3330, 0x11F342F), (0x4250E0, 0x42519E)])))
move('swing_after', 0x11F8E20, 0x11F8FAE, 'src/core/me_swing.cpp:262', 'TdMove_Swing', [DT, *TIMER, F('pawn.Role', 'y', choices=[3]), F('pawn.MovementState', 'y', choices=[60]), *off('pawn.bDeleteMe'), F('self.SwingAngle', 'f', -3.2, 3.2)], [*TIMER_OUT, *fired('SetPawnRotation')], 'UTdMove_Swing::vf_11C', events=['OnMoveTimer', 'SetPawnRotation'],
     host='swing_after')
move('swing_target', 0x1206770, 0x12069C9, 'src/core/me_swing.cpp:125', 'TdMove_Swing',
     [*axes('unused', -1, 1), *axes('place', -5000, 5000), F('self.MaxSwingVelocity', 'f', 1, 6), F('self.SwingVelocity', 'f', -6, 6), *axes('volume.Location', -5000, 5000), *SHAFT[:3], F('way0', 'i', choices=[0, 1, 1, 2, 3]), F('way1', 'i', choices=[0, 1, 2, 3]), F('way2', 'i', choices=[0, 1, 2, 3]), F('pawn.bCollideWorld', 'b'), *LIVE],
     [('ret', 'r'), ('pawn.bCollideWorld', 'b'), *[(f'trace{n}.{k}+{4 * i}', 'f') for n in (1, 2, 11) for k in ('start', 'end', 'extent') for i in range(3)]], 'UTdMove_Swing::CheckForTargetVolume', args=[f'unused+{4 * k}' for k in range(3)], ret='i', world=True, host='swing_target',
     code=[LOCAL_TRACE], objects={'volume': 'TdSwingVolume', 'other': 'TdSwingVolume', 'ladder': 'TdLadderVolume'}, refs={'self.Volume': 'volume'}, stubs={0xC10F70: Stub('MultiLineCheck', 7, on_the_line), 0x1204140: Stub('cast', 0, as_a('volume', 'other'))}, note='the volumes on the way are answered')


# Along the curve of a volume: the beam, the ledge walk and the zip line.
def slope(m, this, args):
    """ATdMovementVolume::GetSlopeOnSpline with the arithmetic of ours. Its own case, spline_slope, compares the two."""
    import numpy as np
    given, one = m.log['values'], np.float32(1)
    t = np.clip(np.float32(real(args[1])), np.float32(0), one)
    a, b, c = ([np.float32(real(given[f'volume.{k}+{4 * i}'])) for i in range(3)] for k in ('Start', 'Middle', 'End'))
    d = [(one - t) * (q - p) + t * (r - q) for p, q, r in zip(a, b, c)]
    long = np.sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2])
    m.uc.mem_write(args[0], struct.pack('<3f', *(float(v / long) if long > 0 else 0. for v in d)))
    return args[0]


def on_the_curve(values, r):
    """The samples of a real curve, and a pawn near one of them."""
    p = [[real(values[f'volume.{k}+{4 * i}']) for i in range(3)] for k in ('Start', 'Middle', 'End')]
    for i in range(9):
        t = i / 8
        for k in range(3):
            values[f'volume.SplineLocations[{i}]+{4 * k}'] = bits((1 - t) ** 2 * p[0][k] + 2 * t * (1 - t) * p[1][k] + t * t * p[2][k])
    n = r.randrange(9)
    for k in range(3):
        values[f'pawn.Location+{4 * k}'] = bits(real(values[f'volume.SplineLocations[{n}]+{4 * k}']) + r.uniform(-60, 60))
    values['self.CurrentParamOnCurve'] = bits(min(max(n + r.uniform(-1.5, 1.5), 0.), 8.))


CURVE = [*axes('volume.Start', -1500, 1500, far=False), *axes('volume.Middle', -1500, 1500, far=False), *axes('volume.End', -1500, 1500, far=False), F('volume.NumSplineSegments', 'i', choices=[8]),
         *[f for i in range(9) for f in axes(f'volume.SplineLocations[{i}]', -1500, 1500, far=False)], F('self.CurrentParamOnCurve', 'f', 0, 8, far=False), *LIVE]
ALONG = dict(arrays={'volume.SplineLocations': 9}, elements={'volume.SplineLocations': 'Core.Object.Vector'}, tables=SINES, globals={0x1FFBCA4: 0x3000}, shape=on_the_curve,
             stubs={**ABOVE, 0x12A9580: Stub('ATdMovementVolume::GetSlopeOnSpline', 2, slope), **FREE, 0x410D50: Stub('cast', 0, on_stack)}, code=[(0x12A9740, 0x12A9F0B), ROTATION, (0x4250E0, 0x42519E)])
WHERE = [('self.CurrentParamOnCurve', 'f'), *[(f'pawn.Location+{4 * k}', 'f') for k in range(3)]]
TURNED = [(f'pawn.Rotation+{4 * k}', 'i') for k in range(3)]
PUSHED = [(f'pawn.{n}+{4 * k}', 'f') for n in ('Velocity', 'Acceleration') for k in range(3)]
move('balance_tick', 0x120A280, 0x120A527, 'src/core/me_parkour.cpp:3047', 'TdMove_Balance',
     [DT, F('pawn.Controller', 'r:controller', choices=[0, 1, 1, 1, 1]), F('self.bHasFallen', 'b', choices=[0, 0, 0, 1]), F('self.bIsInDangerMode', 'b'), *angles('pawn.Rotation'), *angles('controller.Rotation'),
      *axes('pawn.Acceleration', -1, 1), *SPEED, F('self.BalanceFactor', 'f', -1, 1), F('self.CounterTimer', 'f', 0, 2), F('self.TimeToCounter', 'f', 0, 2),
      *[F(f'self.{k}', 'f', -3, 3) for k in ('SpeedInfluence', 'CameraInfluence', 'GravityInfluence', 'ControlInfluence', 'ExternalForce')]],
     [('self.BalanceFactor', 'f'), ('self.CounterTimer', 'f'), ('self.bIsInDangerMode', 'b'), *fired('Falloff')], 'UTdMove_Balance::TickMove', events=['Falloff'], host='balance_tick', stubs=ABOVE, note=ABOVE_NOTE,
     objects={'controller': 'TdPlayerController'}, tables=SINES, code=[(0x1172060, 0x117208E), UNIT_AXES, (0xEEDC30, 0xEEDC93)])
move('balance_after', 0x11FA570, 0x11FA870, 'src/core/me_parkour.cpp:3085', 'TdMove_Balance',
     [DT, *TIMER, F('pawn.MovementState', 'y', choices=[29]), F('pawn.Controller', 'r:controller', choices=[0, 1, 1, 1, 1]), F('self.bHasFallen', 'b', choices=[0, 0, 0, 1]), F('self.bIsFacingForward', 'b'), *SPEED, *PLACE, *angles('pawn.Rotation'), *CURVE, *SHAPE],
     [*TIMER_OUT, *WHERE, *TURNED], 'UTdMove_Balance::vf_11C', events=['OnMoveTimer'], host='post_move', note=FREE_NOTE,
     **also(BODY, dict(ALONG, objects={'volume': 'TdBalanceWalkVolume', 'controller': 'TdPlayerController'}, refs={'self.Volume': 'volume'})))
move('ledge_walk_tick', 0x120A530, 0x120ABD7, 'src/core/me_parkour.cpp:3021', 'TdMove_LedgeWalk',
     [DT, F('self.StrafeSpeed', 'f', -200, 200, edges=[0]), F('self.bUsePreciseRotation', 'b'), *axes('volume.FloorNormal', -1, 1, far=False), *axes('volume.WallNormal', -1, 1, far=False), *PLACE, *angles('pawn.Rotation'), *CURVE, *SHAPE],
     [*WHERE, *TURNED, *PUSHED, ('self.StrafeFactor', 'f')], 'UTdMove_LedgeWalk::TickMove', host='ledge_walk_tick', note=FREE_NOTE,
     **also(BODY, dict(ALONG, code=[*ALONG['code'], (0xEEF970, 0xEEFA11)], objects={'volume': 'TdLedgeWalkVolume'}, refs={'self.Volume': 'volume'})))
move('zip_line_tick', 0x1209400, 0x120A274, 'src/core/me_parkour.cpp:3115', 'TdMove_ZipLine',
     [F('dt', 'f', .001, .1, far=False), F('pawn.Role', 'y', choices=[3]), *axes('pawn.Velocity', -900, 900, far=False), F('self.MinZipVelocity', 'f', 100, 600, far=False), F('self.MinZipAcceleration', 'f', 0, 800), *axes('self.HangOffset', -100, 100, far=False), F('self.ZipLineStatus', 'y', 0, 3), F('air.GravityZ', 'f', -1200, -200, far=False), F('pawn.GravityModifier', 'f', 0, 2, edges=[1], far=False), *hits(1), *PLACE,
      F('pawn.bCollideWorld', 'b'), *CURVE, *AIR, *off('pawn.bCollideActors', 'pawn.bDeleteMe')],
     [('self.CurrentParamOnCurve', 'f'), *PUSHED, ('self.ZipLineStatus', 'y'), *[(f'self.CurrentLookAtPoint+{4 * k}', 'f') for k in range(3)], ('pawn.bCollideWorld', 'b'), *asked(1), *fired('SetMove', 'PrepareForForwardImpact', 'PlayForwardImpact')],
     'UTdMove_ZipLine::TickMove', events=['SetMove', 'PrepareForForwardImpact', 'PlayForwardImpact'], host='zip_line_tick', world=True, note='the world is answered. No speed that is not a number: the PC then reads before the first sample',
     **also(BODY, dict(arrays=ALONG['arrays'], elements=ALONG['elements'], shape=on_the_curve, objects={'volume': 'TdZiplineVolume', 'air': 'GravityVolume'}, refs={'self.ZipLine': 'volume', 'pawn.PhysicsVolume': 'air'},
                       stubs={0xEF90F0: Stub('AActor::GetGravityZ', 0, lambda m, this, args: real(m.log['values']['air.GravityZ']), 'f'), 0xB92990: Stub('cast', 0, on_stack)}, code=[*PULL['code'], (0x12A9740, 0x12A9F0B), BLOCKING_TRACE, LOCAL_TRACE, (0xB93830, 0xB93870)])))


# A policeman who vaults: where his body goes, and which way it looks.
def vault_way(values, r):
    """He runs at a thing in front of him; the wall that he meets looks back at him, more or less."""
    yaw = r.randrange(-32768, 32768, 4)
    values['pawn.Rotation+4'], a = yaw & 0xFFFFFFFF, yaw * math.pi / 32768
    far = r.uniform(60, 400)
    for k, d in enumerate((math.cos(a) * far + r.uniform(-40, 40), math.sin(a) * far + r.uniform(-40, 40), r.uniform(20, 200))):
        start = real(values[f'pawn.Location+{4 * k}']) + (r.uniform(-20, 20) if k < 2 else r.uniform(-100, -80))
        values[f'self.StartLocation+{4 * k}'], values[f'self.HandLocation+{4 * k}'] = bits(start), bits(start + d)
        values[f'trace1.location+{4 * k}'] = bits(start + d * .8)
    a += math.pi + r.uniform(-1, 1)
    way = [real(values[f'self.HandLocation+{4 * k}']) - real(values[f'self.StartLocation+{4 * k}']) for k in range(2)]
    if way[0] * math.cos(a) + way[1] * math.sin(a) > 0:  # never the back of a wall
        a += math.pi
    for k, v in enumerate((math.cos(a), math.sin(a), 0.)):
        values[f'trace1.normal+{4 * k}'] = bits(v)


VAULT = [F('self.bVaultOnto', 'b'), F('self.bHighVault', 'b'), *axes('self.StartLocation', -5000, 5000), *axes('self.HandLocation', -5000, 5000)]
RET = [(f'ret+{4 * k}', 'f') for k in range(3)]
move('bot_vault_place', 0x11F91B0, 0x11F95AC, 'src/core/me_parkour.cpp:bot_vault_location', 'TdMove_VaultBot',
     [*VAULT, *PLACE, *AIR, F('pawn.Rotation+0', 'i', choices=[0]), F('pawn.Rotation+4', 'i', -32768, 32767), F('pawn.Rotation+8', 'i', choices=[0]), F('pawn.bCollideWorld', 'b', choices=[1]), *hits(1)], [*RET, *asked(1)],
     'UTdMove_VaultBot::GetPreciseLocation', world=True, args=['&ret'], blocks={'ret': 12}, host='native_in_world:GetPreciseLocation', pawn='TdBotPawn', shape=vault_way, tables=SINES,
     code=[LOCAL_TRACE, (0x1172060, 0x117208E), (0x4250E0, 0x42519E), UNIT_AXES, (0x11F3480, 0x11F358F)], near={**{f'ret+{4 * k}': .2 for k in range(3)}, 'trace1.end+0': 1e-3, 'trace1.end+4': 1e-3}, note='a step of 25 is lost and found again in a place of 5000 on the PC, and of a million', **BODY)
move('bot_vault_yaw', 0x11F3590, 0x11F361F, 'src/core/me_parkour.cpp:bot_vault_rotation', 'TdMove_VaultBot', [*axes('self.StartLocation', -5000, 5000), *axes('self.EndLocation', -5000, 5000), *angles('pawn.Rotation')],
     [(f'ret+{4 * k}', 'i') for k in range(3)], 'UTdMove_VaultBot::GetPreciseRotation', args=['&ret'], blocks={'ret': 12}, host='native:GetPreciseRotation', pawn='TdBotPawn', code=[ROTATION], near={'ret+4': 1})


# A fall of two seconds that ends on something soft.
move('soft_fall', 0x11F9970, 0x11F9B92, 'src/core/me_parkour.cpp:soft_landing_trace', 'TdMove_Falling', [*PLACE, *SPEED, *axes('pawn.Acceleration', -900, 900), *AIR, *GRAVITY, F('pawn.bCollideWorld', 'b'), *hits(1), *UNDER],
     [('ret', 'b'), *[(f'place+{4 * k}', 'f') for k in range(3)], ('pawn.bCollideWorld', 'b'), *asked(1)], 'UTdPhysicsMove::CheckForSoftLandingTrace', world=True, args=['&place'], blocks={'place': 12}, ret='b', shape=falling,
     **also(SOFT, PULL))
