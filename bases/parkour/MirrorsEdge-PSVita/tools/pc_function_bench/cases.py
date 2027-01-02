"""The functions under the bench. Addresses, field names and thresholds only."""
from bench import Case, F, bits, our_sines, real
import contacts
from pcfn import BenchFailure, Stub
import hulls
import math, pathlib, struct
import unicorn.x86_const as ux
import cases_moves


def vector(m, at):
    return struct.unpack('<3I', m.uc.mem_read(at, 12))


CASES = [*cases_moves.CASES]
OWNER_OF_HIT = 0x12B0E90


def case(*a, **k):
    CASES.append(Case(*a, **k))


# The trace itself (0x00c10f70) is answered: what counts is what each side asks of the world, and what it does with a hit.
def blocking_trace(m, this, args):
    _, end, start, extent, flags, source, light = args
    given = m.log['values']
    for name, at in (('end', end), ('start', start), ('extent', extent)):
        for k, v in enumerate(vector(m, at)):
            m.log[f'trace.{name}+{4 * k}'] = v
    m.log['trace.flags'] = flags
    # Whatever the direction, the PC gives no choice of contacts, and returns "blocked" for any hit it is handed.
    m.log['trace.any_contact'] = 1
    if source != m.objects['pawn'] or light:
        raise BenchFailure('the trace has another source')
    if given['new_chunk']:
        m.set_global(0x20186EC, 0x2010)
    if not given['hit']:
        return 0
    at = m.spans_by_label['record']
    m.uc.mem_write(at + 0x28, struct.pack('<I', m.objects['pawn'] if given['component'] else 0))
    return at


def rise(v, r):
    """Mostly straight up, as the check for free headroom asks it."""
    up, side = r.choice((57., 34., 92., -40., 0., r.uniform(1, 120))), r.choice((0., 0., r.uniform(-60, 60)))
    for k, d in enumerate((side, 0., up)):
        v[f'end+{4 * k}'] = bits(real(v[f'start+{4 * k}']) + d)


def axes(key, lo, hi, **k):
    return [F(f'{key}+{4 * n}', 'f', lo, hi, **k) for n in range(3)]


def movement_trace(name, note):
    case(name, 0x11F97E0, 0x11F9857, 'src/core/me_player.cpp:me_movement_trace_for_blocking',
         {'self': 'TdMove:TdMove_Walking', 'pawn': 'TdPlayerPawn'},
         [*axes('start', -5000, 5000), *axes('end', -5200, 5200),
          F('radius', 'f', 0, 60, edges=[30], far=False), F('height', 'f', 0, 100, edges=[92, 57.5], far=False),
          F('pawn.bCollideWorld', 'b'), F('hit', 'b'), F('component', 'b'), F('new_chunk', 'b')],
         [(f'trace.{n}+{4 * k}', 'f') for n in ('start', 'end', 'extent') for k in range(3)] +
         [('trace.flags', 'i'), ('trace.any_contact', 'b'), ('pawn.bCollideWorld', 'b'), ('ret', 'b')],
         title='UTdMove::MovementTraceForBlocking', ret='b', shape=rise, note=note, refs={'self.PawnOwner': 'pawn'},
         args=[f'{n}+{4 * k}' for n in ('end', 'start') for k in range(3)] + ['radius', 'radius', 'height'],
         code=[(0x11F3F40, 0x11F4047)], blocks={'record': 0x4C}, readable=['record'],
         stubs={0xC10F70: Stub('trace', 7, blocking_trace),
                0x11731B0: Stub('free the chunks', 1, lambda m, this, args: 0),
                # Slot 0x134 of the component in the hit gives the actor that owns it. Our pawn stands for the component,
                # so this is the function in that slot of a pawn.
                OWNER_OF_HIT: Stub('owner of the component', 1, lambda m, this, args: this)},
         # The temporary memory (its top and its chunk), the world, the class asked of the owner.
         globals={0x20186E0: 0x1000, 0x20186EC: 0x2000, 0x1FFBCA4: 0x3000, 0x1FFA334: 0x4000},
         scratch={0x20186E0: 4, 0x1F75CE0: 0x4C})


movement_trace('trace_for_blocking', 'the self test runs it with a box that is too narrow, as the red case of the bench')

# The same trace asked by a disarm: a thin box, against the fixed world alone.
case('trace_between_actors', 0x11F9920, 0x11F9961, 'src/core/me_parkour.cpp:554',
     {'self': 'TdMove:TdMOVE_Disarm', 'pawn': 'TdPlayerPawn'},
     [*axes('start', -5000, 5000), *axes('end', -5200, 5200), F('pawn.bCollideWorld', 'b'), F('hit', 'b'), F('component', 'b'),
      F('new_chunk', 'b')],
     [(f'trace.{n}+{4 * k}', 'f') for n in ('start', 'end', 'extent') for k in range(3)] +
     [('trace.flags', 'i'), ('trace.any_contact', 'b'), ('pawn.bCollideWorld', 'b'), ('ret', 'b')],
     title='UTdMove::MovementTraceForBlockingBetweenActors', ret='b', refs={'self.PawnOwner': 'pawn'},
     args=[f'{n}+{4 * k}' for n in ('end', 'start') for k in range(3)], code=[(0x11F3F40, 0x11F4047)], blocks={'record': 0x4C},
     readable=['record'],
     stubs={0xC10F70: Stub('trace', 7, blocking_trace), 0x11731B0: Stub('free the chunks', 1, lambda m, this, args: 0),
            OWNER_OF_HIT: Stub('owner of the component', 1, lambda m, this, args: this)},
     globals={0x20186E0: 0x1000, 0x20186EC: 0x2000, 0x1FFBCA4: 0x3000, 0x1FFA334: 0x4000}, scratch={0x20186E0: 4, 0x1F75CE0: 0x4C})

# What that trace may hit: the filter of each kind of actor, with the flags of the case above.
# Without an asset: `empty` is what ours looks at to find the asset, the PC looks at the flags alone.
for kind, cls, at, end, title, empty in (('actor', 'StaticMeshActor', 0xB92180, 0xB921FA, 'AActor', ['mesh.StaticMesh']),
                                         ('mover', 'InterpActor', 0xB92200, 0xB9225F, 'AInterpActor', ['mesh.StaticMesh', 'self.ReplicatedMesh']),
                                         ('volume', 'BlockingVolume', 0xB92260, 0xB922D2, 'AVolume', ['mesh.StaticMesh', 'self.Brush']),
                                         ('kactor', 'KActor', 0xEA0CB0, 0xEA0D0F, 'AKActor', ['mesh.StaticMesh', 'self.ReplicatedMesh'])):
    case(f'fixed_world_{kind}', at, end, 'src/core/me_parkour.cpp:543',
         {'self': cls, 'pawn': 'TdPlayerPawn', 'mesh': 'StaticMeshComponent'},
         [F('flags', 'i', choices=[0x480]), F('mesh.bIsTransparentToPlayerAndAI', 'b'), F('self.bWorldGeometry', 'b'), F('self.bProjTarget', 'b'), F('self.bBlockActors', 'b'),
          F('self.bCollideActors', 'b'), F('self.bIgnoreForAITraces', 'b'), *[F(k, 'r:mesh', choices=[0]) for k in empty]],
         [('ret', 'b')], title=f'{title}::ShouldTrace, flags 0x480 only', args=['&mesh', '&pawn', 'flags'], host_args=[], ret='b',
         host='fixed_world')

case('average_speed', 0x12BA620, 0x12BA829, 'src/core/me_parkour.cpp:774', {'self': 'TdPawn'},
     [F('duration', 'f', 0, 1.5, edges=[.15]), F('self.ASFilterTime', 'f', .5, 2, far=False),
      F('self.ASPollSlots', 'i', choices=[13]), F('self.ASSlotPointer', 'i', 0, 12, far=False)] +
     [F(f'self.ASTimeData[{n}]', 'f', .01, .2, far=False) for n in range(13)] +
     [F(f'self.ASDistanceData[{n}]', 'f', 0, 120) for n in range(13)],
     [('ret', 'f')], title='ATdPawn::GetAverageSpeed', args=['duration'], ret='f',
     arrays={'self.ASTimeData': 13, 'self.ASDistanceData': 13})


# The arithmetic of the engine.
SINES = 0x2028088
# What 0x0116e630 leaves there: the case below compares it with ours.
SINE_TABLE = struct.pack('<16384f', *(math.sin(i * 2. * math.pi / 16384) for i in range(16384)))
# As the processor of the PC fills it: it keeps fewer digits of pi, seen in the sine of half a turn (0116E630).
PC_SINES = SINE_TABLE[:4 * 8192] + struct.pack('<f', float.fromhex('0x1.1a6p-53')) + SINE_TABLE[4 * 8193:]
case('sine_table', 0x116E630, 0x116E665, 'src/core/ue_math.h:23', {}, [], [(f'table+{4 * i}', 'f') for i in range(16384)],
     title='the sine table of the engine', this='table', blocks={'table': 65536}, rows=1)
case('vector_to_rot', 0x116E670, 0x116E6CE, 'src/core/ue_math.h:51', {}, axes('v', -1, 1), [(f'rot+{4 * k}', 'i') for k in range(3)],
     title='FVector::Rotation', this='v', blocks={'v': 12, 'rot': 12}, readable=['v'], args=['&rot'], host_args=[])

# Whether a controller sees a point. No level here: the trace of the PC (true: nothing in the way) is answered by hand.
case('can_see_by_points', 0xFA52A0, 0xFA54CE, 'src/core/me_ai.cpp:me_can_see_by_points', {'self': 'TdAIController', 'pawn': 'TdBotPawn'},
     [*axes('from', -3000, 3000), *axes('to', -3000, 3000), F('look+0', 'i', -16384, 16384), F('look+4', 'i', -65536, 65536),
      F('look+8', 'i', choices=[0]), F('pawn.SightRadius', 'f', 0, 8000), F('pawn.PeripheralVision', 'f', -1, 1),
      F('self.Pawn', 'r:pawn')],
     [('ret', 'b')], title='AController::CanSeeByPoints', ret='b', host='native:CanSeeByPoints',
     args=[f'{n}+{4 * k}' for n in ('from', 'to', 'look') for k in range(3)],
     blocks={'from': 12, 'to': 12, 'look': 12}, code=[(0x1172060, 0x1172100), (0x4A0D70, 0x4A0F10)], tables={SINES: SINE_TABLE},
     stubs={0xC14910: Stub('nothing in the way', 7, lambda m, this, args: 1), 0x843280: Stub('empty hit', 0, lambda m, this, args: this)},
     globals={0x1FFBCA4: 0x3000})

# The pawn.
case('velocity_variables', 0x12B0B20, 0x12B0C99, 'src/core/me_player.cpp:264', {'self': 'TdPawn'}, axes('self.Velocity', -2000, 2000),
     [(f'self.VelocityMagnitude{d}', 'f') for d in ('', '2D')] + [(f'self.VelocityDir{d}+{4 * k}', 'f') for d in ('', '2D') for k in range(3)],
     title='ATdPawn::UpdateVelocityVariables', host='native:UpdateVelocityVariables')

case('regenerate_health', 0x12B18F0, 0x12B1A33, 'src/core/me_player.cpp:235', {'self': 'TdPawn'},
     [F('dt', 'f', .001, .1), F('self.TimeSinceLastDamage', 'f', 0, 20), F('self.TimeSinceLastTaserDamage', 'f', 0, 20),
      F('self.RegenerateDelay', 'f', 0, 10), F('self.TaserRegenerateDelay', 'f', 0, 10),
      F('self.Health', 'i', 0, 100, edges=[0, 100]), F('self.MaxHealth', 'i', choices=[100, 99, 50, 1]),
      F('self.HealthFrac', 'f', 0, 1), F('self.RegenerateHealthPerSecond', 'f', 0, 100),
      F('self.StunDamageLevel', 'f', 0, 100), F('self.RegenerateFromStunPerSecond', 'f', 0, 50),
      F('self.TaserDamageLevel', 'f', 0, 100), F('self.RegenerateFromTaserPerSecond', 'f', 0, 50)],
     [(f'self.{k}', 'f') for k in ('TimeSinceLastDamage', 'TimeSinceLastTaserDamage', 'HealthFrac', 'StunDamageLevel', 'TaserDamageLevel')] +
     [('self.Health', 'i')],
     title='ATdPawn::RegenerateHealth', args=['dt'], host='native:RegenerateHealth')

SPEEDS = [F('self.ASFilterTime', 'f', .5, 2, far=False), F('self.ASPollSlots', 'i', choices=[13]), F('self.ASSlotPointer', 'i', 0, 12, far=False)] + \
    [F(f'self.ASTimeData[{n}]', 'f', .01, .2, far=False) for n in range(13)] + [F(f'self.ASDistanceData[{n}]', 'f', 0, 120, far=False) for n in range(13)]
case('update_leaning', 0x1236220, 0x12362E0, 'src/core/me_sp01.cpp:232', {'self': 'TdBotPawn'},
     [F('dt', 'f', .001, .1, far=False), F('self.OldYaw', 'i', -70000, 70000, edges=[32768, -32768]), F('self.Rotation+4', 'i', -70000, 70000), F('self.Rotation+8', 'i', choices=[0]),
      F('self.AnimationRunSpeed', 'f', 100, 600, far=False),
      F('self.RotationSpeedForMaxLean', 'f', 1, 200000, far=False)] + SPEEDS,
     [('self.OldYaw', 'i'), ('self.CurveSteepness', 'f')],
     title='ATdBotPawn::UpdateLeaning', args=['dt'], host='native:UpdateLeaning', code=[(0x12BA620, 0x12BA829)],
     arrays={'self.ASTimeData': 13, 'self.ASDistanceData': 13}, near={'self.CurveSteepness': 2e-7},
     note='covers the second copy of average_speed, me_sp01.cpp:198. Ours rounds each step to a float. A time, a run speed or a turn '
          'for the full lean of 0 or less, not in the game, gives no lean in ours and the PC divides')

MOVES = {f'move{n}': 'TdMove:TdMove_Walking' for n in range(3)}
PENALTIES = [F(f'move{n}.AiAimOneShotPenalty', 'f', 0, 300) for n in range(3)]
case('one_shot_penalty', 0x12BA8D0, 0x12BA8F1, 'src/core/me_ai.cpp:349', {'self': 'TdPlayerPawn', **MOVES},
     [F('self.MovementState', 'y', 0, 2), F('self.AIAimOldMovementState', 'y', 0, 3)] + PENALTIES, [('ret', 'f')],
     title='ATdPawn::GetAIAimingOneShotPenalty', ret='f', host='native:GetAIAimingOneShotPenalty', arrays={'self.Moves': 3},
     refs={f'self.Moves[{n}]': f'move{n}' for n in range(3)})

AIM = [F('bot.Enemy', 'r:enemy'), F('bot.EnemyVisible', 'b'), F('bot.Suppression', 'f', -2, 2, edges=[0]),
       F('pawn.FiringRange', 'y', 0, 3), F('enemy.MovementState', 'y', 0, 2), F('enemy.AIAimOldMovementState', 'y', 0, 2),
       *axes('enemy.Velocity', -700, 700, edges=[200]), *axes('enemy.Location', -5000, 5000), *axes('pawn.Location', -5000, 5000)] + \
    PENALTIES + [F(f'move{n}.AiAimPenalty', 'f', 0, 2) for n in range(3)] + \
    [F(f'self.ImprovementRate_{k}', 'f', 0, 500) for k in ('Far', 'Medium', 'Near')] + \
    [F(f'self.Move{k}Multiplier', 'f', 0, 2) for k in ('Sideways', 'Away', 'Toward')] + \
    [F('self.ImprovementRate', 'f', 0, 500), F('self.OverriddenImprovementRate', 'f', choices=[0, bits(-1.), bits(50.), bits(.5)])]
for name, pc, end, title, more in (('update_dispersion', 0x12537F0, 0x1253992, 'UTdAimBot::UpdateDispersion', []), ('aim_tick', 0x1252040, 0x1252055, 'UTdAimBot::vf_118, the tick of his aim', [(0x12537F0, 0x1253992)])):
    case(name, pc, end, 'src/core/me_ai.cpp:396',
         {'self': 'TdAimBot', 'bot': 'TdAIController', 'pawn': 'TdBotPawn', 'enemy': 'TdPlayerPawn', 'template': 'AITemplate', **MOVES},
         [F('dt', 'f', .001, .1)] + AIM + [F(f'self.{k}', 'f', a, b) for k, a, b in (
             ('BaseDispersion', 0, 500), ('MinDispersion', 0, 50), ('MaxDispersion', 50, 500), ('BaseOffset', 0, 500), ('MinOffset', 0, 50),
             ('BaseYOffset', 0, 500), ('MinYOffset', 0, 50), ('MaxYOffset', 50, 500))] + axes('template.HorizontalOffset_Max', 50, 500),
         [(f'self.{k}', 'f') for k in ('BaseDispersion', 'BaseOffset', 'BaseYOffset')],
         ignored={'self.ImprovementRate': 'compared in improvement_rate; with a rate of Kismet the PC keeps a product there that nothing reads'}, title=title, args=['dt'], host='native:UpdateDispersion', outer={'self': 'bot'},
         refs={'bot.myPawn': 'pawn', 'bot.Pawn': 'pawn', 'bot.myEnemy': 'enemy', 'bot.myTemplate': 'template',
               **{f'enemy.Moves[{n}]': f'move{n}' for n in range(3)}}, arrays={'enemy.Moves': 3},
         code=more + [(0x1252610, 0x1252977), (0x12BA8B0, 0x12BA8C4), (0x12BA8D0, 0x12BA8F1), (0x1233480, 0x1233487), (0x11E7F90, 0x11E7FA5)])
case('improvement_rate', 0x1252610, 0x1252977, 'src/core/me_ai.cpp:371',
     {'self': 'TdAimBot', 'bot': 'TdAIController', 'pawn': 'TdBotPawn', 'enemy': 'TdPlayerPawn', **MOVES}, [F('bot.Enemy', 'r:enemy', choices=[1])] + AIM[1:],
     [('ret', 'f'), ('self.ImprovementRate', 'f')], title='UTdAimBot::GetImprovementRate', ret='f', host='native:GetImprovementRate', outer={'self': 'bot'},
     refs={'bot.myPawn': 'pawn', 'bot.Pawn': 'pawn', 'bot.myEnemy': 'enemy', **{f'enemy.Moves[{n}]': f'move{n}' for n in range(3)}}, arrays={'enemy.Moves': 3},
     code=[(0x12BA8B0, 0x12BA8C4), (0x1233480, 0x1233487)])

# The moves.
NAME = {0x1000: 'OnMoveTimer', 0x1001: 'CeaseFire'}


def find_event(m, this, args):
    if args[0] not in NAME or args[1]:
        raise BenchFailure(f'looks for the script function {args[0]:x}, {args[1]}')
    return args[0]


def fire_event(m, this, args):
    key = 'event.' + NAME[args[0]]
    m.log[key] = m.log.get(key, 0) + 1


EVENTS = {0x11090D0: Stub('find a script function', 3, find_event), 0x114AB80: Stub('run a script function', 3, fire_event)}
case('move_timer', 0x11F2CF0, 0x11F2D61, 'src/core/me_parkour.cpp:1756', {'self': 'TdMove:TdMove_Walking'},
     [F('dt', 'f', .001, .1), F('self.Timer', 'f', -.1, 2), F('self.MoveActiveTime', 'f', 0, 60)],
     [('self.Timer', 'f'), ('self.MoveActiveTime', 'f'), ('event.OnMoveTimer', 'i')], title='UTdMove::vf_11C, the timer of a move',
     args=['dt'], stubs=EVENTS, globals={0x2055704: 0x1000, 0x2055708: 0})

case('swan_neck', 0x11B3A00, 0x11B3A57, 'src/core/me_player.cpp:606', {'self': 'TdSwanNeck'},
     [*axes('self.Translation', -40, 40), F('frame+0', 'i', -16384, 16384), F('frame+4', 'i', -40000, 40000), F('frame+8', 'i', -500, 500)],
     [(f'ret+{4 * k}', 'f') for k in range(3)], title='UTdSwanNeck::GetSwanNeckPos', args=['&ret', 'frame+0', 'frame+4', 'frame+8'],
     blocks={'ret': 12}, host='native:GetSwanNeckPos', code=[(0x4A0D70, 0x4A0F10)], tables={SINES: PC_SINES})

# The collision of the engine: the box branch of the check of one hull. All of it is in the space of the hull.
HULLS = pathlib.Path(__file__).parents[2] / 'src/core/hull_check.h'
SHAPES = [(f'{name}+{4 * k}', 'f') for name, most in zip(('points', 'faces', 'edges'), hulls.MOST) for k in range(3 * most)]
SHAPES += [(f'planes+{4 * k}', 'f') for k in range(3 * hulls.MOST[0])]
case('box_hull', 0xDD2000, 0xDD2F50, 'src/core/hull_check.cpp:box_hull_check', {},
     [F(k, 'i', choices=[0]) for k in ('hull+4', 'hull+16', 'hull+52', 'hull+40')] + [F(k, 'i', choices=[1]) for k in ('hull+28', 'hull+64')] +
     [F(k, t, choices=[0]) for k, t in SHAPES + [(f'{n}+{4 * k}', 'f') for n in ('start', 'end', 'extent') for k in range(3)] +
      [(f'axes+{16 * a + 4 * k}', 'f') for a in range(3) for k in range(3)] + [('hit+32', 'f')]],
     [('ret', 'b'), ('hit+32', 'f'), *[(f'hit+{k}', 'f') for k in (20, 24, 28)], ('hit+68', 'i'), ('hit+72', 'i')],
     missing='' if HULLS.exists() else 'our check of one hull, src/core/hull_check.h, is on a branch of the speed lanes', title='FKConvexElem::LineCheck', this='hull', args=['&hit', '&axes', '&end', '&start', '&extent'], ret='b', shape=hulls.sweep,
     blocks={'hull': 0x64, 'points': 12 * hulls.MOST[0], 'faces': 12 * hulls.MOST[1], 'edges': 12 * hulls.MOST[2], 'planes': 12 * hulls.MOST[0], 'hit': 0x4C, 'axes': 0x40,
             'start': 12, 'end': 12, 'extent': 12},
     refs={'hull+0': 'points', 'hull+12': 'planes', 'hull+48': 'faces', 'hull+36': 'edges'}, readable=['axes'],
     code=[(0xDD1BD0, 0xDD1EBB), (0xDD1EC0, 0xDD1FF4), (0xB516F0, 0xB5172E)], scratch={0x1FFD1C8: 16},
     near={f'hit+{k}': 0. for k in (20, 24, 28, 32)},
     note='the branch of a box; an extent of zero is another check. A zero of the normal may have the other sign')



def stands_in(v, r):
    """A box somewhere along the sweep of the other check: beside a hull, across its skin or inside."""
    hulls.sweep(v, r)
    t = r.choice([0., .25, .5, .5, .75, 1.])
    for k in range(3):
        a, b = real(v[f'start+{4 * k}']), real(v[f'end+{4 * k}'])
        v[f'start+{4 * k}'] = bits(a + t * (b - a))


case('box_in_hull', 0xDD3390, 0xDD3840, 'src/core/actor_collision.cpp:hull_box_overlap', {'part': 'BrushComponent'},
     [F(k, 'i', choices=[0]) for k in ('hull+4', 'hull+16', 'hull+52', 'hull+40')] + [F(k, 'i', choices=[1]) for k in ('hull+28', 'hull+64')] +
     [F(k, t, choices=[0]) for k, t in SHAPES + [(f'{n}+{4 * k}', 'f') for n in ('start', 'end', 'extent') for k in range(3)] +
      [(f'axes+{16 * a + 4 * k}', 'f') for a in range(3) for k in range(3)] + [('hit+32', 'f')]],
     [('ret', 'b'), *[(f'hit+{k}', 'f') for k in (20, 24, 28)], ('deep+0', 'f')],
     missing='' if HULLS.exists() else 'our check of one hull, src/core/hull_check.h, is on a branch of the speed lanes', title='FKConvexElem::PointCheck', this='hull', args=['&hit', '&deep', '&axes', '&start', '&extent'], ret='b', shape=stands_in,
     blocks={'hull': 0x64, 'points': 12 * hulls.MOST[0], 'faces': 12 * hulls.MOST[1], 'edges': 12 * hulls.MOST[2], 'planes': 12 * hulls.MOST[0], 'hit': 0x4C, 'axes': 0x40,
             'start': 12, 'end': 12, 'extent': 12, 'deep': 4},
     refs={'hull+0': 'points', 'hull+12': 'planes', 'hull+48': 'faces', 'hull+36': 'edges'}, readable=['axes', 'hull'],
     code=[(0xDD3270, 0xDD3384), (0xDD2F50, 0xDD3270)],
     note='which volumes she stands in, and which places are free')

# The functions that call nothing, or nearly.
case('walking_state', 0x12B1660, 0x12B1729, 'src/core/me_player.cpp:842', {'self': 'TdPlayerPawn', 'weapon': 'TdWeapon'},
     [F('self.OverrideWalkingState', 'y', 0, 6, choices=[0, 1, 2, 3, 4, 5, 6, 6, 6, 6, 6]), *axes('self.Velocity', -600, 600),
      F('self.MyWeapon', 'r:weapon'), F('weapon.WeaponType', 'y', 0, 2),
      *[F(f'self.{k}Velocity', 'f', a, b) for k, a, b in (('Sneak', 5, 5), ('Walk', 50, 50), ('Jog', 200, 260), ('Run', 400, 400), ('Sprint', 500, 700))]],
     [('self.CurrentWalkingState', 'y')], title='ATdPawn::UpdateWalkingState', host='native:UpdateWalkingState')
case('bot_walking_state', 0x1236450, 0x12364CB, 'src/core/me_sp01.cpp:115', {'self': 'TdBotPawn', 'weapon': 'TdWeapon'},
     [F('self.OverrideWalkingState', 'y', 0, 6, choices=[0, 1, 2, 3, 4, 5, 6, 6, 6, 6, 6]), F('self.VelocityMagnitude', 'f', 0, 700, edges=[.1]),
      F('self.AnimationWalkSpeed', 'f', 100, 300), F('self.bIsAccelerating', 'b'), F('self.bIsWalking', 'b')],
     [('self.CurrentWalkingState', 'y')], title='ATdBotPawn::UpdateWalkingState', host='native:UpdateWalkingState')
case('is_in_move', 0x12B1730, 0x12B1742, 'src/core/me_player.cpp:109', {'self': 'TdPlayerPawn'},
     [F('move', 'y', 0, 8), F('self.MovementState', 'y', 0, 8)], [('ret', 'b')], title='ATdPawn::IsInMove', args=['move'], ret='b',
     host='native:IsInMove')
FOCUS = [F('self.CurrentFocus', 'y', 0, 5)]
case('has_focus', 0x1239820, 0x1239838, 'src/core/me_sp01.cpp:464', {'self': 'TdFocusHandler'}, FOCUS, [('ret', 'b')],
     title='UTdFocusHandler::HasFocus', ret='b', host='native:HasFocus')
case('focus_location', 0x1239A40, 0x1239ADD, 'src/core/me_sp01.cpp:469',
     {'self': 'TdFocusHandler', 'actor': 'TdPlayerPawn', 'bot': 'TdAIController', 'player': 'TdPlayerPawn'},
     FOCUS + axes('self.FocusPoint', -9000, 9000) + [F('self.FocusedActor', 'r:actor'), F('self.myOwner', 'r:bot'), F('bot.Player', 'r:player')] +
     axes('actor.Location', -9000, 9000) + axes('player.FocusLocation', -9000, 9000),
     [(f'ret+{4 * k}', 'f') for k in range(3)], title='UTdFocusHandler::GetFocusLocation', args=['&ret'], blocks={'ret': 12}, host_args=[],
     host='native:GetFocusLocation')
case('aim_penalty', 0x12BA8B0, 0x12BA8C4, 'src/core/me_ai.cpp:342', {'self': 'TdPlayerPawn', **MOVES},
     [F('self.MovementState', 'y', 0, 2)] + [F(f'move{n}.AiAimPenalty', 'f', 0, 300) for n in range(3)], [('ret', 'f')],
     title='ATdPawn::GetAIAimingPenalty', ret='f', host='native:GetAIAimingPenalty', arrays={'self.Moves': 3},
     refs={f'self.Moves[{n}]': f'move{n}' for n in range(3)})
case('target_mesh_z', 0x12B1610, 0x12B1654, 'src/core/me_parkour.cpp:249',
     {'self': 'TdPlayerPawn', 'first': 'TdSkeletalMeshComponent', 'third': 'TdSkeletalMeshComponent'},
     [F('z', 'f', -100, 100), F('force', 'b'), F('self.Mesh1p', 'r:first', choices=[1]), F('self.Mesh3p', 'r:third'),
      F('first.Translation+8', 'f', -120, 120), F('third.Translation+8', 'f', -120, 120)],
     [('self.TargetMeshTranslationZ', 'f'), ('first.Translation+8', 'f'), ('third.Translation+8', 'f')],
     title='ATdPawn::SetTargetMeshZ', args=['z', 'force'], host='native:SetTargetMeshZ', code=[(0x12BA240, 0x12BA2D2)])
NODES = {f'node{n}': 'NavigationPoint' for n in range(3)}
for count in (0, 3):
    case(f'route_distance_{count}', 0x11E9550, 0x11E970B, 'src/core/me_path.cpp:648',
         {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'goal': 'NavigationPoint', **(NODES if count else {})},
         axes('pawn.Location', -5000, 5000, far=False) + axes('goal.Location', -5000, 5000, far=False) + [F('self.MoveGoal', 'r:goal'), F('self.bCurrentRouteContainsMoves', 'b')] +
         [F(f'self.MovePoint+{4 * k}', 'f', choices=[0, 0, bits(1.), bits(-731.25), bits(2212.5)]) for k in range(3)] +
         [x for n in range(count) for x in axes(f'node{n}.Location', -5000, 5000, far=False) + [F(f'node{n}.bIsSpecialMove', 'b')]],
         [('ret', 'f'), ('self.bCurrentRouteContainsMoves', 'b')], near={'ret': .01}, title='ATdAIController::CurrentRouteDist', ret='f', host='route_distance',
         arrays={'self.RouteCache': count}, refs={'self.Pawn': 'pawn', **{f'self.RouteCache[{n}]': f'node{n}' for n in range(count)}})
case('move_flags', 0x1232680, 0x12326B5, 'src/core/me_path_fields.h:217', {'self': 'TdBotPawn'},
     [F(f'self.{k}', 'b') for k in ('bCanWalk', 'bCanFly', 'bCanSwim', 'bCanDoTakedownMoves')], [('ret', 'i')], title='ATdBotPawn::calcMoveFlags', ret='i')


# The cost of a link for a guard: with the terms of the class alone, then with the terms of his orders.
def ways(v, r):
    """Heights around the limit of 200, a pawn and a goal on the floors of the link."""
    for a in ('from', 'to', 'before', 'pawn'):
        for k in (0, 4):
            v[f'{a}.Location+{k}'] = bits(r.uniform(-3000, 3000))
    floors = [0., 0., 150., 199., 200., 201., 420., -300., r.uniform(-600, 600)]
    for key in ('from.Location+8', 'to.Location+8', 'pawn.Location+8', 'bot.PathfindingGoalPos+8'):
        v[key] = bits(r.choice(floors))
    if r.random() < .7:
        v['from.Location+8'] = v['pawn.Location+8']


def zero(m, this, args):
    return 0


def path_cast(name, *labels):
    """The engine asks if an object is of a class: yes for the objects of these labels."""
    def answer(m, this, args):
        at, = struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4, 4))
        return at if at in [m.objects[x] for x in labels] else 0
    return Stub(f'is a {name}', 0, answer)


def facing(m, this, args):
    pitch, yaw = struct.unpack('<2i', m.uc.mem_read(this, 8))
    a, b = pitch * math.pi / 32768, yaw * math.pi / 32768
    m.uc.mem_write(args[0], struct.pack('<3f', math.cos(a) * math.cos(b), math.cos(a) * math.sin(b), math.sin(a)))
    return args[0]


def orders(v, r):
    ways(v, r)
    for k in (0, 4):
        v[f'manager.LastSeenLocation+{k}'] = bits(real(v[f'to.Location+{k}']) + r.uniform(-1100, 1100))


ROUTE = {'spec': 'TdReachSpec', 'from': 'NavigationPoint', 'to': 'TdMoveNode', 'before': 'NavigationPoint', 'pawn': 'TdBotPawn',
         'bot': 'TdAIController'}
ROUTE_CASTS = {0x11EB900: path_cast('TdMoveNode', 'to'), 0xEBB600: path_cast('CoverSlotMarker'), 0x11F3660: path_cast('TdBotPawn', 'pawn'),
               0x11F1CE0: path_cast('TdAIController', 'bot', 'peer0', 'peer1')}
# Fields that decide if the link is open at all: open here, and closed by the flag of the node alone.
OPEN = [F('spec.CollisionRadius', 'i', choices=[200]), F('spec.CollisionHeight', 'i', choices=[300]), F('spec.MaxLandingVelocity', 'i', choices=[0]),
        F('to.bBlocked', 'b', choices=[0] * 9 + [1]), F('to.bBlockedForVehicles', 'b', choices=[0]), F('pawn.bCanDoTakedownMoves', 'b', choices=[1]),
        F('spec.BlockedBy', 'r:pawn', choices=[0]), F('to.bDeleteMe', 'b', choices=[0]),
        F('bot.PathLimits', 'r:pawn', choices=[0])]
OWN_COST = [F('spec.Distance', 'i', 50, 3000, far=False), F('spec.CostFor90DegTurn', 'i', choices=[0, 500, 1000]), F('spec.CostForHeightDiff', 'i', choices=[2000]),
            F('spec.CostForJumpSpecs', 'i', choices=[1000]), F('spec.reachFlags', 'i', choices=[0, 8]), F('to.Cost', 'i', 0, 900, far=False),
            F('to.SpecialMoveCost', 'i', 0, 700, far=False), F('from.previousPath', 'r:before'), *axes('bot.PathfindingGoalPos', -3000, 3000),
            *[x for a in ('from', 'to', 'before', 'pawn') for x in axes(f'{a}.Location', -3000, 3000)]]
ROUTE_REFS = {'spec.Start': 'from', 'spec.End': 'to', 'pawn.Controller': 'bot', 'pawn.myController': 'bot'}
case('path_cost_own', 0x1242770, 0x1242AB5, 'src/core/me_path.cpp:188', ROUTE, OPEN + OWN_COST, [('ret', 'i')], title='UTdReachSpec::GetDefaultCostFor',
     host='path_cost', this='spec', args=['&pawn'], host_args=[], ret='i', refs=ROUTE_REFS, code=[(0xF9F910, 0xF9FAED)], stubs=ROUTE_CASTS, shape=ways)
case('path_cost', 0x123CFF0, 0x123D566, 'src/core/me_path.cpp:188',
     {**ROUTE, 'peer0': 'TdAIController', 'peer1': 'TdAIController', 'enemy': 'TdPlayerPawn', 'manager': 'TdAIManager', 'player': 'NavigationPoint'},
     [F(x.key, x.kind, choices=[0]) if x.key == 'to.bBlocked' else x for x in OPEN] + OWN_COST +
     [F('spec.CostForDirectionSwitch', 'i', choices=[800]), F('spec.UsageCost', 'f', choices=[bits(.5), bits(2.)]), F('spec.ExposureDistanceLimit', 'f', 1000, 3000),
      F('pawn.Anchor', 'r:from'), F('pawn.AnimationWalkSpeed', 'f', 100, 200), F('pawn.VelocityMagnitude2D', 'f', 0, 500),
      F('pawn.Rotation', 'i', choices=[0]), F('pawn.Rotation+4', 'i', 0, 65535),
      F('bot.bUseSaferPaths', 'b'), F('bot.bAvoidPopulatedPaths', 'b'), F('bot.Enemy', 'r:enemy'), F('bot.EnemyDistance', 'f', 0, 3000, edges=[800]),
      F('bot.EnemyDistance2d', 'f', 0, 3000, edges=[800]), F('bot.PopulatedPathsCost', 'f', choices=[0, bits(.5), bits(3.)]),
      F('bot.MoveGoal', 'r:to'), F('from.UsageCount', 'i', choices=[2]),
      F('peer0.EnemyDistance2d', 'f', 0, 3000), F('peer1.EnemyDistance2d', 'f', 0, 3000),
      *axes('manager.LastSeenLocation', -3000, 3000), F('manager.PlayerNavigationPoint', 'r:player')],
     [('ret', 'i')], title='UTdReachSpec::CostFor', this='spec', args=['&pawn'], host_args=[], ret='i',
     refs={**ROUTE_REFS, 'bot.AIManager': 'manager', 'from.Users[0]': 'peer0', 'from.Users[1]': 'peer1', 'to.CanSeeMePoints[0]': 'player'},
     arrays={'from.Users': 2, 'to.CanSeeMePoints': 1, 'bot.OldPath': 0},
     code=[(0x1242770, 0x1242AB5), (0xF9F910, 0xF9FAED), (0xEAA4A0, 0xEAA4A7), (0xEB9DB0, 0xEB9DE6)],
     stubs={**ROUTE_CASTS, 0x1172060: Stub('facing', 1, facing)}, shape=orders)


case('breath', 0x12B5E30, 0x12B5EA5, 'src/core/audio_runtime.cpp:3492',
     {'self': 'TdPlayerPawn', 'notify': 'TdAnimNotify_CharacterSound', 'controller': 'TdPlayerController', 'cue': 'SoundCue'},
     [F('notify.TriggerType', 'y', 0, 8), F('trigger', 'i', choices=[0]), F('self.NoOfBreathingSounds', 'y', 0, 6), F('self.bDisableCharacterSounds', 'b', choices=[0, 0, 0, 1]),
      F('self.bCharacterInhaling', 'b'), F('self.bAlternateSound', 'b'), F('self.bDeleteMe', 'b', choices=[0])],
     [('self.bCharacterInhaling', 'b'), ('self.bAlternateSound', 'b')], title='ATdPawn::vf_48C (breath in or out)', args=['trigger', 1], host_args=[],
     refs={'self.Controller': 'controller', **{f'self.CharacterSoundCues[{n}]': 'cue' for n in range(16)}}, arrays={'self.CharacterSoundCues': 16}, shape=lambda v, r: v.update(trigger=v['notify.TriggerType']),
     note='the cue itself is not compared: the library has no mixer here')


for name, cls, at, end in (('mobility_player', 'TdPlayerPawn', 0x12B4870, 0x12B48B4), ('mobility', 'TdBotPawn', 0x12B3000, 0x12B3044)):
    case(name, at, end, 'src/core/me_player.cpp:225', {'self': cls}, [F('self.TaserDamageLevel', 'f', 0, 120, edges=[0, 100])], [('ret', 'f')],
         title=f'{cls}.GetMobilityMultiplier', ret='f', host='native:GetMobilityMultiplier')
case('combat_distance', 0x11E7E60, 0x11E7E6B, 'src/core/me_player.cpp:1511', {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'weapon': 'TdWeapon'},
     [F('pawn.bUseTemporaryCombatRange', 'b'), F('pawn.TemporaryCombatRange', 'f', 0, 5000), F('pawn.bForceCombatRange_Max', 'b'),
      F('pawn.ForcedCombatRange_Max', 'f', 0, 5000), F('pawn.MyWeapon', 'r:weapon'), F('pawn.Weapon', 'r:weapon', choices=[0]), F('pawn.bChaseAI', 'b'),
      F('weapon.CombatRange_Max', 'f', 0, 5000), F('weapon.CombatRange_Max_CHASE', 'f', 0, 5000)], [('ret', 'f')], title='ATdAIController::GetCombatDistance',
     ret='f', host='native:GetCombatDistance', refs={'self.myPawn': 'pawn', 'weapon.Owner': 'pawn'}, code=[(0x12362E0, 0x123633D), (0x120C890, 0x120C8BC)],
     stubs={0x11F3660: path_cast('TdBotPawn', 'pawn')}, note='a pawn with a Weapon and no MyWeapon is left out')

ANCHORS = {'self': 'TdBotPawn', 'old': 'NavigationPoint', 'node': 'NavigationPoint', 'other': 'TdBotPawn'}
case('set_anchor', 0x1232810, 0x123282D, 'src/core/me_navigation.cpp:242', ANCHORS,
     [F('now', 'f', choices=[0]), F('self.Controller', 'r:other', choices=[0]), F('node.NetworkID', 'i', -1, 9), F('self.Anchor', 'r:old'), F('old.AnchoredPawn', 'r:self')],
     [('self.LastAnchorNetworkId', 'i'), ('self.LastAnchor', 'r:node'), ('self.LastValidAnchorTime', 'f'), ('node.AnchoredPawn', 'r:self'),
      ('old.AnchoredPawn', 'r:self'), ('old.LastAnchoredPawnTime', 'f'), ('self.Anchor', 'r:old')], title='ATdBotPawn::SetAnchor', args=['&node'],
     host='set_anchor', host_args=[], code=[(0xF2E0D0, 0xF2E159)], stubs={0xB83190: Stub('time', 0, lambda m, this, args: real(m.log['values']['now']), 'f')},
     globals={0x1FFBCA4: 0}, note='the pawn has no controller, the clock is at 0')
CROUCH = [F('animation.AnimationState', 'y', 0, 3), F('self.myAnimationController', 'r:animation', choices=[1])]
CROUCHING = dict(refs={'animation.AiPawn': 'self'}, stubs={0x12B1760: Stub('no custom animation', 1, zero)})
case('crouching', 0x1232F80, 0x1232FB4, 'src/core/me_sp01.cpp:2283', {'self': 'TdBotPawn', 'animation': 'TdAIAnimationController'}, CROUCH, [('ret', 'b')],
     title='ATdBotPawn::IsCrouching', ret='b', host='native:IsCrouching', code=[(0x120CF90, 0x120CF9D), (0x120D170, 0x120D1CA)], **CROUCHING)
case('viewpoint', 0x12333A0, 0x123345F, 'src/core/me_sp01.cpp:600', {'self': 'TdBotPawn', 'bot': 'TdAIController', 'animation': 'TdAIAnimationController'},
     [*axes('self.Location', -9000, 9000), F('crouched', 'b'), F('self.myController', 'r:bot'), F('bot.IsInCover', 'b', choices=[0]), *CROUCH],
     [(f'ret+{4 * k}', 'f') for k in range(3)], title='ATdBotPawn::GetViewpointLocation', args=['&ret', 'crouched'], blocks={'ret': 12}, host_args=['crouched'],
     host='native:GetViewpointLocation', code=[(0x1232F80, 0x1232FB4), (0x120CF90, 0x120CF9D), (0x120D170, 0x120D1CA)], note='out of cover, no custom animation',
     **CROUCHING)


# The eyes and the gun of a guard.
def logged(name, answer=None, args=0):
    """A script function, called: counted, and answered from the input `answer`."""
    def run(m, this, args):
        m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
        return m.log['values'][answer] if answer else 0
    return Stub(name, args, run)


for name, at, field in (('min_keep_firing', 0x120C830, 'MinKeepFiringTime'), ('max_keep_firing', 0x120C860, 'MaxKeepFiringTime')):
    case(name, at, at + 0x2C, 'src/core/me_ai.cpp:188', {'self': 'TdWeapon', 'pawn': 'TdBotPawn'},
         [F('pawn.bChaseAI', 'b'), F(f'self.{field}', 'f', 0, 9), F(f'self.{field}_CHASE', 'f', 0, 9), F('self.Owner', 'r:pawn')], [('ret', 'f')],
         title=f'ATdWeapon::Get{field}', ret='f', host=f'native:Get{field}', stubs={0x11F3660: path_cast('TdBotPawn', 'pawn')})
case('max_offset', 0x12525C0, 0x125260B, 'src/core/me_ai.cpp:327', {'self': 'TdAimBot', 'bot': 'TdAIController', 'pawn': 'TdBotPawn', 'template': 'AITemplate'},
     [F('pawn.FiringRange', 'y', 0, 3)] + axes('template.HorizontalOffset_Max', 0, 900), [('ret', 'f')], title='UTdAimBotBase::GetMaxOffset', ret='f',
     host='native:GetMaxOffset', outer={'self': 'bot'}, refs={'bot.myPawn': 'pawn', 'bot.myTemplate': 'template'}, code=[(0x1233480, 0x1233487)])
PEERS = {f'bot{n}': 'TdAIController' for n in range(5)}
case('closest_friend', 0x11EAD00, 0x11EAF2F, 'src/core/me_ai.cpp:49',
     {'self': 'TdAIController', 'manager': 'TdAIManager', 'pawn': 'TdBotPawn', **PEERS, **{f'pawn{n}': 'TdBotPawn' for n in range(5)}},
     [F('self.Pawn', 'r:pawn', choices=[1] * 9 + [0]), *[x for n in ('', *range(5)) for x in axes(f'pawn{n}.Location', -5000, 5000)]] +
     [F(f'bot{n}.Pawn', f'r:pawn{n}') for n in range(5)], [('ret', 'b')] + [(f'ret=bot{n}', 'b') for n in range(5)], title='ATdAIController::ClosestFriend', ret='i',
     host='native:ClosestFriend', arrays={'manager.AIControllers': 6},
     refs={'self.AIManager': 'manager', 'manager.AIControllers[2]': 'self', **{f'manager.AIControllers[{k}]': f'bot{n}' for n, k in enumerate((0, 1, 3, 4, 5))}})
SIGHT = [F('self.EnemyVisible', 'b'), F('self.FireWeapon', 'b'), F('self.WantedFocus', 'y', 0, 4, choices=[2, 2, 2, 0, 1, 3]), F('self.IsInCover', 'b'),
         F('self.EnemyNotVisibleTimeStamp', 'f', -4, .5), F('template.SuppressionTime', 'f', 0, 6), F('latent', 'i', choices=[0, 501, 503, 7]),
         F('pawn.CurrentWalkingState', 'y', 0, 5), F('info.TimeSeconds', 'f', choices=[0]), *axes('self.LastActuallySeenLocation', -3000, 3000, edges=[0])]
GUARD = {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'template': 'AITemplate', 'info': 'WorldInfo'}
GUARD_REFS = {'self.myPawn': 'pawn', 'self.Pawn': 'pawn', 'self.myTemplate': 'template', 'self.WorldInfo': 'info'}
LATENT = {0xFA3780: Stub('InLatentExecution', 1, lambda m, this, args: int(args[0] == m.log['values']['latent']))}


def nowhere(v, r):
    if r.random() < .1:
        for k in (0, 4, 8):
            v[f'self.LastActuallySeenLocation+{k}'] = 0
    if r.random() < .5:
        v.update({'self.EnemyVisible': 0, 'self.FireWeapon': 1, 'self.WantedFocus': 2, 'self.IsInCover': 0})


case('suppression', 0x11E9F80, 0x11EA062, 'src/core/me_ai.cpp:256', GUARD, SIGHT, [('ret', 'b')], title='ATdAIController::OkToLaySuppressionFire', ret='b',
     host='suppression', host_args=[], refs=GUARD_REFS, stubs=LATENT, shape=nowhere, note='the clock of the level is at 0')
case('fire_condition', 0x11EA200, 0x11EA642, 'src/core/me_ai.cpp:474', {**GUARD, 'weapon': 'TdWeapon', 'manager': 'TdAIManager', 'animation': 'TdAIAnimationController'},
     SIGHT + axes('pawn.Location', -3000, 3000) + [F('pawn.Rotation', 'i', choices=[0]), F('pawn.Rotation+4', 'i', -32768, 32767),
      F('self.bForceFire', 'b', choices=[0] * 7 + [1]), F('template.CanUseSuppressionFire', 'b'), F('template.CosHalfAttackAngle', 'f', 0, 1), F('self.EnemyDot', 'f', -1, 1),
      F('pawn.Weapon', 'r:weapon', choices=[1, 1, 1, 0]), F('weapon.WeaponRange', 'f', 500, 9000), F('self.EnemyDistance', 'f', 0, 6000), F('self.KeepFiringTime', 'f', 0, 4),
      F('self.CheckedBlockingPawnTimeStamp', 'f', -1.5, 0), F('self.BlockingPawn', 'r:pawn'), F('pawn.bCanFire', 'b'), F('pawn.bWantsToFire', 'b'),
      F('animation.AnimationState', 'y', 0, 2), F('self.bFirstShot', 'b'), F('answer.AllowFire', 'i', choices=[0, 1, 1]),
      *[F(f'self.{k}', 'b') for k in ('bIsOkToFire', 'bCanFireFromHere', 'bIsWithinAttackAngle', 'bHasLineOfFire', 'bIsWithinFiringDistance')]],
     [(f'self.{k}', 'b') for k in ('bFirstShot', 'bIsOkToFire', 'bCanFireFromHere', 'bIsWithinAttackAngle', 'bHasLineOfFire', 'bIsWithinFiringDistance')] +
     [('self.BlockingPawn', 'r:pawn'), ('self.CheckedBlockingPawnTimeStamp', 'f')] + [(f'event.{k}', 'i') for k in ('AllowFire', 'FireWhenReady', 'CeaseFire')],
     title='ATdAIController::CheckFireCondition', host='fire_condition', host_args=[], refs={**GUARD_REFS, 'self.AIManager': 'manager', 'pawn.myAnimationController': 'animation',
     'animation.AiPawn': 'pawn', 'manager.AIControllers[0]': 'self', 'manager.WorldInfo': 'info'}, arrays={'manager.AIControllers': 1}, shape=nowhere,
     code=[(0x11E9F80, 0x11EA062), (0x11E7F60, 0x11E7F88), (0x120CF90, 0x120CF9D), (0x120D170, 0x120D1CA), (0x1246E00, 0x12474AE)],
     stubs={**LATENT, 0x1172060: Stub('facing', 1, facing), 0x12B1760: Stub('no custom animation', 1, zero), 0x11E7850: logged('AllowFire', 'answer.AllowFire'),
            0x11E7770: logged('FireWhenReady'), **EVENTS, 0xB8E5D0: Stub('run a script function', 3, fire_event)}, globals={0x20554D8: 0x1001, 0x20554DC: 0}, note='alone in his squad; the clock of the level is at 0')


def sight_ray(m, this, args):
    result, source, end, start, flags, extent, light = args
    n = m.log['rays'] = m.log.get('rays', 0) + 1
    for k, x in enumerate((*vector(m, start), *vector(m, end))):
        m.log[f'ray{n - 1}+{4 * k}'] = x
    m.log['flags'] = flags
    if source != m.objects['self'] or light or any(vector(m, extent)):
        raise BenchFailure('another kind of ray')
    m.uc.mem_write(result + 4, struct.pack('<I', m.objects['wall'] if m.log['values'][f'wall{n - 1}'] else 0))
    return 0


def body_box(m, this, args):
    h = real(m.log['values']['cylinder.CollisionHeight'])
    m.uc.mem_write(args[0], struct.pack('<6f', -30, -30, -h, 30, 30, h))
    return args[0]


def seen_from(v, r):
    d = r.choice((30, 60, 300, 1500, 2100, 6000))
    for k in range(3):
        at = real(v[f'player.Location+{4 * k}'])
        v[f'from+{4 * k}'] = bits(at + r.uniform(-d, d) / 1.6)
        v[f'manager.PlayerViewpointLocation+{4 * k}'] = bits(at + r.uniform(-20, 20))


def in_line(v, r):
    """Colleagues close to the line of the shot, before and behind him."""
    a, b = r.uniform(-math.pi, math.pi), r.uniform(-.6, .6)
    d = (math.cos(a) * math.cos(b), math.sin(a) * math.cos(b), math.sin(b))
    for k in range(3):
        v[f'self.EnemyDir+{4 * k}'] = bits(d[k])
    eye = 'pawn.ViewPointLocation_Crouching' if v['crouch'] else 'pawn.ViewPointLocation'
    for k in range(3):
        v[f'pawn.Location+{4 * k}'] = bits(real(v[f'{eye}+{4 * k}']) - (50 if k == 2 else 0))
    for n in range(2):
        t, side = r.uniform(-200, 2500), r.choice((20, 60, 120, 400))
        for k in range(3):
            at = real(v[f'{eye}+{4 * k}']) + t * d[k] + r.uniform(-side, side) + (25 if k == 2 else 0)
            v[f'pawn{n}.ViewPointLocation+{4 * k}'] = bits(at)
            v[f'pawn{n}.Location+{4 * k}'] = bits(at - (50 if k == 2 else 0))


for name, me, other in (('blocking_pawn', 'TdAIController', 'TdAIController'), ('blocking_pawn_riot', 'TdAIController', 'TdAI_Riot'), ('blocking_pawn_squad', 'TdAI_Riot', 'TdAI_Riot')):
    case(name, 0x1246E00, 0x12474AE, 'src/core/me_ai.cpp:275',
         {'self': me, 'manager': 'TdAIManager', 'pawn': 'TdBotPawn', 'weapon': 'TdWeapon', 'info': 'WorldInfo', 'bot0': other, 'bot1': 'TdAIController', 'pawn0': 'TdBotPawn', 'pawn1': 'TdBotPawn'},
         [F('crouch', 'b'), F('update', 'b'), F('info.TimeSeconds', 'f', choices=[0]), F('weapon.WeaponRange', 'f', 500, 5000, far=False), F('self.EnemyDistance', 'f', 200, 4000, far=False),
          F('self.CurrentAimDispersion', 'f', 0, 200), F('self.MaxDistFromLineToBlock', 'i', 20, 90), F('self.LineOfFireMoveDir', 'y', 0, 2), *axes('self.EnemyDir', -1, 1),
          *[x for f in ('Location', 'ViewPointLocation', 'ViewPointLocation_Crouching') for x in axes(f'pawn.{f}', -2000, 2000, far=False)],
          *[x for n in range(2) for f in ('Location', 'ViewPointLocation') for x in axes(f'pawn{n}.{f}', -2000, 2000, far=False)],
          *[F(f'pawn{n}.Health', 'i', choices=[100, 100, 100, 0]) for n in range(2)], *[F(f'bot{n}.Pawn', f'r:pawn{n}', choices=[1, 1, 1, 0]) for n in range(2)]],
         [('ret', 'b'), ('ret=pawn0', 'b'), ('ret=pawn1', 'b'), ('self.LineOfFireMoveDir', 'y'), ('self.CheckedBlockingPawnTimeStamp', 'f')], title='ATdAIManager::vf_318, a colleague in the line of fire', this='manager',
         args=['&self', 'crouch', 'update'], ret='b', host='native:manager.GetBlockingPawn', host_args=['&self', 'crouch', 'update'], shape=in_line, arrays={'manager.AIControllers': 3},
         refs={'manager.AIControllers[0]': 'bot0', 'manager.AIControllers[1]': 'self', 'manager.AIControllers[2]': 'bot1', 'manager.WorldInfo': 'info', 'self.Pawn': 'pawn', 'self.myPawn': 'pawn',
               'pawn.Weapon': 'weapon', 'bot0.myPawn': 'pawn0', 'bot1.myPawn': 'pawn1'},
         code=[(0x409400, 0x409426)], stubs={0x1117920: Stub('a name', 3, zero), 0x119D1B0: Stub('the class', 0, zero), 0x119D360: Stub('the class', 0, zero),
                                              0x408930: Stub('is a riot policeman', 1, lambda m, this, args, riot=(me, other): int(m.objects['self'] == this and 'Riot' in riot[0] or m.objects['bot0'] == this and 'Riot' in riot[1]))})

def two_cylinders(m, this, args):
    """The box of the two cylinders of a body, of which one may not collide; around the origin, as ours counts it."""
    v = m.log['values']
    on = [c for c in ('cylinder', 'outer') if v[f'{c}.CollideActors']]
    ends = [[f32(real(v[f'{c}.Translation+{4 * k}']) + side * real(v[f'{c}.' + ('CollisionHeight' if k == 2 else 'CollisionRadius')])) for c in on] for side in (-1, 1) for k in range(3)]
    m.uc.mem_write(args[0], struct.pack('<6f', *map(min, ends[:3]), *map(max, ends[3:])))
    return args[0]


def looked_at(v, r):
    d = r.choice((30, 60, 300, 1500, 3000, 6000, 9000))
    for k in range(3):
        at = real(v[f'player.Location+{4 * k}']) + r.uniform(-d, d) / 1.6
        v[f'from+{4 * k}'] = bits(at)
        v[f'pawn.Location+{4 * k}'] = bits(at)


for name, place in (('pilot_sight', 0), ('sight_from_a_place', '&from')):
    case(name, 0xFA8A90, 0xFA9199, 'src/core/me_ai.cpp:me_line_of_sight',
         {'self': 'TdAI_HeliController', 'pawn': 'TdVehicle_Helicopter', 'player': 'TdPlayerPawn', 'cylinder': 'CylinderComponent', 'outer': 'CylinderComponent', 'wall': 'Actor'},
         [*axes('from', -5000, 5000, far=False), *axes('player.Location', -5000, 5000, far=False), *axes('pawn.Location', -5000, 5000, far=False), F('self.Enemy', 'r:player'), F('self.bIsPlayer', 'b'),
          F('pawn.BaseEyeHeight', 'f', -100, 100, far=False), F('player.BaseEyeHeight', 'f', -100, 100, far=False), F('outer.CollideActors', 'b'), F('cylinder.CollideActors', 'b', choices=[1]), *[F(f'{c}.Translation+{4 * k}', 'f', choices=xs) for c, xs in (('cylinder', [0]), ('outer', [0, 0, bits(-7.25)])) for k in range(3)],
          *[F(f'{c}.{f}', 'f', choices=[bits(x) for x in xs]) for c, f, xs in (('cylinder', 'CollisionRadius', (30., 28.7)), ('cylinder', 'CollisionHeight', (90., 48.3)), ('outer', 'CollisionRadius', (45.,)), ('outer', 'CollisionHeight', (90., 48.3)))],
          *[F(f'wall{n}', 'i', choices=[0, 1, 1, 1]) for n in range(4)]],
         [('ret', 'b'), ('rays', 'i'), ('flags', 'i')] + [(f'ray{n}+{4 * k}', 'f') for n in range(4) for k in range(6)], title='AController::LineOfSightTo, ' + ('from a given place' if place else 'the look of the pilot of the helicopter'),
         args=['&player', 0, place, 0], ret='b', host_args=[], blocks={'from': 12}, readable=['from'], shape=looked_at, arrays={'player.Components': 2},
         code=[(0xB8EC40, 0xB8EC61), (0xB99640, 0xB99643), (0xFA3C20, 0xFA3C2D), (0xF36D80, 0xF36DD7), (0xB965E0, 0xB96655)],
         refs={'self.Pawn': 'pawn', 'player.CollisionComponent': 'cylinder', 'player.CylinderComponent': 'cylinder', 'player.Components[0]': 'cylinder', 'player.Components[1]': 'outer'}, globals={0x1FFBCA4: 0},
         stubs={0xC14910: Stub('ray', 7, sight_ray), 0xB938B0: Stub('box', 2, two_cylinders), 0xB976C0: Stub('nothing', 1, zero), 0xB92990: Stub('a collision component', 0, path_cast('', 'cylinder').answer)},
         note='the walls are inputs: which one a ray hits is not compared; the box of the body is that of its cylinders, without its mesh')

def she_is_seen(m, this, args):
    """TdAI_HeliController.SeePlayer, the script: Enemy = Seen."""
    m.uc.mem_write(this + 0x2A0, struct.pack('<I', args[0]))


case('pilot_tick', 0x12300D0, 0x1230151, 'src/core/me_ai.cpp:me_tick_pilot_sight', {'self': 'TdAI_HeliController', 'pawn': 'TdVehicle_Helicopter', 'player': 'TdPlayerPawn'},
     [F('self.Player', 'r:player', choices=[0, 1, 1, 1, 1]), F('self.Enemy', 'r:player'), F('seen', 'i', choices=[0, 1]), *[F(f'{k}.bDeleteMe', 'b', choices=[0]) for k in ('player', 'pawn')]], [('self.Enemy', 'r')], title='ATdAI_HeliController::vf_350, the look of the pilot on every tick', args=[0], host_args=[],
     refs={'self.Pawn': 'pawn'}, stubs={0xFA8A90: Stub('can he see her', 4, lambda m, this, args: m.log['values']['seen']), 0x446A20: Stub('is the event handled', 2, lambda m, this, args: 1),
                                        0xFA4730: Stub('EnemyNotVisible, empty in the scripts', 0, zero), 0xFA47E0: Stub('SeePlayer', 1, she_is_seen)}, note='the look itself is pilot_sight. The script of SeePlayer is Enemy = Seen on both sides')

case('sight', 0x11EBAA0, 0x11EC190, 'src/core/me_ai.cpp:201',
     {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'player': 'TdPlayerPawn', 'manager': 'TdAIManager', 'cylinder': 'CylinderComponent', 'wall': 'Actor'},
     [*axes('from', -5000, 5000, far=False), *axes('player.Location', -5000, 5000, far=False), *axes('manager.PlayerViewpointLocation', -5000, 5000, far=False),
      F('self.PlayerLookAtOffsetZ', 'f', -30, 30, far=False), F('self.Enemy', 'r:player'), F('cylinder.CollisionHeight', 'f', choices=[bits(90.)]),
      F('cylinder.CollisionRadius', 'f', choices=[bits(30.)]), F('self.bIsPlayer', 'b', choices=[0]), *[F(f'wall{n}', 'i', choices=[0, 1, 1, 1]) for n in range(4)]],
     [('ret', 'b'), ('rays', 'i'), ('flags', 'i')] + [(f'ray{n}+{4 * k}', 'f') for n in range(4) for k in range(6)], title='ATdAIController::vf_348, can he see the player',
     args=['&player', 0, '&from', 0], ret='b', host_args=[], blocks={'from': 12}, readable=['from'], shape=seen_from, code=[(0xB8EC40, 0xB8EC61), (0xB99640, 0xB99643)],
     refs={'self.myPawn': 'pawn', 'self.Pawn': 'pawn', 'self.AIManager': 'manager', 'player.CollisionComponent': 'cylinder'}, globals={0x1FFBCA4: 0},
     stubs={0xC14910: Stub('ray', 7, sight_ray), 0xB938B0: Stub('box', 2, body_box), 0xB976C0: Stub('nothing', 1, zero), 0xB92990: Stub('a collision component', 0, path_cast('', 'cylinder').answer)},
     note='the walls are inputs: which one a ray hits is not compared')


def near_points(v, r):
    for a in ('pawn', *(f'node{n}' for n in range(4))):
        for k in (0, 4):
            v[f'{a}.Location+{k}'] = bits(r.uniform(-2000, 2000))


SPOTS = {f'node{n}': c for n, c in enumerate(('NavigationPoint', 'PathNode', 'NavigationPoint', 'CoverSlotMarker'))}
case('firing_position', 0x11EC190, 0x11EC348, 'src/core/me_ai.cpp:197',
     {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'manager': 'TdAIManager', 'spot': 'NavigationPoint', **SPOTS, 'bot0': 'TdAIController', 'bot1': 'TdAIController'},
     [F('network', 'i', 0, 7), F('self.PathNetworkMask', 'i', choices=[0, 1, 3, 0xFFFFFFFF]), F('manager.PlayerNavigationPoint', 'r:spot', choices=[1] * 9 + [0]), F('self.PathLimits', 'r:spot', choices=[0]),
      F('pawn.bCanFly', 'b'), *axes('pawn.Location', -2000, 2000), F('bot0.GoodFiringPosition', 'r:node0'), F('bot1.GoodFiringPosition', 'r:node1'), F('self.GoodFiringPosition', 'r:node2')] +
     [x for n in range(4) for x in axes(f'node{n}.Location', -2000, 2000) + [F(f'node{n}.NetworkID', 'i', 0, 3), F(f'node{n}.bBlocked', 'b', choices=[0, 0, 0, 1]),
      F(f'node{n}.bFlyingPreferred', 'b', choices=[0, 0, 0, 1]), F(f'node{n}.bBlockedForVehicles', 'b'), F(f'node{n}.bDeleteMe', 'b', choices=[0])]],
     [(f'ret=node{n}', 'b') for n in range(4)], title='ATdAIController::FindGoodFiringPosition', args=['network', 0], ret='i', host='native:FindGoodFiringPosition', host_args=['network', '0'],
     shape=near_points, arrays={'manager.AIControllers': 3, 'spot.CanSeeMePoints': 4},
     refs={'self.Pawn': 'pawn', 'self.AIManager': 'manager', 'manager.AIControllers[0]': 'bot0', 'manager.AIControllers[1]': 'self', 'manager.AIControllers[2]': 'bot1',
           **{f'spot.CanSeeMePoints[{n}]': f'node{n}' for n in range(4)}},
     code=[(0x11E9150, 0x11E91F0), (0xEAEC30, 0xEAEC99)], globals={0x1FFD9B8: 1, 0x1FFBE5C: 2},
     stubs={0x5AFE50: path_cast('CoverLink'), 0x408930: Stub('is a', 1, lambda m, this, args: int(args[0] == 1 and this == m.objects['node3']))}, note='no filter of class')


def flyby(m, this, args):
    m.log['played'] = 1
    for k, x in enumerate(vector(m, args[4])):
        m.log[f'at+{4 * k}'] = x
    return 0


def past_him(v, r):
    a, b = r.uniform(-math.pi, math.pi), r.uniform(-.4, .4)
    d = (math.cos(a) * math.cos(b), math.sin(a) * math.cos(b), math.sin(b))
    length, t, side = r.choice((60, 149, 151, 900, 3000)), r.uniform(0, 3000), r.choice((20, 150, 400))
    for k in range(3):
        start = real(v[f'start+{4 * k}'])
        eye = start + t * d[k] + r.uniform(-side, side)
        v[f'end+{4 * k}'] = bits(start + length * d[k])
        v[f'manager.PlayerViewpointLocation+{4 * k}'] = bits(eye)
        v[f'player.Location+{4 * k}'] = bits(eye - (60 if k == 2 else 0))


case('proximity_shots', 0x1232FE0, 0x12331FA, 'src/core/me_ai.cpp:442',
     {'self': 'TdBotPawn', 'bot': 'TdAIController', 'enemy': 'TdPlayerPawn', 'player': 'TdPlayerPawn', 'manager': 'TdAIManager', 'weapon': 'TdWeapon', 'cue': 'SoundCue', 'info': 'WorldInfo'},
     [*axes('start', -3000, 3000, far=False), *axes('end', -3000, 3000, far=False), *axes('player.Location', -3000, 3000, far=False), *axes('manager.PlayerViewpointLocation', -3000, 3000, far=False),
      F('self.myController', 'r:bot'), F('bot.Enemy', 'r:enemy'), F('self.MyWeapon', 'r:weapon'), F('weapon.bPlayFlyBys', 'b', choices=[1, 1, 1, 0]), F('player.LastFlybyStamp', 'f', -3, .3),
      F('info.TimeSeconds', 'f', choices=[0]), F('self.bulletFlyby', 'r:cue', choices=[1])],
     [('player.LastFlybyStamp', 'f')], title='ATdBotPawn::CheckForProximityShots', args=[*(f'{a}+{4 * k}' for a in ('start', 'end') for k in range(3))], host='native:CheckForProximityShots',
     shape=past_him, refs={'bot.Player': 'player', 'bot.myEnemy': 'player', 'bot.AIManager': 'manager', 'self.WorldInfo': 'info'}, globals={0x1FFBCA4: 0},
     stubs={0xB83190: Stub('time', 0, zero, 'f'), 0x421670: Stub('random', 0, lambda m, this, args: .5, 'f'), 0xEF81A0: Stub('play', 7, flyby)},
     note='the random draw is one half on both sides; the sound itself is not compared')


# The nodes under a guard.
case('update_anchor', 0x11E7EC0, 0x11E7EFD, 'src/core/me_sp01.cpp:328', {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'node': 'NavigationPoint'},
     [F('self.scriptingActivated', 'b', choices=[0, 0, 0, 1]), F('pawn.Anchor', 'r:node', choices=[0, 0, 1]), F('pawn.MovementState', 'y', 0, 90, choices=[1, 1, 0, 2, 20])],
     [('event.SetBestAnchor', 'i'), ('event.NoReachableAnchor', 'i')], title='ATdAIController::UpdateAnchor', host='native:UpdateAnchor',
     refs={'self.Pawn': 'pawn', 'self.myPawn': 'pawn'}, stubs={0x11E7F00: logged('SetBestAnchor'), 0x11E7890: logged('NoReachableAnchor')})


def wide_search(m, this, args):
    m.log['event.search'] = m.log.get('event.search', 0) + 1
    m.log['width'], = struct.unpack('<I', m.uc.mem_read(m.objects['cylinder'] + 0x1C0, 4))


def resize(m, this, args):
    m.uc.mem_write(m.objects['cylinder'] + 0x1BC, struct.pack('<2I', args[1], args[0]))
    return 0


case('riot_anchor', 0x11E8040, 0x11E80C6, 'src/core/me_sp01.cpp:334', {'self': 'TdAI_Riot', 'pawn': 'TdBotPawn', 'cylinder': 'CylinderComponent', 'client': 'TdAI_Riot'},
     [F('self.IAmShieldMaster', 'b', choices=[1, 1, 1, 0]), F('self.FormationCollisionRadius', 'f', 30, 300), F('cylinder.CollisionRadius', 'f', 10, 60), F('cylinder.CollisionHeight', 'f', 40, 100),
      *[F(f'self.Clients[{n}]', 'r:client') for n in range(5)]], [('event.search', 'i'), ('width', 'f'), ('cylinder.CollisionRadius', 'f')], title='ATdAI_Riot::SetBestAnchor',
     host='native:SetBestAnchor', arrays={'self.Clients': 5}, refs={'self.Pawn': 'pawn', 'self.myPawn': 'pawn', 'pawn.CollisionComponent': 'cylinder', 'pawn.CylinderComponent': 'cylinder'}, code=[(0x11EAF30, 0x11EAF4B)],
     stubs={0x11E7F00: Stub('search', 0, wide_search), 0xB9ADA0: Stub('set the size', 2, resize)}, note='the search of the node itself is not compared')
NODES = {'near': 'PathNode', 'far': 'NavigationPoint', 'jump': 'TdMoveNode', 'start': 'TdPlaceableCheckpoint'}
IN_ROW = [*NODES, None]


def scattered(v, r):
    for name in ('pawn', *NODES):
        if r.random() < .3: v[f'{name}.Location+8'] = bits(0.)


case('nearest_anchor', 0x11EAC10, 0x11EACFF, 'src/core/me_navigation.cpp:581', {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'level': 'WorldInfo', **NODES},
     [*[x for n in ('pawn', *NODES) for x in axes(f'{n}.Location', -5000, 5000)], F('pawn.LastAnchorNetworkId', 'i', 0, 7, choices=[0, 0, 1, 2, 5]), F('self.PathNetworkMask', 'i', choices=[0xFFFFFFFF, 0xFFFFFFFF, 0, 1, 3]),
      F('pawn.bCanFly', 'b'), F('jump.bIsSkippable', 'b'), *[F(f'{n}.{f}', x) for n in NODES for f, x in (('bBlocked', 'b'), ('bFlyingPreferred', 'b'))],
      *[F(f'{n}.NetworkID', 'i', 0, 7) for n in NODES], F('start.nextNavigationPoint', 'r:near', choices=[0])],
     [(f'ret=' + n, 'b') for n in NODES], title='ATdAIController::GetNearestAnchor', ret='i', host='native:GetNearestAnchor', code=[(0xEAEC30, 0xEAEC99), (0x1239F60, 0x1239F6F), (0x11BDB30, 0x11BDB40)], shape=scattered,
     refs={'self.Pawn': 'pawn', 'self.myPawn': 'pawn', 'level.NavigationPointList': 'near', **{f'{a}.nextNavigationPoint': b for a, b in zip(IN_ROW, IN_ROW[1:]) if b}},
     globals={0x1FFBE5C: 1, 0x1FFBCA4: 0}, stubs={0xB822C0: Stub('the level', 0, lambda m, this, args: m.objects['level']), 0x408930: Stub('is a vehicle', 1, zero)})


# What a guard may shoot from, where he looks, which volumes stop him.
case('combat_distances', 0x11EAA60, 0x11EAB56, 'src/core/me_player.cpp:1397', {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'weapon': 'TdWeapon'},
     [F('self.CurrentAdvanceAction', 'y', 0, 4), F('self.AggressionLevel', 'y', 0, 3), F('pawn.bIsWalking', 'b'), F('pawn.bUseTemporaryCombatRange', 'b', choices=[0, 0, 1]),
      F('pawn.TemporaryCombatRange', 'f', 0, 5000), F('pawn.bForceCombatRange_Max', 'b'), F('pawn.ForcedCombatRange_Max', 'f', 0, 5000), F('pawn.bForceCombatRange_Preferred', 'b'),
      F('pawn.ForcedCombatRange_Preferred', 'f', 0, 5000), F('pawn.MyWeapon', 'r:weapon'), F('pawn.Weapon', 'r:weapon', choices=[0]), F('pawn.bChaseAI', 'b'),
      *[F(f'weapon.CombatRange_{k}{c}', 'f', 0, 5000) for k in ('Max', 'Preferred') for c in ('', '_CHASE')]],
     [(f'self.f{k}CombatDistance', 'f') for k in ('Min', 'Max', 'Preferred')], title='ATdAIController::UpdateCombatDistances', host='native:UpdateCombatDistances',
     refs={'self.myPawn': 'pawn', 'weapon.Owner': 'pawn'}, code=[(0x11E7E60, 0x11E7E6B), (0x12362E0, 0x123633D), (0x1236890, 0x12368E8), (0x120C890, 0x120C8EC)],
     stubs={0x11F3660: path_cast('TdBotPawn', 'pawn')})
case('bot_sight', 0x11EAB60, 0x11EAC01, 'src/core/me_ai.cpp:606', {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'player': 'TdPlayerPawn', 'manager': 'TdAIManager', 'other': 'TdAIController'},
     [F('self.Player', 'r:player', choices=[1, 1, 1, 0]), F('self.Enemy', 'r:player'), F('wall', 'i', choices=[0, 1]), F('manager.UpdateVisibilityIndex', 'i', 0, 4, choices=[0, 1, 1, 1, 2, 3, 9, 0xFFFFFFFF]),
      F('self.Role', 'y', choices=[3]), F('player.bDeleteMe', 'b', choices=[0]), F('pawn.bDeleteMe', 'b', choices=[0]), F('pawn.Health', 'i', choices=[100]), *axes('player.Location', 5000, 9000, far=False)],
     [('event.SeePlayer', 'i'), ('event.EnemyNotVisible', 'i'), ('manager.UpdateVisibilityIndex', 'i')], title='ATdAIController::vf_350, his turn to look for her', args=[0], host_args=[],
     arrays={'manager.AIControllers': 3}, refs={'self.AIManager': 'manager', 'self.myPawn': 'pawn', 'self.Pawn': 'pawn', 'manager.AIControllers[0]': 'other', 'manager.AIControllers[1]': 'self', 'manager.AIControllers[2]': 'other'},
     code=[(0x12474B0, 0x12474F1)], stubs={0x11EBAA0: Stub('can he see her', 4, lambda m, this, args: int(not m.log['values']['wall'])), 0x446A20: Stub('is the event handled', 2, lambda m, this, args: 1),
                                          0xFA4730: logged('EnemyNotVisible'), 0xFA47E0: Stub('SeePlayer', 1, logged('SeePlayer').answer)})
for name, source, cls in (('pawn_blocking_bot', 'TdBotPawn', 0x205635C), ('pawn_blocking_player', 'TdPlayerPawn', 0), ('pawn_blocking_scout', 'TdScout', 0x20563A8), ('pawn_blocking_nobody', None, 0)):
    case(name, 0x122D1B0, 0x122D268, 'src/core/actor_collision.cpp:884', {'self': 'TdAIPawnBlockingVolume', **({'source': source} if source else {})},
         [F('flags', 'i', choices=[0, 0x1020DE, 0x2286, 0xA2286])] + ([F('source.Health', 'i', choices=[100, 1, 0, 0xFFFFFFFF]), F('source.MovementState', 'y', 0, 90, choices=[77, 77, 1, 2, 76, 78]),
          F('source.bIgnoreAIPawnBlockingVolumes', 'b', choices=[0, 0, 1])] if source == 'TdBotPawn' else []), [('ret', 'b')], title='ATdAIPawnBlockingVolume::vf_19C, against ' + str(source), ret='b',
         args=[0, '&source' if source else 0, 'flags'], host='volume_trace', host_args=[], classes={'source': cls} if source else {}, code=[(0x1233460, 0x1233479)],
         globals={va: 1 for va in (0x205635C, 0x20563A8) if va != cls}, stubs={0x408930: Stub('is a policeman', 1, lambda m, this, args, yes=source == 'TdBotPawn': int(yes)), 0x11F3660: path_cast('TdPawn', 'source')})
for name, source, cls in (('keep_moving_bot', 'TdBotPawn', 0x205635C), ('keep_moving_player', 'TdPlayerPawn', 0), ('keep_moving_nobody', None, 0)):
    case(name, 0x122D130, 0x122D1AD, 'src/core/actor_collision.cpp:891', {'self': 'TdAIKeepMovingVolume', **({'source': source} if source else {})}, [F('flags', 'i', choices=[0, 0x1020DE, 0x2286, 0xA2286])],
         [('ret', 'b')], title='ATdAIKeepMovingVolume::vf_19C, against ' + str(source), ret='b', args=[0, '&source' if source else 0, 'flags'], host='volume_trace', host_args=[],
         classes={'source': cls} if source else {}, globals={} if cls else {0x205635C: 1}, stubs={0xB92340: Stub('the flags of the trace', 3, lambda m, this, args: 1)}, note='the flags of the trace are not compared')
case('td_set_rotation', 0x1232EE0, 0x1232F3F, 'src/core/me_sp01.cpp:659', {'self': 'TdBotPawn'}, [F(f'to+{4 * k}', 'i', 0, 65535) for k in range(3)],
     [(f'self.DirectionOfMovement+{4 * k}', 'f') for k in range(3)] + [('self.CurrentRotationSpeed', 'i')] + [(f'self.Rotation+{4 * k}', 'i') for k in range(3)], title='ATdBotPawn::TdSetRotation',
     args=['to+0', 'to+4', 'to+8'], near={f'self.DirectionOfMovement+{4 * k}': 1e-12 for k in range(3)}, host='native:TdSetRotation', code=[(0x1172060, 0x1172130), (0x4A0D70, 0x4A0F10)], tables={SINES: SINE_TABLE}, stubs={0xEEF970: Stub('turn', 3, lambda m, this, args: m.uc.mem_write(this + 0xF4, struct.pack('<3I', *args)) or 1)})


def bone(m, this, args):
    m.uc.mem_write(args[0], struct.pack('<3I', *(m.log['values'][f'bone+{4 * k}'] for k in range(3))))
    return args[0]


case('bot_focus', 0x11E8FE0, 0x11E90C1, 'src/core/me_sp01.cpp:754',
     {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'focus': 'TdFocusHandler', 'actor': 'TdPlayerPawn', 'player': 'TdPlayerPawn', 'animation': 'TdAIAnimationController', 'mesh': 'TdSkeletalMeshComponent'},
     [F('self.bAllowFocus', 'b', choices=[1, 1, 1, 0]), F('self.bAllowFocusRotation', 'b', choices=[1, 1, 1, 0]), F('pawn.bIsUsingRootRotation', 'b', choices=[0, 0, 0, 1]),
      F('animation.AimState', 'y', choices=[1, 1, 1, 0, 2]), F('pawn.bCanStrafe', 'b'), F('pawn.bDeleteMe', 'b', choices=[0]), F('self.MoveTarget', 'r:actor', choices=[0]), F('pawn.Physics', 'y', choices=[1, 1, 2]), F('pawn.ThisTick', 'f', .005, .05, far=False), *axes('pawn.Location', -5000, 5000, far=False), *axes('bone', -5000, 5000, far=False),
      *axes('actor.Location', -5000, 5000, far=False), F('focus.FocusedActor', 'r:actor', choices=[1]), F('focus.CurrentFocus', 'y', 0, 5), *axes('self.FocalPoint', -10, 10), *axes('focus.FocusPoint', -5000, 5000, far=False), *axes('player.FocusLocation', -5000, 5000, far=False),
      *[F(f'{k}+{4 * n}', 'i', 0, 65535) for k in ('pawn.Rotation', 'self.AimingRotation') for n in range(3)], *[F(f'self.RotationRate+{4 * n}', 'i', 0, 90000) for n in range(3)]],
     [(f'{k}+{4 * n}', 'i') for k in ('pawn.DesiredRotation', 'self.AimingRotation', 'self.Rotation') for n in range(3)], title='ATdAIController::vf_398, he turns to his focus', near={f'{k}+{4 * n}': 1 for k in ('pawn.DesiredRotation', 'self.AimingRotation') for n in range(2)},
     refs={'self.Pawn': 'pawn', 'self.myPawn': 'pawn', 'self.PawnFocus': 'focus', 'focus.myOwner': 'self', 'self.Player': 'player', 'pawn.myAnimationController': 'animation', 'pawn.myController': 'self', 'pawn.Mesh': 'mesh',
           'pawn.Controller': 'self'}, code=[(0x1239820, 0x1239838), (0x1239A40, 0x1239ADD), (0x12397D0, 0x123981E), (0x11E7B70, 0x11E7BAF), (0x12329D0, 0x1232AEC), (0x120CF70, 0x120CF77), (0xF2E270, 0xF2E290), (0x1232890, 0x12329C9), (0x11E90D0, 0x11E914E),
     (0xEFAF60, 0xEFAFFB), (0x116E670, 0x116E6CE)], stubs={0xD1A9D0: Stub('the bone of his gun', 4, bone)}, globals={0x2056368: 1, 0x205636C: 0})


def around_node(v, r):
    a, d = r.uniform(-math.pi, math.pi), r.uniform(0, 1300)
    for k, x in enumerate((d * math.cos(a), d * math.sin(a), r.uniform(-300, 300))):
        v[f'at+{4 * k}'] = bits(real(v[f'self.Location+{4 * k}']) + x)


def arc(m, this, args):
    top = m.uc.reg_read(ux.UC_X86_REG_FPSW) >> 11 & 7
    mantissa, power = m.uc.reg_read(getattr(ux, f'UC_X86_REG_FP{top}'))
    x = math.ldexp(mantissa, (power & 0x7FFF) - 16383 - 63) * (-1 if power & 0x8000 else 1)
    return math.acos(max(-1., min(1., x)))


case('attack_node', 0x123C690, 0x123C79B, 'src/core/me_sp01.cpp:372', {'self': 'TdAttackPathNode'},
     [*axes('self.Location', -5000, 5000, far=False), *axes('at', -5000, 5000, far=False), F('self.Rotation+0', 'i', choices=[0]), F('self.Rotation+4', 'i', 0, 65535), F('self.Rotation+8', 'i', choices=[0]),
      F('self.AttackVolumeHeight', 'f', 50, 600), F('self.AttackVolumeRadius', 'f', 100, 1500), F('self.AttackVolumeAngle', 'f', 10, 360)], [('ret', 'b')], title='ATdAttackPathNode::PointInside', ret='b',
     args=['at+0', 'at+4', 'at+8'], host='native:PointInside', shape=around_node, code=[(0x4250E0, 0x42516C), (0x4A0D70, 0x4A0F10)], tables={SINES: SINE_TABLE},
     stubs={0x1311908: Stub('acos', 0, arc, 'f')})
def the_event(m, this, args):
    m.log['function'] = args[0]
    return args[0]


def team_event(m, this, args):
    name = {1: 'OnNewTeam', 2: 'OnMemberAdded'}[args[0]]
    m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
    return 0


case('team_member', 0x122CB10, 0x122CB9D, 'src/core/me_sp01.cpp:398', {'self': 'AITeam', 'bot': 'TdAIController', 'other': 'TdAIController'},
     [F('self.Leader', 'r:other')], [('event.OnNewTeam', 'i'), ('event.OnMemberAdded', 'i'), ('self.Leader', 'r:bot')], title='AAITeam::AddMember', args=['&bot'], host='native:AddMember',
     arrays={'self.Members': 1}, refs={'self.Members[0]': 'bot'}, code=[(0x122C7A0, 0x122C82B)], globals={0x20559C4: 1, 0x20559C8: 0, 0x20559AC: 2, 0x20559B0: 0}, stubs={0x11090D0: Stub('the script function', 3, the_event), 0xB8E5D0: Stub('run it', 3, team_event)}, note='he is a member already')
def on_or_off(v, r):
    away = r.choice((0, 0, 500))
    for k in range(3):
        v[f'node.Location+{4 * k}'] = bits(real(v[f'self.Location+{4 * k}']) + (away if k == 0 else 0) + r.uniform(-3, 3))


case('valid_anchor', 0x1233200, 0x12332DA, 'src/core/me_path.cpp:371', {'self': 'TdBotPawn', 'node': 'PathNode', 'cylinder': 'CylinderComponent', 'bot': 'TdAIController', 'manager': 'TdAIManager'},
     [F('self.Anchor', 'r:node', choices=[1, 1, 1, 1, 0]), F('self.bForceKeepAnchor', 'b', choices=[0, 0, 0, 1]), F('self.bCanCrouch', 'b'), F('node.bBlocked', 'b', choices=[0, 0, 0, 1]), F('node.MaxPathSize+0', 'f', 10, 200),
      F('node.MaxPathSize+4', 'f', 20, 300), F('self.CrouchRadius', 'f', 10, 60, far=False), F('self.CrouchHeight', 'f', 20, 60), F('cylinder.CollisionRadius', 'f', 10, 60, far=False), F('cylinder.CollisionHeight', 'f', 40, 100, far=False),
      *axes('self.Location', -100, 100, far=False), *axes('node.Location', -100, 100, far=False), F('self.DestinationOffset', 'f', 0, 60, far=False), F('node.bDeleteMe', 'b', choices=[0]), F('bot.CurrentPath', 'r:node', choices=[0]), F('bot.bAdjusting', 'b', choices=[0]), F('node.bCollideActors', 'b', choices=[0, 1]), F('node.bMustTouchToReach', 'b'), F('self.Physics', 'y', choices=[1])],
     [('ret', 'b'), ('self.LastAnchor', 'r:node'), ('self.LastValidAnchorTime', 'f')], title='ATdBotPawn::ValidAnchor', ret='b', host_args=[],
     refs={'self.CylinderComponent': 'cylinder', 'self.CollisionComponent': 'cylinder', 'self.Controller': 'bot', 'bot.AIManager': 'manager'}, stubs={0xB83190: Stub('time', 0, zero, 'f'), 0xF2E3C0: Stub('has he arrived', 3, lambda m, this, args: int(abs(real(m.log['values']['node.Location+0']) - real(m.log['values']['self.Location+0'])) < 100))}, globals={0x1FFBCA4: 0}, code=[(0xEAE440, 0xEAE751), (0xFA37E0, 0xFA3801)], shape=on_or_off,
     note='the test of the arrival is the case `reached`: here he is on the node or far from it')
PLACES = [f'place{n}' for n in range(5)]
case('player_node', 0x1246C30, 0x1246DF2, 'src/core/me_player.cpp:494', {'self': 'TdAIManager', 'level': 'WorldInfo', **{n: 'PathNode' for n in PLACES}},
     [F('self.ShieldFormations', 'i', choices=[0]), F('self.NumNotifiedAI', 'i', 0, 9), *axes('self.LastSeenLocation', -3000, 3000, far=False), F('self.PlayerNavigationPoint', 'r:place1'), F('self.CurrentNavPointToCheck', 'r:place3'),
      *[x for n in PLACES for x in axes(f'{n}.Location', -3000, 3000, far=False)], *[F(f'{n}.bCanBePlayerNavigationPoint', 'b', choices=[1, 1, 0]) for n in PLACES], F('place4.nextNavigationPoint', 'r:place0', choices=[0])],
     [('self.PlayerNavigationPoint', 'r:place1'), ('self.NumNotifiedAI', 'i'), ('self.CurrentNavPointToCheck', 'r:place3')], title='ATdAIManager::UpdatePlayerNavigationPoint', host='native:UpdatePlayerNavigationPoint',
     refs={'level.NavigationPointList': 'place0', **{f'place{n}.nextNavigationPoint': f'place{n + 1}' for n in range(4)}}, globals={0x1FFBCA4: 0},
     stubs={0xB822C0: Stub('the level', 0, lambda m, this, args: m.objects['level'])}, note='no shield formation')


# Where the squad looks for her.
JUMPS = {'jump0': 'TdMoveNode', 'jump1': 'TdMoveNode', 'path': 'PathNode'}
MOVES_SEEN = [1] * 6 + [2, 11, 11, 11, 4, 16] * 2 + [3, 6, 7, 8, 9, 10, 13, 14, 21, 22, 28, 29, 30, 31, 37, 47, 49, 50, 51, 52, 73, 81, 27, 60, 48, 53, 72, 74, 80, 82]


def floor_ray(m, this, args):
    result, source, end, start, flags, extent, light = args
    m.log['rays'] = m.log.get('rays', 0) + 1
    for k, x in enumerate((*vector(m, start), *vector(m, end))):
        m.log[f'ray0+{4 * k}'] = x
    m.log['flags'] = flags
    if source != m.objects['enemy'] or light or any(vector(m, extent)):
        raise BenchFailure('another kind of ray')
    m.uc.mem_write(result + 8, struct.pack('<3I', *(m.log['values'][f'floor+{4 * k}'] for k in range(3))))
    return int(not m.log['values']['wall0'])


def nearby(m, this, args):
    """The octree: its nodes within the radius of the place, and an array that the function gives back."""
    at, v = m.spans_by_label['octree'], m.log['values']
    place, radius = [real(x) for x in vector(m, args[0])], real(args[1])
    size = [real(v['body.CollisionRadius'])] * 2 + [real(v['body.CollisionHeight'])]
    found = [n for n in JUMPS if sum(max(0., abs(place[k] - real(v[f'{n}.Location+{4 * k}'])) - size[k]) ** 2 for k in range(3)) <= radius * radius]
    m.set_global(0x2018708, at)
    m.uc.mem_write(at, struct.pack('<I', at + 0x10))
    m.uc.mem_write(at + 0x1C, struct.pack('<I', 0x404320))
    for n, name in enumerate(found):
        m.uc.mem_write(at + 0x40 + 4 * n, struct.pack('<I', at + 0x80 + 0x40 * n))
        m.uc.mem_write(at + 0x80 + 0x40 * n + 0x2C, struct.pack('<I', m.objects[name]))
    m.uc.mem_write(args[2], struct.pack('<3I', at + 0x40 if found else 0, len(found), len(found)))
    return 0


def leaping(v, r):
    for n in JUMPS:
        a, d = r.uniform(-math.pi, math.pi), r.uniform(0, 800)
        for k, x in enumerate((d * math.cos(a), d * math.sin(a), r.uniform(-100, 100))):
            v[f'{n}.Location+{4 * k}'] = bits(real(v[f'enemy.Location+{4 * k}']) + x)
        for k in range(2):
            v[f'end_{n}.Location+{4 * k}'] = bits(real(v[f'{n}.Location+{4 * k}']) + (real(v[f'enemy.Velocity+{4 * k}']) or 1.) * r.uniform(-.3, 1.) + r.uniform(-90, 90))
    if r.random() < .4:
        for k in range(3):
            v[f'self.OldLastSeenLocation+{4 * k}'] = bits(real(v[f'{r.choice(("self.LastSeenLocation", "enemy.Location"))}+{4 * k}']) + r.uniform(-60, 60))


case('last_seen', 0x1248940, 0x1248B5D, 'src/core/me_ai.cpp:730',
     {'self': 'TdAIManager', 'enemy': 'TdPlayerPawn', 'level': 'WorldInfo', **JUMPS, **{'end_' + n: 'PathNode' for n in JUMPS}, 'spec0': 'TdMoveReachSpec', 'spec1': 'TdMoveReachSpec', 'spec2': 'ReachSpec', 'body': 'CylinderComponent'},
     [F('known', 'b', choices=[1, 1, 1, 1, 0]), F('body.CollisionRadius', 'f', 20, 60, far=False), F('body.CollisionHeight', 'f', 40, 90, far=False), *axes('place', -3000, 3000, far=False), F('self.LSLTimeStamp', 'f', choices=[bits(x) for x in (-1., -1., -1., -.1, 0., 1.)]), F('level.TimeSeconds', 'f', choices=[0]),
      F('self.bLastSeenLocationHasBeenRestored', 'b'), F('self.bPredictedLastSeenLocationHasBeenSet', 'b'), F('self.bHaveTriedToPredict', 'b'), F('self.Enemy', 'r:enemy'),
      *[x for f in ('LastSeenLocation', 'OldLastSeenLocation', 'ReallyOldLastSeenLocation', 'PlayerViewpointLocation') for x in axes(f'self.{f}', -3000, 3000, far=False)],
      F('enemy.MovementState', 'y', 0, 90, choices=MOVES_SEEN), F('enemy.Physics', 'y', choices=[1, 2, 2, 4]), *axes('enemy.Location', -3000, 3000, far=False), *axes('enemy.Velocity', -700, 700, edges=[0], far=False),
      *[F(f'enemy.Rotation+{4 * k}', 'i', 0, 65535) for k in range(3)], F('wall0', 'i', choices=[0, 1]), *axes('floor', -3000, 3000, far=False), F('path.nextNavigationPoint', 'r:path', choices=[0]),
      *[x for n in JUMPS for x in axes(f'{n}.Location', -3000, 3000, far=False) + axes(f'end_{n}.Location', -3000, 3000, far=False)]],
     [*[(f'self.{f}+{4 * k}', 'f') for f in ('LastSeenLocation', 'OldLastSeenLocation', 'ReallyOldLastSeenLocation', 'LastSeenHeadLocation') for k in range(3)], ('self.LSLTimeStamp', 'f'), ('self.Enemy', 'r:enemy'),
      *[('self.' + f, 'b') for f in ('bLastSeenLocationHasBeenRestored', 'bPredictedLastSeenLocationHasBeenSet', 'bHaveTriedToPredict', 'CheckedLastSeenLocation')], ('flags', 'i'), *[(f'ray0+{4 * k}', 'f') for k in range(6)]],
     title='ATdAIManager::SetLastSeenLocation', args=[('known', 'enemy'), 'place+0', 'place+4', 'place+8'], shape=leaping,
     refs={'self.WorldInfo': 'level', 'level.NavigationPointList': 'jump0', 'jump0.nextNavigationPoint': 'jump1', 'jump1.nextNavigationPoint': 'path',
           **{x: y for i, n in enumerate(JUMPS) for x, y in ((f'spec{i}.Start', n), (f'spec{i}.End', 'end_' + n), (f'{n}.PathList[0]', f'spec{i}'), (f'{n}.CollisionComponent', 'body'))}, 'jump0.Destination': 'end_jump0', 'jump1.Destination': 'end_jump1'},
     arrays={f'{n}.PathList': 1 for n in JUMPS}, classes={'jump0': 0x205637C, 'jump1': 0x205637C, 'path': 0}, blocks={'octree': 0x180}, readable=['octree'], scratch={0: 4},
     globals={0x1FFBCA4: 0, 0x1F75D50: bits(700.), 0x1F75D4C: bits(.8), 0x1F78AA0: 0, 0x2018708: 0}, tables={SINES: SINE_TABLE, 0x124: bytes(4)},  # the octree that is None: the PC only hands the word on, to the stub of the search
     code=[(0x12468D0, 0x1246A98), (0x1246AB0, 0x1246B77), (0x1246B80, 0x1246C2A), (0x12481F0, 0x12486C5), (0x1172060, 0x1172130), (0x4A0D70, 0x4A0F10)],
     stubs={0xC14910: Stub('the ray to the floor', 7, floor_ray), 0x48DAB0: Stub('an empty hit', 2, lambda m, this, args: this), 0xEAA8A0: Stub('the nodes around', 3, nearby), 0x404320: Stub('free', 1, zero),
            0xEAB0B0: Stub('the link to', 1, lambda m, this, args: next(m.objects[f'spec{i}'] for i, n in enumerate(JUMPS) if m.objects[n] == this)), 0x1247AC0: path_cast('TdMoveReachSpec', 'spec0', 'spec1')})
case('friends', 0x12466E0, 0x12468CC, 'src/core/me_sp01.cpp:430', {'self': 'TdAIManager', **{f'bot{n}': 'TdAIController' for n in range(6)}, **{f'pawn{n}': 'TdBotPawn' for n in range(6)}},
     [*axes('at', -2000, 2000), F('radius', 'f', 0, 3000), *[F(f'bot{n}.Pawn', f'r:pawn{n}', choices=[1, 1, 1, 0]) for n in range(6)], *[x for n in range(6) for x in axes(f'pawn{n}.Location', -2000, 2000)[:2]],
      *[F(f'pawn{n}.Health', 'i', choices=[100, 100, 0]) for n in range(6)]], [('ret', 'i')], title='ATdAIManager::GetNumberOfFriendsWithinRadius2D', ret='i', args=['&bot1', 'at+0', 'at+4', 'at+8', 'radius'],
     host='native:GetNumberOfFriendsWithinRadius2D', arrays={'self.AIControllers': 6}, refs={f'self.AIControllers[{n}]': f'bot{n}' for n in range(6)})


# Has he arrived. The floor under him is a mesh when the lowest bit of its height is set.
HALF_OF_A_MESH = bits(.5) | 1


def slope_ray(m, this, args):
    result, source, end, start, flags, extent, light = args
    v = m.log['values']
    for k, x in enumerate((*vector(m, start), *vector(m, end), *vector(m, extent))):
        m.log[f'ray+{4 * k}'] = x
    m.log['flags'] = flags
    if source != m.objects['self'] or light:
        raise BenchFailure('another kind of ray')
    if v['wall']:
        m.uc.mem_write(result + 0x10, struct.pack('<I', v['floor']))
        m.uc.mem_write(result + 0x1C, struct.pack('<I', v['slope']))
        m.uc.mem_write(result + 0x20, struct.pack('<f', .5))
        if contact := contacts.reported(HALF_OF_A_MESH if v['floor'] & 1 else 0, vector(m, start), vector(m, end), flags):
            m.uc.mem_write(result + 8, struct.pack('<3I', *contact[1]))
            m.uc.mem_write(result + 0x20, struct.pack('<I', contact[0]))
    return int(not v['wall'])


def with_margins(v, r):
    """The margins that a node gives him (the case reached_node): one step higher or lower."""
    close_by(v, r)
    node, mine, step = real(v['body.CollisionHeight']), max(real(v['cylinder.CollisionHeight']), real(v['tall.CollisionHeight'])), real(v['self.MaxStepHeight'])
    v['up'], v['down'] = (bits(max(0., x)) if v['aimed'] else 0 for x in (f32(f32(f32(node - mine) + step) + 2.), f32(f32(step + 2.) - node)))


def close_by(v, r):
    a, d = r.uniform(-math.pi, math.pi), r.choice((r.uniform(0, 60), r.uniform(0, 150)))
    up = r.choice((0., r.uniform(-120, 120), r.uniform(-400, 400)))
    for k, x in enumerate((d * math.cos(a), d * math.sin(a), up)):
        v[f'point+{4 * k}'] = bits(real(v[f'self.Location+{4 * k}']) + x)
    for k in range(3):
        v[f'at+{4 * k}'] = v[f'self.Location+{4 * k}']
        if 'goal.Location+0' in v:
            v[f'goal.Location+{4 * k}'] = v[f'point+{4 * k}']
    for n in range(2):
        for k in range(2):
            v[f'body{n}.Location+{4 * k}'] = bits(real(v[f'point+{4 * k}']) + r.uniform(-60, 60))


def size_of_goal(m, this, args):
    height, radius = struct.unpack('<2I', m.uc.mem_read(m.objects['body'] + 0x1BC, 8))
    m.uc.mem_write(args[0], struct.pack('<I', radius))
    m.uc.mem_write(args[1], struct.pack('<I', height))
    return 0


def standing(m, this, args):
    return m.objects['node' if this == 1 else 'default']


for name, goal in (('reached', 'PathNode'), ('reached_pawn', 'TdPlayerPawn')):
    straight = name == 'reached'
    case(name, *((0x12368F0, 0x1236DB9) if straight else (0xF316F0, 0xF317FB)), 'src/core/me_path.cpp:281',
         {'self': 'TdBotPawn', 'default': 'TdBotPawn', 'node': 'NavigationPoint', 'goal': goal, 'cylinder': 'CylinderComponent', 'body': 'CylinderComponent', 'tall': 'CylinderComponent', 'broad': 'CylinderComponent', 'bot': 'TdAIController',
          'manager': 'TdAIManager', **{f'{k}{n}': c for n in range(2) for k, c in (('peer', 'TdAIController'), ('body', 'TdBotPawn'))}},
         [F('aimed', 'b', choices=[1] if name != 'reached' else [0, 1]), *([F('self.MaxStepHeight', 'f', 20, 60, far=False), F('up', 'f', choices=[0]), F('down', 'f', choices=[0])] if straight else [F('goal.Physics', 'y', choices=[1, 1, 2, 4]), F('self.MaxJumpHeight', 'f', 0, 120, far=False), F('self.MeleeRange', 'f', 0, 150, far=False), *axes('goal.Location', -3000, 3000, far=False)]), *axes('self.Location', -3000, 3000, far=False), *axes('at', -3000, 3000, far=False), *axes('point', -3000, 3000, far=False), F('cylinder.CollisionRadius', 'f', 20, 60, far=False),
          F('cylinder.CollisionHeight', 'f', 62, 100, far=False), F('body.CollisionRadius', 'f', 20, 90, far=False), F('body.CollisionHeight', 'f', 40, 100, far=False), F('tall.CollisionHeight', 'f', 60, 100, far=False), F('broad.CollisionRadius', 'f', 20, 90, far=False),
          F('self.DestinationOffset', 'f', 0, 40, far=False), F('self.WalkableFloorZ', 'f', choices=[bits(.7)]), F('wall', 'b', choices=[1, 1, 1, 0]), F('slope', 'f', .6, 1., edges=[.95, .7], far=False), F('floor', 'f', -3000, 3000, far=False),
          *[F(f'body{n}.VelocityMagnitude2D', 'f', choices=[0, 0, bits(120.)]) for n in range(2)], *[x for n in range(2) for x in axes(f'body{n}.Location', -3000, 3000, far=False)[:2]]],
         [('ret', 'b'), ('flags', 'i'), *[(f'ray+{4 * k}', 'f') for k in range(9)]], title='ATdBotPawn::vf_3A4, has he arrived' if straight else 'APawn::vf_294, has he arrived at a pawn', ret='b', this='self' if straight else 'goal',
         args=['&at', '&point', ('aimed', 'goal'), 'up', 'down', 0] if straight else ['&self', '&at', '&point'], blocks={'at': 12, 'point': 12}, readable=['at', 'point'], host='reached', host_args=[],
         shape=with_margins if straight else close_by, arrays={'manager.AIControllers': 3}, classes={'self': 0},
         refs={'self.CylinderComponent': 'cylinder', 'self.CollisionComponent': 'cylinder', 'goal.CylinderComponent': 'body', 'goal.CollisionComponent': 'body', 'default.CylinderComponent': 'tall', 'node.CylinderComponent': 'broad',
               'self.Controller': 'bot', 'self.myController': 'bot', 'bot.AIManager': 'manager', 'manager.AIControllers[0]': 'peer0', 'manager.AIControllers[1]': 'bot', 'manager.AIControllers[2]': 'peer1',
               **{f'peer{n}.{f}': f'body{n}' for n in range(2) for f in ('Pawn', 'myPawn')}}, globals={0x1FFBCA4: 0}, code=[(0x1247790, 0x124783B), (0xEAA0E0, 0xEAA140)] + ([] if straight else [(0x12368F0, 0x1236DB9)]),
         stubs={0xC14910: Stub('the floor under him', 7, slope_ray), 0xF36D80: Stub('his size', 2, size_of_goal), 0xB965E0: Stub('his size', 2, size_of_goal), 0x595FF0: Stub('a node', 0, lambda m, this, args: 1), 0x10FC960: Stub('the first of its class', 1, standing)})

case('wide_wall', 0x11EAF30, 0x11EAF4B, 'src/core/me_sp01.cpp:334', {'self': 'TdAI_Riot', 'client': 'TdAI_Riot'}, [F(f'self.Clients[{n}]', 'r:client', choices=[0, 0, 1]) for n in range(5)], [('ret', 'b')],
     title='ATdAI_Riot::IsWide', ret='b', host='native:IsWide', arrays={'self.Clients': 5})



def script_events(names):
    """Script functions of an object, by the global that holds their name: found, counted, answered from `answer.NAME`."""
    numbered = {n + 0x1000: (va, name) for n, (va, name) in enumerate(names.items())}

    def find(m, this, args):
        if args[0] not in numbered or args[1]:
            raise BenchFailure(f'looks for the script function {args[0]:x}, {args[1]}')
        return args[0]

    def run(m, this, args):
        name = numbered[args[0]][1]
        m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
        if name == 'SetRotationReduction':  # its body: RotationRate.Yaw = RotationSpeedCFG * reduction
            speed, = struct.unpack('<i', m.uc.mem_read(this + 1264, 4))
            part, = struct.unpack('<f', m.uc.mem_read(args[1], 4))
            m.uc.mem_write(this + 376 + 4, struct.pack('<i', int(real(bits(speed * part)))))
        if 'answer.' + name in m.log['values']:
            m.uc.mem_write(args[1] + 4, struct.pack('<I', m.log['values']['answer.' + name]))
        return 0
    return dict(globals={k: v for n, (va, _) in numbered.items() for k, v in ((va, n), (va + 4, 0))},
                stubs={0x11090D0: Stub('find a script function', 3, find), 0xB8E5D0: Stub('run it', 3, run)})


def near_her(v, r):
    for label in ('pawn0', 'pawn1', 'area'):
        for k in (0, 4, 8):
            v[f'{label}.Location+{k}'] = bits(real(v[f'player.Location+{k}']) + r.uniform(-450, 450))


for name, cls in (('manager_grenade', 'TdGrenadeTargetArea'), ('manager_barrel', 'TdExplosiveTargetArea')):
    said = script_events({0x2055950 - 4: 'GrenadeTick', 0x2055914: 'ForceShootAt', 0x2055A9C: 'ThrowGrenadeRequest', 0x205590C: 'ForceGrenadeThrow', 0x2055A24: 'SetRotationReduction'})
    case(name, 0x1248110, 0x12481EF, 'src/core/me_ai.cpp:872', {'self': 'TdAIManager', 'player': 'TdPlayerPawn', 'area': cls, 'bot0': 'TdAIController', 'bot1': 'TdAIController',
          'pawn0': 'TdBotPawn', 'pawn1': 'TdBotPawn'},
         [F('dt', 'f', .001, .1, far=False), F('@020563f4', 'f', -.1, 5, edges=[0], far=False), F('self.Player', 'r:player', choices=[0, 1, 1, 1]), F('self.ActiveGrenade', 'r:pawn1', choices=[0, 0, 0, 1]),
          F('self.GrenadeThrowingBot', 'r:bot1', choices=[0, 0, 0, 1]), F('player.MovementState', 'y', 0, 12), *axes('player.Location', -5000, 5000, far=False),
          *[f for n in range(2) for f in (F(f'bot{n}.myPawn', f'r:pawn{n}', choices=[1]), F(f'bot{n}.RotationSpeedCFG', 'i', choices=[45000, 60000, 65536, 30001]), *axes(f'pawn{n}.Location', -5000, 5000, far=False))],
          F('self.AIControllers[0]', 'r:bot0', choices=[0, 1, 1, 1]), *axes('area.Location', -5000, 5000, far=False), F('area.Radius', 'f', 0, 600, far=False), F('area.Height', 'f', 0, 600, far=False),
          *[F('area.' + k, 'b') for k in ('bUsedAsTrigger', 'bForceAIThrow', 'bOnlyUseOnce')], *[F('answer.' + k, 'b') for k in ('ForceShootAt', 'ThrowGrenadeRequest')]],
         [('@020563f4', 'f'), ('self.GrenadeThrowingBot', 'r:bot0'), ('bot0.RotationRate+4', 'i'), ('bot1.RotationRate+4', 'i')] +
         [('event.' + k, 'i') for k in ('GrenadeTick', 'ForceShootAt', 'ThrowGrenadeRequest', 'ForceGrenadeThrow', 'RemoveGrenadeArea')],
         title='ATdAIManager::vf_16C, the tick of the guards' + (' (a barrel)' if 'barrel' in name else ''), args=['dt', 2], host='manager_tick', host_args=[], shape=near_her,
         arrays={'self.AIControllers': 2, 'self.GrenadeTargetAreas': 1, 'area.GrenadeNodes': 1, 'area.TriggerAreas': 0}, refs={'self.AIControllers[1]': 'bot1', 'self.GrenadeTargetAreas[0]': 'area', 'area.GrenadeNodes[0]': 'pawn0'},
         classes={'area': 0x2056400 if 'barrel' in name else 0}, scratch={0x1F75D48: 4}, globals={**said['globals'], **({} if 'barrel' in name else {0x2056400: 1})},
         stubs={**said['stubs'], 0x12478E0: logged('RemoveGrenadeArea', args=1), 0xB56BC0: Stub('the tick of an actor', 2, zero)},
         code=[(0x1247D50, 0x1247EBC), (0x1247C20, 0x1247D41), (0x1247A60, 0x1247AB5), (0x12462C0, 0x124630D), (0x1246310, 0x124635D), (0x124A0A0, 0x124A1F6)], note='the lists hold one area and two guards; both sides run the script of the turning speed by its body')


# Where a guard can walk.
def f32(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


class Ground:
    """The ground of terrain.h: eight strips along x, each with a height and a slope. Answers the sweeps and the rays."""
    def __init__(self, v):
        self.high, self.slope = [real(v[f'high{n}']) for n in range(8)], [real(v[f'slope{n}']) for n in range(8)]
        # A case of a tight place also names a ceiling over each strip and a wall at both sides.
        self.roof, self.side = ([real(v[f'roof{n}']) for n in range(8)], real(v['side'])) if 'roof0' in v else (None, 0.)

    @staticmethod
    def strip(x):
        return max(0, min(7, math.floor(f32(f32(x + 800.) / 200.))))

    def sweep(self, a, b, half):
        bottom = f32(a[2] - half)
        if self.roof and a[0] == b[0] and a[1] == b[1] and b[2] > a[2]:
            head, end, r = f32(a[2] + half), f32(b[2] + half), self.roof[self.strip(a[0])]
            if not end > r:
                return None
            if head >= r:
                return 0., tuple(a), -1.
            return f32(f32(r - head) / f32(end - head)), (a[0], a[1], f32(r - half)), -1.
        if a[0] == b[0] and a[1] == b[1]:
            n = self.strip(a[0])
            top, end = self.high[n], f32(b[2] - half)
            if not b[2] < a[2] or not end < top:
                return None
            if bottom <= top:
                return 0., tuple(a), self.slope[n]
            return f32(f32(bottom - top) / f32(bottom - end)), (a[0], a[1], f32(top + half)), self.slope[n]
        over, head = f32(bottom + f32(.05)), f32(f32(a[2] + half) - f32(.05))

        def shut(at):
            n = self.strip(at[0])
            return self.high[n] > over or bool(self.roof) and (self.roof[n] < head or abs(at[1]) > self.side)
        if not shut(b):
            return None
        t = 0. if shut(a) else .5
        return t, (*(f32(a[k] + f32(f32(b[k] - a[k]) * t)) for k in range(2)), a[2]), 0.

    def ray(self, a, b):
        for k in range(1, 9):
            x, z = (f32(a[i] + f32(f32(b[i] - a[i]) * k * .125)) for i in (0, 2))
            if self.high[self.strip(x)] > z:
                return 0.5, (x, 0., z), 0.
        return None


def pulled_back(t, a, b):
    """What the LineCheck of a static mesh does to a contact (0x00DBB52B, the case mesh_contact)."""
    d = [f32(y - x) for x, y in zip(a, b)]
    way = math.sqrt(d[2] * d[2] + d[1] * d[1] + d[0] * d[0])
    if not way:
        return t, a
    low, high = f32(f32(.1) / way), f32(4. / way)
    back = min(high, max(f32(.1), low))
    t = min(max(f32(t - back), 0.), 1.)
    return t, tuple(f32(x + f32(y * t)) for x, y in zip(a, d))


def on_the_ground(m, this, args):
    result, source, end, start, flags, extent, light = args
    a, b, size = ([real(x) for x in vector(m, at)] for at in (start, end, extent))
    ground = Ground(m.log['values'])
    kind = 'sweeps' if any(size) else 'rays'
    m.log[kind] = m.log.get(kind, 0) + 1
    hit = ground.sweep(a, b, size[2]) if any(size) else ground.ray(a, b)
    t, at, slope = hit or (1., b, 0.)
    if hit and any(size):
        t, at = pulled_back(t, a, b)
    if flags == 0x1020DE:  # a move of the walk, not the look under a goal
        m.log.update({f'stands+{4 * k}': bits(x) for k, x in enumerate(at)})
    m.uc.mem_write(result + 4, struct.pack('<I7f', m.objects['wall'] if hit else 0, *at, 0., 0., slope, t))
    return int(not hit)


def empty_hit(m, this, args):
    m.uc.mem_write(this, struct.pack('<2I7f', 0, 0, *[0.] * 6, 1.))
    return this


GROUND = [f for n in range(8) for f in (F(f'high{n}', 'f', choices=[bits(x) for x in (0., 0., 0., 0., 20., 34., 60., -20., -200.)]), F(f'slope{n}', 'f', choices=[bits(x) for x in (1., 1., 1., 1., .8, .6)]))]
WALKER = {'self': 'TdBotPawn', 'default': 'TdBotPawn', 'node': 'NavigationPoint', 'goal': 'PathNode', 'cylinder': 'CylinderComponent', 'body': 'CylinderComponent', 'tall': 'CylinderComponent', 'broad': 'CylinderComponent',
          'bot': 'TdAIController', 'manager': 'TdAIManager', 'wall': 'Actor'}
WALKER_REFS = {'self.CylinderComponent': 'cylinder', 'self.CollisionComponent': 'cylinder', 'goal.CylinderComponent': 'body', 'goal.CollisionComponent': 'body', 'default.CylinderComponent': 'tall', 'node.CylinderComponent': 'broad',
               'self.Controller': 'bot', 'self.myController': 'bot', 'bot.Pawn': 'self', 'bot.myPawn': 'self', 'bot.AIManager': 'manager', 'manager.AIControllers[0]': 'bot'}
WALKER_SIZE = [F('self.bCanCrouch', 'b'), F('self.CrouchRadius', 'f', choices=[bits(30.)]), F('self.CrouchHeight', 'f', choices=[bits(62.)]), F('self.MaxStepHeight', 'f', choices=[bits(35.)]), F('self.WalkableFloorZ', 'f', choices=[bits(.7)]),
               F('self.DestinationOffset', 'f', 0, 40, far=False), *[F(f'{k}.CollisionRadius', 'f', choices=[bits(x) for x in c]) for k, c in (('cylinder', (34.,)), ('tall', (34.,)), ('body', (30., 50.)), ('broad', (50.,)))],
               *[F(f'{k}.CollisionHeight', 'f', choices=[bits(x) for x in c]) for k, c in (('cylinder', (90., 62.)), ('tall', (90.,)), ('body', (50., 80., 20.)), ('broad', (50.,)))],
               *[F(f'self.{k}', 'b', choices=[0]) for k in ('bJumpCapable', 'bCanFly', 'bCanSwim', 'bCanClimbLadders')], F('bot.bAdjusting', 'b', choices=[0, 0, 0, 1]), F('self.Physics', 'y', choices=[1]),
               *[F(f'goal.{k}', 'b', choices=[0]) for k in ('bCollideActors', 'bBlockActors', 'bMustTouchToReach', 'bCanWalkOnToReach')]]
ARRIVED = [(0xF2E3C0, 0xF2E423), (0xEAE760, 0xEAEB4C), (0xEAEB50, 0xEAEBBC), (0xF36670, 0xF367B0), (0xEAA0E0, 0xEAA140), (0x12368F0, 0x1236DB9), (0x1247790, 0x124783B), (0xF31E10, 0xF31E90), (0xFA3D00, 0xFA3D05)]
WALK_CODE = ARRIVED + [(0xF33350, 0xF336FD), (0xF33220, 0xF3327B), (0x1232D60, 0x1232E2A)]
WALK_STUBS = {0xC14910: Stub('the ground', 7, on_the_ground), 0x48DAB0: Stub('an empty hit', 2, empty_hit), 0xB83130: Stub('has the play begun', 0, lambda m, this, args: 1), 0xB822C0: Stub('the world', 0, lambda m, this, args: 1),
              0xC11CB0: Stub('the volume', 3, lambda m, this, args: 1), 0x10FC960: Stub('the first of its class', 1, standing), 0x595FF0: Stub('a node', 0, lambda m, this, args: 1), 0xFA2ED0: Stub('the pawn he rides', 0, zero)}


def on_strips(v, r):
    low = 62. if v['self.bCanCrouch'] else 90.
    for k in ('at', 'point'):
        x = r.uniform(-790, 790)
        v[k + '+0'], v[k + '+4'] = bits(x), bits(r.uniform(-250, 250))
        v[k + '+8'] = bits(real(v[f'high{Ground.strip(x)}']) + low + r.choice((0., 0., .2, 10., -30., 80.)))
    if r.random() < .2:
        v['point+0'] = bits(real(v['at+0']) + r.uniform(-90, 90))
    for k in range(3):
        if 'goal.Location+0' in v:
            v[f'goal.Location+{4 * k}'] = v[f'point+{4 * k}']
        if 'self.Location+0' in v:
            v[f'self.Location+{4 * k}'] = v[f'at+{4 * k}']


case('reach_walk', 0xF38370, 0xF38B45, 'src/core/me_navigation.cpp:ReachWalk', WALKER, [F('aimed', 'b'), *axes('at', -800, 800, far=False), *axes('point', -800, 800, far=False), *axes('goal.Location', -800, 800, far=False), *axes('self.Location', -800, 800, far=False), *WALKER_SIZE, *GROUND],
     [('ret', 'b'), ('sweeps', 'i'), *[(f'stands+{4 * k}', 'f') for k in range(3)]], title='APawn::walkReachable, can he walk there', args=['&point', '&at', 0, ('aimed', 'goal')], ret='b', blocks={'at': 12, 'point': 12}, readable=['at', 'point'], host_args=[], shape=on_strips, arrays={'manager.AIControllers': 1},
     same_estimate=True, classes={'self': 0}, refs=WALKER_REFS, globals={0x1FFBCA4: 0, 0x2020740: 0, 0x1FFBE04: 1}, code=WALK_CODE, stubs=WALK_STUBS, note='on a ground of eight strips; water, ladders, places that hurt and jumps not compared')

# The same walk under a ceiling and between two walls. He is 180 high, or 124 crouched: some ceilings are too low for a
# step, some for him, and the walls are now beside the way and now across it.
TIGHT = [*[F(f'roof{n}', 'f', choices=[bits(x) for x in (130., 185., 200., 215., 230., 400.)]) for n in range(8)], F('side', 'f', choices=[bits(x) for x in (120., 200., 240., 300.)])]


def in_a_tight_place(v, r):
    on_strips(v, r)
    for n in range(8):
        v[f'roof{n}'] = bits(real(v[f'high{n}']) + r.choice((130., 185., 200., 215., 230., 400., 400., 400.)))


case('reach_walk_tight', 0xF38370, 0xF38B45, 'src/core/me_navigation.cpp:ReachWalk', WALKER, [F('aimed', 'b'), *axes('at', -800, 800, far=False), *axes('point', -800, 800, far=False), *axes('goal.Location', -800, 800, far=False), *axes('self.Location', -800, 800, far=False), *WALKER_SIZE, *GROUND, *TIGHT],
     [('ret', 'b'), ('sweeps', 'i'), *[(f'stands+{4 * k}', 'f') for k in range(3)]], title='APawn::walkReachable, in a tight place', host='reach_walk', args=['&point', '&at', 0, ('aimed', 'goal')], ret='b', blocks={'at': 12, 'point': 12}, readable=['at', 'point'], host_args=[], shape=in_a_tight_place, arrays={'manager.AIControllers': 1},
     same_estimate=True, classes={'self': 0}, refs=WALKER_REFS, globals={0x1FFBCA4: 0, 0x2020740: 0, 0x1FFBE04: 1}, code=WALK_CODE, stubs=WALK_STUBS, note='as reach_walk, with a ceiling over each strip and a wall at both sides; water, ladders, places that hurt and jumps not compared')


# Has he arrived at a node: its own margins.
def stand_near(v, r):
    a, d, up = r.uniform(-math.pi, math.pi), r.uniform(0, 70), r.choice((r.uniform(-140, 140), r.uniform(-30, 30)))
    for k, x in enumerate((d * math.cos(a), d * math.sin(a), up)):
        v[f'point+{4 * k}'] = v[f'goal.Location+{4 * k}'] = bits(real(v[f'at+{4 * k}']) + x)


case('reached_node', 0xEAE760, 0xEAEB4C, 'src/core/me_path.cpp:margins_of', WALKER, [F('aimed', 'b', choices=[1]), *axes('at', -800, 800, far=False), *axes('point', -800, 800, far=False), *axes('goal.Location', -800, 800, far=False), *axes('self.Location', -800, 800, far=False), *WALKER_SIZE, *GROUND],
     [('ret', 'b')], title='ANavigationPoint::vf_294, has he arrived at a node', this='goal', args=['&self', '&at', '&point'], ret='b', blocks={'at': 12, 'point': 12}, readable=['at', 'point'], host='reached', host_args=[], shape=lambda v, r: (on_strips(v, r), stand_near(v, r)),
     arrays={'manager.AIControllers': 1}, classes={'self': 0}, refs=WALKER_REFS, globals={0x1FFBCA4: 0, 0x2020740: 0}, code=WALK_CODE, stubs=WALK_STUBS, note='on a ground of eight strips; a node that must be touched not compared')

case('point_reachable', 0x12355E0, 0x12359B1, 'src/core/me_navigation.cpp:point_reachable', {**WALKER, 'air': 'PhysicsVolume'},
     [F('aimed', 'b', choices=[0]), F('seen', 'b'), *axes('at', -800, 800, far=False), *axes('point', -800, 800, far=False), *axes('goal.Location', -800, 800, far=False), *axes('self.Location', -800, 800, far=False), *WALKER_SIZE, *GROUND, F('air.bWaterVolume', 'b', choices=[0]),
      F('self.CMaxPathDistSq', 'f', choices=[bits(1440000.), bits(250000.)]), F('self.BaseEyeHeight', 'f', choices=[bits(60.)]), F('self.MaxJumpHeight', 'f', choices=[bits(60.)]), F('self.MaxFallSpeed', 'f', choices=[bits(1200.)]), F('self.AIMaxFallSpeedFactor', 'f', choices=[bits(1.)]), F('self.bCanWalk', 'b', choices=[1])],
     [('ret', 'b')], title='ATdBotPawn::pointReachable', args=['point+0', 'point+4', 'point+8', 'seen'], ret='b', blocks={'at': 12, 'point': 12}, readable=['at', 'point'], host_args=[], shape=lambda v, r: from_there(v, r), sample=3000,
     arrays={'manager.AIControllers': 1}, classes={'self': 0, 'air': 0}, refs={**WALKER_REFS, 'self.PhysicsVolume': 'air'}, globals={0x1FFBCA4: 0, 0x2020740: 0, 0x1FFBE80: 1}, code=WALK_CODE + [(0xF38370, 0xF38B45), (0xF38CD0, 0xF390B9), (0xB99630, 0xB99633), (0xB5F7A0, 0xB5F7A3)],
     stubs={**WALK_STUBS, 0xC15290: Stub('move him', 5, lambda m, this, args: stand_there(m, this, args))}, note='on a ground of eight strips')


def from_there(v, r):
    on_strips(v, r)
    for k in (0, 4, 8):
        v[f'self.Location+{k}'] = v[f'at+{k}']


# The node of a place.
NODES = [f'n{k}' for k in range(4)]
LINKS = {'s0': ('n0', 'n1'), 's1': ('n1', 'n0'), 's2': ('n2', 'n3')}
HELD = ['n0', 's0', 'n1', 'n2', 's2', 'n3']  # the order of the octree of our code; s1 shares the place of s0


def spot(v, key):
    return [real(v[f'{key}.Location+{4 * k}']) for k in range(3)]


def box_of(v, held, nodes=NODES, links=LINKS):
    """00FA1520: the box of a node, or the box of a link."""
    if held in nodes:
        at, half = spot(v, held), (real(v[f'c{held}.CollisionRadius']),) * 2 + (real(v[f'c{held}.CollisionHeight']),)
        return [at[k] - half[k] for k in range(3)], [at[k] + half[k] for k in range(3)]
    a, b = links[held]
    p, q = spot(v, a), spot(v, b)
    way = [q[k] - p[k] for k in range(3)]
    length = math.sqrt(sum(x * x for x in way))
    ra, rb, ha, hb = (real(v[f'c{n}.Collision{k}']) for k in ('Radius', 'Height') for n in (a, b))
    if not length > ra + rb:
        return None
    wide = [abs(way[1] / length * v[held + '.CollisionRadius']), abs(way[0] / length * v[held + '.CollisionRadius'])]
    low, high = min(p[2] - ha, q[2] - hb), max(p[2] - ha, q[2] - hb) + 2 * v[held + '.CollisionHeight']
    return [min(p[k], q[k]) - wide[k] for k in range(2)] + [low], [max(p[k], q[k]) + wide[k] for k in range(2)] + [high]


def one_cell(m, cell=HELD, nodes=NODES, links=LINKS):
    """The octree of the PC with one cell, and a memory for its answers."""
    v, at, held = m.log['values'], m.spans_by_label['octree'], []
    for h in cell:
        box = box_of(v, h, nodes, links)
        if box:
            m.uc.mem_write(m.spans_by_label['held_' + h], struct.pack('<6f', *box[0], *box[1]) + bytes(20) + struct.pack('<2I', m.objects[h], 1 if h in nodes else 2))
            held.append(m.spans_by_label['held_' + h])
    # the octree -> its root cell: no children, the entries. Then the memory manager: grow, free.
    m.uc.mem_write(at, struct.pack('<4I', at + 4, 0, at + 0x40, len(held)) + struct.pack('<5I', at + 0x14, 0, 0, 0x40ADD0, 0x404320))
    m.uc.mem_write(at + 0x40, struct.pack(f'<{len(held)}I', *held))
    m.uc.mem_write(m.spans_by_label['gworld'] + 0x124, struct.pack('<I', at))
    m.set_global(0x2018708, at + 0x10)
    m.writable.update(range(at + 0x80, at + 0x140))


def one_more(m, this, args):
    """FArray::Add of one entry."""
    data, count = struct.unpack('<2I', m.uc.mem_read(this, 8))
    m.uc.mem_write(this, struct.pack('<3I', data or m.spans_by_label['octree'] + 0x80, count + 1, 16))
    return count


OCTREE_CODE = [(0xEEEBB0, 0xEEEC6B), (0xEC3340, 0xEC3459), (0xEAA8A0, 0xEAA95D), (0xEC31A0, 0xEC3338), (0xFA0820, 0xFA0C29)]
OCTREE_STUBS = {0x40ADC0: Stub('one entry more', 3, one_more), 0x10DC290: Stub('room for more', 1, lambda m, this, args: 16), 0x40ADD0: Stub('grow', 3, lambda m, this, args: m.spans_by_label['octree'] + 0x100), 0x404320: Stub('free', 1, zero)}


def stand_there(m, this, args):
    """AActor FarMoveActor as a test: there is always room."""
    m.uc.mem_write(args[0] + 0xE8, bytes(m.uc.mem_read(args[1], 12)))
    return 1


def spawned(m, this, args):
    """The PC makes an anchor on the link that leads to its two ends. Ours takes the nearer end: so does this."""
    link = next(k for k in LINKS if m.objects[k] == m.uc.reg_read(ux.UC_X86_REG_ESI))
    v, (a, b) = m.log['values'], LINKS[link]
    at = [real(v[f'at+{4 * k}']) for k in range(3)]
    da, db = (sum((at[k] - spot(v, n)[k]) ** 2 for k in range(3)) for n in (a, b))
    return m.objects[b if db < da and not (v['start'] and b == 'n3') else a]


def corner_box(m, this, args):
    v, who = m.log['values'], 'goal' if this == m.objects['goal'] else 'self'
    at = struct.unpack('<3f', m.uc.mem_read(this + 0xE8, 12))
    r, h = (real(v[f'{"body" if who == "goal" else "cylinder"}.Collision{k}']) for k in ('Radius', 'Height'))
    m.uc.mem_write(args[0], struct.pack('<6fI', *(at[k] - (r, r, h)[k] for k in range(3)), *(at[k] + (r, r, h)[k] for k in range(3)), 1))
    return args[0]


def cost_of_link(m, this, args):
    """UReachSpec::CostFor, for its only use here: is its end blocked."""
    link = next(k for k in LINKS if m.objects[k] == this)
    return 10000000 if m.log['values'][LINKS[link][1] + '.bBlocked'] else 1


def cast_of(*kinds):
    def answer(m, this, args):
        at, = struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4, 4))
        return at if at in [m.objects[k] for k in kinds] else 0
    return Stub('is a', 0, answer)


def on_the_map(v, r):
    on_strips(v, r)
    for n in NODES:
        x, wide = r.uniform(-790, 790), r.choice((250, 250, 900))
        v[f'{n}.Location+0'], v[f'{n}.Location+4'] = bits(x), bits(r.uniform(-wide, wide))
        v[f'{n}.Location+8'] = bits(real(v[f'high{Ground.strip(x)}']) + 50. + r.choice((0., 0., 5., 60.)))
    if r.random() < .3:  # on a link
        a, b, t = spot(v, 'n0'), spot(v, 'n1'), r.uniform(-.1, 1.1)
        for k in range(2):
            v[f'at+{4 * k}'] = bits(a[k] + (b[k] - a[k]) * t + r.uniform(-25, 25))
        v['at+8'] = bits(real(v[f'high{Ground.strip(real(v["at+0"]))}']) + 90. + r.choice((0., 5., 100.)))
    for k in range(3):
        v[f'goal.Location+{4 * k}'] = v[f'at+{4 * k}']
        if v['start']:
            v[f'self.Location+{4 * k}'] = v[f'at+{4 * k}']


MAPS = {}


def on_a_map(*a, **k):
    MAPS[a[0]] = a, k
    case(*a, **k)


for name, goal, sense in (('start_node', None, 1), ('goal_node_pawn', 'TdPlayerPawn', 0), ('goal_node_place', None, 0)):
    who = dict(WALKER, **{'goal': 'TdPlayerPawn', 'player': 'TdPlayerController', 'level': 'WorldInfo', 'air': 'PhysicsVolume'}, **{n: 'PathNode' for n in NODES}, **{'c' + n: 'CylinderComponent' for n in NODES}, **{s: 'ReachSpec' for s in LINKS})
    on_a_map(name, 0xFB2340, 0xFB37C8, 'src/core/me_navigation.cpp:me_nearby_node', who,
         [F('start', 'b', choices=[sense]), F('aimed', 'b', choices=[int(bool(goal))]), F('look', 'b', choices=[0]), *axes('at', -800, 800, far=False), *axes('point', -800, 800, far=False), *axes('goal.Location', -800, 800, far=False), *axes('self.Location', -800, 800, far=False),
          *[f for f in WALKER_SIZE if not f.key.startswith('goal.')], *GROUND, *[f for a in (0, 4) for f in [F(f'self.Velocity+{a}', 'f', choices=[bits(0.), bits(0.), bits(300.)])]], F('goal.Physics', 'y', choices=[1, 1, 4]), F('goal.PhysicsVolume', 'r:n0', choices=[0]), F('goal.bDeleteMe', 'b', choices=[0]), F('air.bWaterVolume', 'b', choices=[0]),
          F('self.CMaxPathDistSq', 'f', choices=[bits(1440000.)]), F('self.BaseEyeHeight', 'f', choices=[bits(60.)]), F('self.MeleeRange', 'f', choices=[0, bits(40.)]), F('self.MaxJumpHeight', 'f', choices=[bits(60.)]), F('self.MaxFallSpeed', 'f', choices=[bits(1200.)]), F('self.AIMaxFallSpeedFactor', 'f', choices=[bits(1.)]),
          F('self.bCanWalk', 'b', choices=[1]), F('self.bCanDoTakedownMoves', 'b', choices=[0]), F('self.Anchor', 'r:n0', choices=[0, 0, 1] if goal else [0]), F('self.bForceKeepAnchor', 'b', choices=[1]), *axes('player.FailedPathStart', 9000, 9001, far=False),
          *[x for n in NODES for x in (*axes(f'{n}.Location', -800, 800, far=False), F(f'c{n}.CollisionRadius', 'f', choices=[bits(50.)]), F(f'c{n}.CollisionHeight', 'f', choices=[bits(50.)]),
                                       *[F(f'{n}.{k}', 'b', choices=c) for k, c in (('bBlocked', [0, 0, 0, 0, 1]), ('bFlyingPreferred', [0]), ('bDestinationOnly', [0, 0, 0, 0, 1]), ('bSourceOnly', [0, 0, 0, 0, 1]), ('bMakeSourceOnly', [0]), ('bSpecialMove', [0, 0, 0, 0, 1]),
                                                                                     ('bCollideActors', [0]), ('bBlockActors', [0]), ('bMustTouchToReach', [0]), ('bCanWalkOnToReach', [0]), ('bDeleteMe', [0]))], F(f'{n}.Physics', 'y', choices=[0]), F(f'{n}.PhysicsVolume', 'r:n0', choices=[0]))],
          *[x for s in LINKS for x in (F(f'{s}.CollisionRadius', 'i', choices=[40, 40, 40, 25]), F(f'{s}.CollisionHeight', 'i', choices=[100]), F(f'{s}.reachFlags', 'i', choices=[1, 1, 1, 9]), F(f'{s}.MaxLandingVelocity', 'i', choices=[0]), F(f'{s}.Distance', 'i', choices=[300]), F(f'{s}.bAddToNavigationOctree', 'b', choices=[1]))],
          F('n3.nextNavigationPoint', 'r:n0', choices=[0]), F('level.TimeSeconds', 'f', choices=[0])],
         [('ret', 'b'), *[('ret=' + n, 'i') for n in NODES], ('away+0', 'f'), ('self.LastAnchor', 'r:n0'), ('self.LastValidAnchorTime', 'f')], title='APawn::GetBestNode (our name), the node ' + {'start_node': 'where he starts', 'goal_node_pawn': 'near a pawn', 'goal_node_place': 'near a place'}[name],
         args=['&goal' if goal else ('aimed', 'goal') if not sense else '&self', '&at', 'start', 'look', '&away'], ret='b', host='nearby_node', host_args=[], shape=on_the_map, setup=one_cell, sample=3000, near={'away+0': .01},
         blocks={'at': 12, 'point': 12, 'away': 4, 'octree': 0x140, 'gworld': 0x130, **{'held_' + h: 0x40 for h in HELD}}, readable=['at', 'octree', 'gworld', *['held_' + h for h in HELD]],
         arrays={'manager.AIControllers': 1, 'n0.PathList': 1, 'n1.PathList': 1, 'n2.PathList': 1, 'n3.PathList': 0}, classes={'self': 0, 'goal': 0, 'air': 0, **{n: 0 for n in NODES}},
         refs={**WALKER_REFS, 'goal.Controller': 'player', 'self.PhysicsVolume': 'air', 'level.NavigationPointList': 'n0', **{f'n{k}.nextNavigationPoint': f'n{k + 1}' for k in range(3)}, **{f'{n}.{c}': 'c' + n for n in NODES for c in ('CylinderComponent', 'CollisionComponent')},
               **{f'{s}.{k}': e for s, ends in LINKS.items() for k, e in zip(('Start', 'End'), ends)}, 'n0.PathList[0]': 's0', 'n1.PathList[0]': 's1', 'n2.PathList[0]': 's2', 's0.NavOctreeObject': 'held_s0', 's2.NavOctreeObject': 'held_s2'},
         globals={0x1FFBCA4: 'gworld', 0x2020740: 0, 0x1FFBE04: 1, 0x1FFBE5C: 1, 0x1FFBE80: 1, 0x1FFD9B8: 1, 0x1F78AA0: 0, 0x2018708: 0}, scratch={0: 4},
         code=WALK_CODE + [(0xF38370, 0xF38B45), (0xF2E610, 0xF2E645), (0xFAF1A0, 0xFAF299), (0xFB0540, 0xFB071E), (0xFB0720, 0xFB0B24), (0xEAEC30, 0xEAEC99), (0x1232680, 0x12326B5), (0xEAB0B0, 0xEAB100), (0x1233200, 0x12332DA), (0x1237D70, 0x12385B8), (0x12355E0, 0x12359B1),
                           (0xF38CD0, 0xF390B9), *OCTREE_CODE, (0xFA94D0, 0xFA9519), (0xF316F0, 0xF317FB), (0x545E70, 0x545EC1), (0xB99630, 0xB99633), (0xB5F7A0, 0xB5F7A3)],
         stubs={**WALK_STUBS, 0xF9FAF0: Stub('cost of a link', 1, cost_of_link), **OCTREE_STUBS, 0xC15290: Stub('move him', 5, stand_there), 0x408930: Stub('is a', 1, zero), 0xAE3F60: Stub('a class', 0, zero),
                0x1112BB0: Stub('a class', 0, zero), 0xC156A0: Stub('make an anchor', 11, spawned), 0xFB1EA0: Stub('join the anchor', 4, zero), 0xEB00E0: cast_of(), 0x5960A0: cast_of(*NODES), 0xEB0320: cast_of(), 0xB938B0: Stub('his box', 2, corner_box), 0xF36D80: Stub('his size', 2, size_of_goal),
                0x1232810: Stub('take the anchor', 1, zero), 0xB83190: Stub('time', 0, zero, 'f')}, note='four nodes and three links on a ground of eight strips. Where the PC makes an anchor on a link, the nearer end is compared')


# Can he walk to an actor: his own question, with the anchor, the ray of his eyes and what falls.
def toward_goal(v, r):
    on_the_map(v, r)
    there = [real(v[f'n0.Location+{4 * k}']) + (r.uniform(-20, 20) if k < 2 else 40.) for k in range(3)] if r.random() < .5 else [real(v[f'point+{4 * k}']) for k in range(3)]
    for k in range(3):
        v[f'self.Location+{4 * k}'] = v[f'at+{4 * k}'] = bits(there[k])
    if r.random() < .15:
        for k in range(2):
            v[f'n1.Location+{4 * k}'] = bits(there[k] + r.uniform(-60, 60))
    if v['goal.Physics'] == 2:
        v['goal.Location+8'] = bits(real(v['goal.Location+8']) + r.uniform(0, 450))


def on_the_ground_or_under(m, this, args):
    a, b = (list(vector(m, at)) for at in (args[3], args[2]))
    if args[4] != 0x2086 or a[:2] != b[:2] or any(vector(m, args[5])):
        return on_the_ground(m, this, args)
    a, b = [real(x) for x in a], [real(x) for x in b]  # what is under a goal that falls: as a ray meets it
    hit = Ground(m.log['values']).sweep(a, b, 0.)
    t, at, slope = hit or (1., b, 0.)
    if hit:
        t, at = pulled_back(t, a, b)
    m.uc.mem_write(args[0] + 4, struct.pack('<I7f', m.objects['wall'] if hit else 0, *at, 0., 0., slope, t))
    return int(not hit)


_a, _k = MAPS['goal_node_pawn']
for name, who in (('reach_pawn', 'goal'), ('reach_node', 'n1')):
    case(name, 0x1237D70, 0x12385B8, 'src/core/me_navigation.cpp:me_bot_actor_reachable', _a[4],
         [f for f in _a[5] if f.key not in ('goal.Physics', 'self.Anchor')] + [F('goal.Physics', 'y', choices=[1, 1, 2, 4]), F('self.Anchor', 'r:n0'), *[f for n in NODES for f in (F(f'{n}.NetworkID', 'i', -1, 9), F(n + '.AnchoredPawn', 'r:self'))]],
         [('ret', 'b'), *[(f'self.{k}', 'r:n0') for k in ('Anchor', 'LastAnchor')], ('self.LastAnchorNetworkId', 'i'), ('self.LastValidAnchorTime', 'f'),
          *[x for n in NODES for x in ((n + '.AnchoredPawn', 'r:self'), (n + '.LastAnchoredPawnTime', 'f'))]],
         **{**_k, 'title': 'ATdBotPawn::actorReachable, can he walk to ' + ('the player' if who == 'goal' else 'a node'), 'args': ['&' + who, 0, 0], 'host': name, 'shape': toward_goal, 'near': {},
            'code': _k['code'] + [(0x1232810, 0x123282D), (0xF2E0D0, 0xF2E159), (0xB5F780, 0xB5F783)], 'stubs': {**{a: s for a, s in _k['stubs'].items() if a != 0x1232810}, 0xC14910: Stub('the ground', 7, on_the_ground_or_under)},
            'note': 'four nodes and three links on a ground of eight strips; water, ladders and flight are left out, the cost of a link says only if its end is blocked'})

# What a blast gives to one body. Five addresses that the case never runs stand for the functions of the body, two for those of C.
GET_BODY = 0xD42E20  # the slot of a StaticMeshComponent
BODY = {0x74: 0xFE1040, 0x16C: 0xFE10C0, 0xAC: 0xF7F0B0, 0x120: 0xFE1140, 0x15C: 0xFE11C0}
IS_NAN, IS_FINITE = 0xFE1240, 0xFE12C0


def centre_of_mass(m, this, args):
    m.uc.mem_write(args[0], struct.pack('<3I', *(m.log['values'][f'centre+{4 * k}'] for k in range(3))))
    return args[0]


def give_impulse(m, this, args):
    if args[1] != (2 if m.log['values']['velocity'] else 1) or args[2] != 1:
        raise BenchFailure('another kind of push')
    for k, v in enumerate(vector(m, args[0])):
        m.log['event.' + 'xyz'[k]] = v


case('radial_impulse', 0xD45C80, 0xD45CFB, 'src/core/me_rigid_body.cpp', {'self': 'StaticMeshComponent'},
     [*axes('origin', -3000, 3000), F('radius', 'f', 0, 8000), F('strength', 'f', -2000, 2000), F('falloff', 'i', choices=[0, 1]), F('velocity', 'b'), F('self.bIgnoreRadialImpulse', 'b', choices=[0]), F('self.StaticMesh', 'r:self', choices=[0]),
      *axes('centre', -60, 60)],
     [(f'event.{k}', 'f') for k in 'xyz'], title='UPrimitiveComponent::AddRadialImpulse', args=['&origin', 'radius', 'strength', 'falloff', 'velocity'],
     host_args=[], blocks={'origin': 12, 'body': 4, 'body_table': 0x180}, readable=['origin', 'body', 'body_table'], refs={'body+0': 'body_table'},
     words={f'body_table+{k}': v for k, v in BODY.items()}, code=[(0xD44FB0, 0xD450F4), (0xF8C510, 0xF8C549), (0xD42960, 0xD429FB), (0x6BF3F0, 0x6BF404)],
     globals={0x1A8B694: IS_NAN, 0x1A8B690: IS_FINITE},
     stubs={GET_BODY: Stub('the body', 2, lambda m, t, a: m.spans_by_label['body']), BODY[0x74]: Stub('it moves', 0, lambda m, t, a: 1),
            BODY[0x16C]: Stub('it is not held', 1, lambda m, t, a: 0), BODY[0xAC]: Stub('centre of mass', 1, centre_of_mass),
            BODY[0x120]: Stub('push', 3, give_impulse), BODY[0x15C]: Stub('wake', 1, lambda m, t, a: 0),
            IS_NAN: Stub('not a number', 0, lambda m, t, a: 0), IS_FINITE: Stub('finite', 0, lambda m, t, a: 1)})



# The orders at the start of the walk of a guard: he stands up, he has landed, he lets nodes go.
STEPS = [f'node{k}' for k in range(3)]


def route_of(m):
    v = m.log['values']
    at = m.objects['bot'] + m.layout.fields('TdAIController')['RouteCache'][0]
    data, = struct.unpack('<I', m.uc.mem_read(at, 4))
    m.uc.mem_write(data, struct.pack('<3I', *[m.objects[n] for n in STEPS]))
    m.uc.mem_write(at + 4, struct.pack('<2i', v['count'], 3))
    m.log.update(dropped=0, anchored=0)


def let_go(m, this, args):
    first, count, size, _ = args
    data, num = struct.unpack('<Ii', m.uc.mem_read(this, 8))
    if (first, count, size) != (0, 1, 4) or num < 1:
        raise BenchFailure(f'removes {count} from {first} of {num}')
    m.uc.mem_write(data, bytes(m.uc.mem_read(data + 4, 4 * (num - 1))))
    m.uc.mem_write(this + 4, struct.pack('<i', num - 1))
    m.log['dropped'] += 1


def leave_node(m, this, args):
    at = this + m.layout.fields('NavigationPoint')['UsageCount'][0]
    users, = struct.unpack('<i', m.uc.mem_read(at, 4))
    m.uc.mem_write(at, struct.pack('<i', users - (users > 0)))


def take_anchor(m, this, args):
    m.log['anchored'] = 4 * m.log['anchored'] + 1 + [m.objects[n] for n in STEPS].index(args[0])


def way_clear(m, this, args):
    at = [m.objects[n] + m.layout.fields('NavigationPoint')['Location'][0] for n in STEPS]
    return m.log['values'][f'clear{at.index(args[0])}']


def crouch_event(m, this, args):
    flag, = struct.unpack('<I', m.uc.mem_read(args[1], 4))
    if args[0] != 0x1002 or flag:
        raise BenchFailure(f'event {args[0]:x} with {flag}')
    m.log['event.Crouch'] = m.log.get('event.Crouch', 0) + 1


def few(key, *choices):
    return F(key, 'b', choices=choices or (0, 0, 0, 1))


def along_route(v, r):
    for n in STEPS:
        a, d = r.uniform(-math.pi, math.pi), r.choice((r.uniform(0, 400), r.uniform(190, 210)))
        for k, x in enumerate((d * math.cos(a), d * math.sin(a), r.choice((0., r.uniform(-80, 80))))):
            v[f'{n}.Location+{4 * k}'] = bits(real(v[f'self.Location+{4 * k}']) + x)


GUARD = {'self': 'TdBotPawn', 'bot': 'TdAIController', 'animation': 'TdAIAnimationController', 'goal': 'NavigationPoint', 'old': 'NavigationPoint',
         'node0': 'TdMoveNode', 'node1': 'NavigationPoint', 'node2': 'TdMoveNode', 'spec0': 'TdReachSpec', 'spec1': 'ReachSpec'}
ROUTE_IN = [F('count', 'i', choices=[0, 1, 2, 3]), F('bot.MoveGoal', 'r:goal'), F('self.MovementState', 'y', choices=[1, 1, 1, 16]), few('spec0.bIsSkippable', 0, 1, 1),
            *[few(f'{n}.bIsSkippable', 0, 1, 1, 1) for n in STEPS]]
DROP_IN = [F('bot.MoveTarget', 'r:node0'), F('bot.OldMoveTarget', 'r:old'), few('bot.bSkipPathFind'), few('self.bForceKeepAnchor'), few('self.bRunPastNode'), F('bot.UpdatePathInFrames', 'i', 0, 3),
           few('node0.bIsSpecialMove', 0, 1), few('node1.bIsSpecialMove', 0), few('node2.bIsSpecialMove', 0, 1), few('node0.bForceNewPath', 0, 1), few('node2.bForceNewPath', 0, 1),
           *[F(f'{n}.UsageCount', 'i', 0, 2) for n in STEPS]]
LAND_IN = [*axes('self.Location', -3000, 3000, far=False), F('self.Rotation+0', 'i', choices=[0, 0, 2000, 0xFFFFEC78]), F('self.Rotation+4', 'i', -70000, 70000), F('self.Rotation+8', 'i', choices=[0]),
           *[x for n in STEPS for x in axes(n + '.Location', -3000, 3000, far=False)], *[few(f'clear{k}', 0, 1, 1, 1) for k in range(3)]]
DROP_OUT = [('dropped', 'i'), ('anchored', 'i'), ('bot.MoveTarget', 'r:node0'), ('bot.OldMoveTarget', 'r:old'), ('bot.bSkipPathFind', 'b'), ('self.bForceKeepAnchor', 'b'), ('self.bRunPastNode', 'b'),
            ('bot.UpdatePathInFrames', 'i'), *[(f'{n}.UsageCount', 'i') for n in STEPS]]
ON_ROUTE = dict(arrays={'bot.RouteCache': 3, 'node0.PathList': 1, 'node1.PathList': 1, 'node2.PathList': 0},
             refs={'self.myController': 'bot', 'bot.Pawn': 'self', 'bot.myPawn': 'self', 'node0.PathList[0]': 'spec0', 'node1.PathList[0]': 'spec1',
                   'spec0.Start': 'node0', 'spec0.End': 'node1', 'spec1.Start': 'node1', 'spec1.End': 'node2', **{f'bot.RouteCache[{k}]': n for k, n in enumerate(STEPS)}}, setup=route_of,
             tables={SINES: SINE_TABLE}, code=[(0x11EF480, 0x11EF575), (0x11EE920, 0x11EE9EE), (0x11EFCA0, 0x11EFDF9), (0xEAB0B0, 0xEAB0F7), (0x1172060, 0x1172130), (0x4A0D70, 0x4A0F10),
                                               (0x1232F80, 0x1232FB4), (0x1232FC0, 0x1232FD0), (0x120CF90, 0x120CF9D), (0x120D170, 0x120D1CA), (0xF2E980, 0xF2E9BB), (0x12326F0, 0x123272D), (0x1233F10, 0x12341FB)],
             stubs={0x1232810: Stub('take the anchor', 1, take_anchor), 0xEB53D0: Stub('leave the node', 1, leave_node), 0x10DE6C0: Stub('remove', 4, let_go), 0x11E91F0: Stub('a clear way', 1, way_clear),
                    0x11EB900: cast_of('node0', 'node2'), 0x11EB8A0: cast_of('spec0'), 0x5960A0: cast_of(*STEPS), 0x12B1760: Stub('no custom animation', 1, zero),
                    0x11090D0: Stub('find a script function', 3, lambda m, this, args: args[0]), 0xB8E5D0: Stub('run it', 3, crouch_event)})
case('first_of_route', 0x11EAA40, 0x11EAA59, 'src/core/me_path.cpp:route_node', GUARD, [F('count', 'i', choices=[0, 1, 2, 3])], [(f'ret={n}', 'i') for n in STEPS],
     title='ATdAIController::SetPath, the first node of the route', this='bot', ret='i', args=[0], host_args=[], **ON_ROUTE)
case('skip_node', 0x11EE920, 0x11EE9EE, 'src/core/me_path.cpp:can_skip_node', GUARD, [F('marked', 'b'), *ROUTE_IN], [('ret', 'b')], title='ATdAIController::CanSkipPathNode',
     this='bot', args=['marked'], ret='b', host_args=[], **ON_ROUTE)
case('drop_node', 0x11EF480, 0x11EF575, 'src/core/me_path.cpp:drop_node', GUARD, [F('count', 'i', choices=[0, 1, 2, 3]), *DROP_IN], DROP_OUT, title='ATdAIController (our name: DropNode), the first node of the route is done',
     this='bot', host_args=[], **ON_ROUTE)
case('landed_nodes', 0x11EFCA0, 0x11EFDF9, 'src/core/me_path.cpp:drop_landed_nodes', GUARD, [*ROUTE_IN, *DROP_IN, *LAND_IN], DROP_OUT, title='ATdAIController (our name: DropLandedNodes), the nodes that a landing has passed',
     this='bot', host_args=[], shape=along_route, note='the two rays of the way are an answer of the case', **ON_ROUTE)
case('move_orders', 0x1238760, 0x1238DD5, 'src/core/me_path.cpp:walk_toward', GUARD,
     [*ROUTE_IN, *DROP_IN, *LAND_IN, F('self.ThisTick', 'f', choices=[0, bits(5e-7), bits(.033), bits(.033), bits(.016)]), F('animation.AnimationState', 'y', choices=[0, 0, 0, 1, 2]),
      F('self.Controller', 'r:bot', choices=[1, 1, 1, 1, 0]), few('self.bAIIgnoreMoveInput', 0, 0, 0, 0, 1), few('self.bCanDoTakedownMoves', 0), few('bot.bForceMoveTowardToReturn', 0, 0, 0, 0, 1),
      *[few('bot.' + k) for k in ('bMoveJustFinished', 'bLandingDone', 'bWaitForRotation', 'bFirstMoveTowards', 'bClearFirstMoveTowards', 'bAdjusting', 'bStopMoveToGoal')],
      few('self.bHasStoppedAtFinalGoal'), F('self.DesiredRotation+4', 'i', -70000, 70000), F('self.AllowedYawError', 'i', choices=[2000, 20000]), F('bot.MoveTimer', 'f', -1, 3),
      F('self.Physics', 'y', choices=[0, 2]), *axes('point', -3000, 3000, far=False)],
     [('ret', 'b'), ('event.Crouch', 'i'), *DROP_OUT, *[('bot.' + k, 'b') for k in ('bForceMoveTowardToReturn', 'bMoveJustFinished', 'bLandingDone', 'bWaitForRotation', 'bFirstMoveTowards',
      'bClearFirstMoveTowards', 'bStopMoveToGoal')], ('self.bHasStoppedAtFinalGoal', 'b'), ('bot.MoveTimer', 'f')],
     title='ATdBotPawn::moveToward, the orders before the walk', args=['&point', '&node0'], ret='b', blocks={'point': 12}, readable=['point'], host_args=[], shape=along_route,
     globals={0x20558B4: 0x1002, 0x20558B8: 0}, classes={'self': 0}, note='he does not walk yet (Physics 0 or 2): each step of the walk has its own case. He is never on his way down or up',
     **{**ON_ROUTE, 'refs': {**ON_ROUTE['refs'], 'self.myAnimationController': 'animation', 'animation.AiPawn': 'self'}})
def noted_as(name):
    def f(m, this, args):
        m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
        return 0
    return f


# The end of the step of a walk. Each step before it has its own case, and says here that he goes on.
def aimed(m, this, args):
    m.uc.mem_write(args[0], struct.pack('<I', m.log['values']['aim'] & 0xFFFFFFFF))


def looks_and_walks(v, r):
    """A place of his order at some distance, his body mostly level, on his way or turned away from it."""
    a, d = r.uniform(-math.pi, math.pi), r.uniform(30, 1500)
    for k, x in enumerate((d * math.cos(a), d * math.sin(a), r.choice((0., 0., r.uniform(-60, 60))))):
        v[f'point+{4 * k}'] = bits(real(v[f'self.Location+{4 * k}']) + x)
    v['aim'] = int((a + r.uniform(-.4, .4)) * 32768 / math.pi) & 0xFFFFFFFF
    b, speed = r.choice((a, a + r.uniform(-1, 1), r.uniform(-math.pi, math.pi))), r.choice((0., 200., 500., r.uniform(0, 600)))
    for k, (x, y) in enumerate(((math.cos(b), math.cos(b) * speed), (math.sin(b), math.sin(b) * speed), (0., 0.))):
        v[f'self.DirectionOfMovement+{4 * k}'], v[f'self.Velocity+{4 * k}'] = bits(x), bits(y)


case('walk_on', 0x1238760, 0x1238DD5, 'src/core/me_path.cpp:steer', {'self': 'TdBotPawn', 'bot': 'TdAIController', 'focus': 'TdFocusHandler', 'animation': 'TdAIAnimationController', 'goal': 'NavigationPoint'},
     [*axes('self.Location', -3000, 3000, far=False), *axes('point', -3000, 3000, far=False), F('aim', 'i', -32768, 32767), F('focus.CurrentFocus', 'y', 0, 5), F('self.MovementState', 'y', choices=[1, 1, 1, 41, 42, 43, 44]),
      F('self.ThisTick', 'f', choices=[bits(1 / 30), bits(1 / 60), bits(.05)]), F('self.SavedRotationTime', 'f', 0, .003, far=False), F('self.Rotation+0', 'i', choices=[0, 0, 0, 2000]), F('self.Rotation+4', 'i', 0, 65535), F('self.Rotation+8', 'i', choices=[0]),
      *axes('self.DirectionOfMovement', -1, 1, far=False), *axes('self.Velocity', -500, 500, far=False), F('self.CurrentRotationSpeed', 'i', -20000, 20000), F('self.DeltaRotation', 'i', -1400, 1400), few('self.bIsWalking', 0, 1), few('self.bIsSlowWalking'),
      few('bot.bFirstMoveTowards', 0, 1), few('bot.bUseMomentum', 0, 1), F('self.Physics', 'y', choices=[1]), F('animation.AnimationState', 'y', choices=[0]), *[few(k, 0) for k in ('self.bCanDoTakedownMoves', 'self.bAIIgnoreMoveInput', 'self.bHasStoppedAtFinalGoal', 'bot.bForceMoveTowardToReturn', 'bot.bMoveJustFinished', 'bot.bLandingDone', 'bot.bWaitForRotation', 'bot.bIsWalkingToNode',
        'bot.bClearFirstMoveTowards', 'bot.bAdjusting', 'bot.bStopMoveToGoal')], F('bot.MoveTarget', 'r:goal', choices=[0]),
      *[F('self.' + k, 'f', choices=[bits(x)]) for k, x in (('AnimationWalkSpeed', 200.), ('AnimationRunSpeed', 500.), ('StandToWalk', .35), ('WalkToRun', .5), ('RunToWalk', .5))],
      *[F('self.' + k, 'i', choices=[x]) for k, x in (('MaxRotationSpeed', 36000), ('DiffForMaxRotationSpeed', 30), ('MinRotationAcceleration', 100000), ('MaxRotationAcceleration', 400000), ('RotationSpeedDiffForMaxAcceleration', 20000), ('TurnFrictionTweak', 7))]],
     [('event.first', 'i'), ('event.pass', 'i'), *[(f'self.{k}+{4 * n}', 'i') for k in ('Rotation', 'DesiredRotation') for n in range(3)], *[(f'self.{k}+{4 * n}', 'f') for k in ('DirectionOfMovement', 'Acceleration') for n in range(3)],
      ('self.CurrentRotationSpeed', 'i'), ('self.DeltaRotation', 'i'), ('self.SavedRotationTime', 'f')],
     title='ATdBotPawn::moveToward, the end of the step: his body and his speed', near={**{f'self.{k}+{4 * n}': 4 for k in ('Rotation', 'DesiredRotation') for n in range(3)}, **{f'self.DirectionOfMovement+{4 * n}': 4e-4 for n in range(3)},
      **{f'self.Acceleration+{4 * n}': 26 for n in range(3)}, 'self.CurrentRotationSpeed': 18, 'self.DeltaRotation': 7}, args=['&point', 0], ignored={'bot.bSkipReachableTest': 'before the walk, compared in move_orders'}, blocks={'point': 12}, readable=['point'], host_args=[], shape=looks_and_walks,
     refs={'self.myController': 'bot', 'self.Controller': 'bot', 'bot.Pawn': 'self', 'bot.myPawn': 'self', 'bot.PawnFocus': 'focus', 'self.myAnimationController': 'animation', 'animation.AiPawn': 'self'}, classes={'self': 0},
     tables={SINES: SINE_TABLE}, globals={0x20558B4: 0x1002, 0x20558B8: 0, 0x1F75D44: 200},
     code=[(0x1172060, 0x1172130), (0x4A0D70, 0x4A0F10), (0x1232F80, 0x1232FB4), (0x1232FC0, 0x1232FD0), (0x120CF90, 0x120CF9D), (0x120D170, 0x120D1CA), (0x12326F0, 0x123272D), (0x1233F10, 0x12341FB), (0x11E7E40, 0x11E7E55), (0x1239820, 0x1239838),
           (0x1234FE0, 0x12351D4), (0x12351E0, 0x12352F3), (0x1235300, 0x12355D4), (0x116E670, 0x116E6CE), (0xEEDC30, 0xEEDC93)],
     stubs={0x12349E0: Stub('the place he steers to', 3, aimed), 0x1234200: Stub('lines up', 2, zero), 0x1237600: Stub('begins', 2, zero), 0x1237BA0: Stub('stops', 2, zero), 0x1232730: Stub('is there', 2, zero), 0x1234440: Stub('turns round', 2, zero),
            0x1234660: Stub('can get there', 3, lambda *a: 1), 0x12347C0: Stub('the next node on the first leg', 2, noted_as('first')), 0x1234D10: Stub('the next node', 2, noted_as('pass')), 0x12B1760: Stub('no custom animation', 1, zero),
            0xEEF970: Stub('turn', 3, lambda m, this, args: m.uc.mem_write(this + 0xF4, struct.pack('<3I', *args)) or 1)},
     note='each step before the turn of his body answers that he goes on, and has its own case. On 4 of 4000 inputs the turn ends one place of the sine table away, and his speed with it')
SHE_LOOKS = 0x1003  # the names of three script functions, as the case gives them


def script_call(m, this, args):
    what, flag = args[0], m.uc.mem_read(args[1], 1)[0]
    if this != m.objects['self'] or (what, flag) not in ((SHE_LOOKS + 1, 1), (SHE_LOOKS + 2, 0)):
        raise BenchFailure(f'event {what:x} with {flag}')
    name = 'event.' + ('SetMove', 'SetWalking')[what - SHE_LOOKS - 1]
    m.log[name] = m.log.get(name, 0) + 1


def her_view(m, this, args):
    v = m.log['values']
    if this != m.objects['she']:
        raise BenchFailure('the view of another player')
    for at, k in zip(args, ('eye', 'look')):
        m.uc.mem_write(at, struct.pack('<3I', *[v[f'{k}+{4 * n}'] for n in range(3)]))


def test_place(m, this, args):
    """FarMoveActor as a test: finds a place near the wanted one, and does move him there."""
    actor, to, test, unchecked, attached = args
    v = m.log['values']
    if (actor, test, unchecked, attached) != (m.objects['self'], 1, 0, 0):
        raise BenchFailure('another kind of move')
    if v['fits']:
        x, y, z = struct.unpack('<3f', m.uc.mem_read(to, 12))
        m.uc.mem_write(actor + 0xE8, struct.pack('<3f', x, y, f32(z + real(v['lift']))))
    return v['fits']


def behind_her(v, r):
    along_route(v, r)
    a = r.uniform(-math.pi, math.pi)
    d = r.choice((0., r.uniform(0, 300), r.uniform(300, 3000)))
    for k, x in enumerate((d * math.cos(a), d * math.sin(a), r.uniform(-200, 200))):
        v[f'eye+{4 * k}'] = bits(real(v[f'node0.Location+{4 * k}']) + x)
    if r.random() < .8:
        v['look+4'] = int((a + r.uniform(-1.5, 1.5)) * 32768 / math.pi) & 0xFFFFFFFF
    if r.random() < .5:
        d = r.uniform(50, 700)
        for n, m in (('node1', 'node0'), ('node2', 'node1')):
            b = r.uniform(-.8, .8)
            for k, x in enumerate((d * math.cos(b), d * math.sin(b), r.uniform(-60, 60))):
                v[f'{n}.Location+{4 * k}'] = bits(real(v[f'{m}.Location+{4 * k}']) + x)


case('runs_unseen', 0x1237090, 0x12375FB, 'src/core/me_path.cpp:runs_unseen', {**GUARD, 'she': 'TdPlayerController'},
     [F('count', 'i', choices=[3, 3, 3, 3, 3, 2, 1, 0]), *[f for f in ROUTE_IN if f.key not in ('count', 'self.MovementState')], *[f for f in DROP_IN if f.key != 'node1.bIsSpecialMove' and 'UsageCount' not in f.key], *[f for f in LAND_IN if 'clear' not in f.key],
      F('bot.TimeSincePlayerLookedAtMe', 'f', choices=[bits(x) for x in (1.01, 1.5, 4., 30., 9., 1., .4)]), few('node1.bIsSpecialMove', 1, 1, 1, 1, 0), few('old.bIsSpecialMove', 0, 0, 0, 0, 0, 1), F('self.Anchor', 'r:old', choices=[1, 1, 1, 1, 1, 0]),
      *[F(f'{n}.UsageCount', 'i', choices=[1] * 9 + [0, 2]) for n in STEPS], *axes('eye', -3000, 3000, far=False), F('look+0', 'i', choices=[0, 3000, 0xFFFFEC78, 60000]), F('look+4', 'i', -70000, 70000), F('look+8', 'i', choices=[0]),
      F('fits', 'i', choices=[1, 1, 1, 1, 1, 1, 0]), F('lift', 'f', choices=[0, 0, bits(12.5)]), few('node2.bNeedsVelocityToTrigger', 1, 1, 0), few('node2.bForceWalkToStartNode', 0, 0, 1), F('self.CurrentWalkingState', 'y', choices=[0, 2, 4]),
      F('self.AnimationRunSpeed', 'f', choices=[bits(511.3), bits(600.)]), F('self.AnimationWalkSpeed', 'f', choices=[bits(97.2), bits(170.)]), *axes('self.Acceleration', -2048, 2048, far=False), *axes('self.Velocity', -600, 600, far=False),
      few('bot.bIsWalkingToNode'), few('bot.bWaitForRotation'), few('bot.bMoveJustFinished', 0, 1), F('self.CurrentRotationSpeed', 'i', -20000, 20000), *axes('self.DirectionOfMovement', -1, 1, far=False)],
     [('ret', 'b'), ('event.SetMove', 'i'), ('event.SetWalking', 'i'), *DROP_OUT, *[(f'self.{k}+{4 * n}', 'f') for k in ('Location', 'Acceleration', 'Velocity', 'DirectionOfMovement') for n in range(3)], *[(f'self.Rotation+{4 * n}', 'i') for n in range(3)],
      ('self.CurrentRotationSpeed', 'i'), *[('bot.' + k, 'b') for k in ('bIsWalkingToNode', 'bWaitForRotation', 'bMoveJustFinished')]],
     title='ATdBotPawn (our name: RunsUnseen), a runner whom she does not see stands at his next node at once', ret='b', host_args=[], shape=behind_her, blocks={'eye': 12, 'look': 12},
     globals={0x1FFBCA4: 0, 0x20555D0: SHE_LOOKS + 1, 0x20555D4: 0, 0x1FF9250: SHE_LOOKS + 2, 0x1FF9254: 0},
     note='which of the two speeds he gets is asked of the PC function 0x011ed320, for the second node; no node of the case is a grab and heave',
     **{**ON_ROUTE, 'refs': {**ON_ROUTE['refs'], 'bot.PlayerController': 'she'},
        'code': ON_ROUTE['code'] + [(0xEAA4A0, 0xEAA4A7), (0x116E670, 0x116E6CE), (0x1232EE0, 0x1232F3F), (0x11ED320, 0x11ED909), (0x11E7C00, 0x11E7C9B), (0x11E7E40, 0x11E7E55), (0x11EE270, 0x11EE3D3)],
        'stubs': {**ON_ROUTE['stubs'], 0x5D94F0: Stub('where she looks from', 2, her_view), 0xC15290: Stub('a place for him', 5, test_place), 0x11EB960: Stub('is a grab and heave', 0, zero), 0xB8E5D0: Stub('run it', 3, script_call),
                  0xEEF970: Stub('turn', 3, lambda m, this, args: m.uc.mem_write(this + 0xF4, struct.pack('<3I', *args)) or 1)}})
case('under_the_place', 0x1234660, 0x12347B5, 'src/core/me_path.cpp:out_of_reach', {'self': 'TdBotPawn', 'bot': 'TdAIController', 'cylinder': 'CylinderComponent', 'goal': 'NavigationPoint'},
     [F('aimed', 'b'), *[F(f'delta+{k}', 'f', -60, 60, edges=[34]) for k in (0, 4)], F('delta+8', 'f', choices=[0]), *axes('point', -3000, 3000, far=False), F('cylinder.CollisionRadius', 'f', choices=[bits(34.), bits(20.)]),
      F('cylinder.CollisionHeight', 'f', choices=[bits(90.)]), F('self.MaxStepHeight', 'f', choices=[bits(35.)]), F('self.Physics', 'y', choices=[1])], [('ret', 'b')],
     title='ATdBotPawn (our name: UnderThePlace), can he get to the point on foot', args=['&point', ('aimed', 'goal'), '&delta'], ret='b', blocks={'point': 12, 'delta': 12}, readable=['point', 'delta'],
     host_args=[], refs={'self.CylinderComponent': 'cylinder', 'self.CollisionComponent': 'cylinder', 'self.Controller': 'bot'},
     stubs={0xF2E5B0: Stub('the event MoveUnreachable, empty in the scripts', 4, zero)}, note='the way is flat, as moveToward gives it: the ray to a goal high above him is then never reached')

# The helicopter.
def number_on_top(m, below=0):
    n = ((m.uc.reg_read(ux.UC_X86_REG_FPSW) >> 11) + below) & 7
    mantissa, power = m.uc.reg_read(getattr(ux, f'UC_X86_REG_FP{n}'))
    return math.ldexp(mantissa, (power & 0x7FFF) - 16383 - 63) * (-1 if power & 0x8000 else 1)


def move_there(m, this, args):
    m.uc.mem_write(this + 0xE8, struct.pack('<3I', *args))
    return 1


def turn_there(m, this, args):
    m.uc.mem_write(this + 0xF4, struct.pack('<3I', *args))


def flies(v, r):
    near = r.choice((60, 300, 3000))
    for k in range(3):
        for key in ('WantedPosition', 'AimAtPoint'):
            v[f'self.{key}+{4 * k}'] = bits(real(v[f'self.Location+{4 * k}']) + r.uniform(-near, near))


HELI_MATH = dict(code=[(0x1172060, 0x1172130), (0x4A0D70, 0x4A0F10), (0x4250E0, 0x42516C), (0x116E670, 0x116E6CE), (0x1311630, 0x131164C)], tables={SINES: SINE_TABLE}, globals={0x2079ED4: 1})
case('helicopter_flight', 0x1230990, 0x1231784, 'src/core/me_helicopter.cpp:MeHelicopterFlight', {'self': 'TdVehicle_Helicopter'},
     [F('dt', 'f', .001, .05, far=False), *axes('self.Location', -9000, 9000, far=False), *axes('self.WantedPosition', -9000, 9000, far=False), *axes('self.AimAtPoint', -9000, 9000, far=False), *axes('self.Velocity', -1500, 1500, far=False),
      *axes('self.Acceleration', -900, 900, far=False), F('self.bHovering', 'b'), F('self.MaxAcceleration', 'f', choices=[bits(1000.), bits(600.)]), F('self.Force', 'f', choices=[bits(500.), bits(1500.)]), F('self.MaxVelocity', 'f', choices=[bits(2000.), bits(800.)]),
      F('self.AimWithThisSide', 'y', 0, 4), F('self.Rotation+0', 'i', choices=[0, 900, 0xFFFFF000]), F('self.Rotation+4', 'i', -70000, 70000), F('self.Rotation+8', 'i', choices=[0, 1500, 0xFFFFF900]),
      *[F(f'self.RotationVelocity+{4 * k}', 'i', choices=[0, 0, 150, 4000, 0xFFFFF448, 0xFFFFFFFD]) for k in range(3)], F('self.HoveringNoiceDirection+0', 'i', 0, 65535), F('self.HoveringNoiceDirection+4', 'i', choices=[0]), F('self.HoveringNoiceDirection+8', 'i', 0, 65535)],
     [(f'self.{k}+{4 * a}', t) for k, t in (('Location', 'f'), ('Velocity', 'f'), ('Acceleration', 'f'), ('Rotation', 'i'), ('RotationVelocity', 'i'), ('HoveringNoiceDirection', 'i')) for a in range(3)],
     near={**{f'self.{k}+{4 * a}': .001 for k in ('Velocity', 'Acceleration', 'Location') for a in range(3)}, **{f'self.{k}+{4 * a}': 1 for k in ('RotationVelocity', 'Rotation') for a in range(3)}},
     title='ATdVehicle_Helicopter::vf_454, one step of its flight', args=['dt'], host_args=[], shape=flies, note='nothing is in its way', **{**HELI_MATH, 'stubs': {
         0x1311720: Stub('pow', 0, lambda m, this, args: math.pow(number_on_top(m, 1), number_on_top(m)), 'd', 2), 0x13118EA: Stub('asin', 0, lambda m, this, args: math.asin(number_on_top(m)), 'd', 1),
         0xEEDBF0: Stub('move', 3, move_there), 0xEEF970: Stub('turn', 3, turn_there)}})


def floor_below(m, this, args):
    """The ray to the floor. UWorld::SingleLineCheck gives 1 for a free way."""
    hit, source, end, start, flags, extent, light = args
    if source != m.objects['self'] or light:
        raise BenchFailure('the ray has another source')
    for n, at in enumerate((start, end, extent)):
        for k, v in enumerate(vector(m, at)):
            m.log[f'ray+{12 * n + 4 * k}'] = v
    given = m.log['values']
    m.log['flags'] = flags
    if given['hit']:
        m.uc.mem_write(hit + 8, struct.pack('<7I', *(given[f'floor+{4 * k}'] for k in range(3)), 0, 0, bits(1.), given['time']))
        if contact := contacts.reported(given['time'], vector(m, start), vector(m, end), flags):
            m.uc.mem_write(hit + 8, struct.pack('<3I', *contact[1]))
            m.uc.mem_write(hit + 0x20, struct.pack('<I', contact[0]))
    return int(not given['hit'])


def dust_name(m, this, args):
    if bytes(m.uc.mem_read(args[0], 50)).decode('utf-16-le') != 'FX_HeliHeight_DustAmount\0':
        raise BenchFailure('another name')
    m.uc.mem_write(this, struct.pack('<II', 77, 0))
    return this


def dust_amount(m, this, args):
    if this != m.objects['cloud'] or args[0] != 77:
        raise BenchFailure('another parameter')
    m.log['event.amount'], m.log['amount'] = m.log.get('event.amount', 0) + 1, args[2]


def dust_lod(m, this, args):
    m.log['lod'] = args[0]



FLIGHT = next(c for c in CASES if c.name == 'helicopter_flight')


def flies_low(v, r):
    flies(v, r)
    far = r.choice((300, 1000, 1500, 5000, 9000))
    for k in range(3):
        v[f'player.Location+{4 * k}'] = bits(real(v[f'floor+{4 * k}']) + r.uniform(-far, far))


case('helicopter_tick', 0x122FB80, 0x122FE09, 'src/core/me_helicopter.cpp:fly', {'self': 'TdVehicle_Helicopter', 'bot': 'TdAI_HeliController', 'player': 'TdPlayerPawn', 'emitter': 'Emitter', 'cloud': 'ParticleSystemComponent'},
     [F('dt', 'f', .001, .2, edges=[.05], far=False), *[f for f in FLIGHT.inputs if f.key != 'dt'], F('bot.Enemy', 'r:player', choices=[0, 1, 1, 1, 1, 1]), F('bot.Player', 'r:player', choices=[0, 1, 1, 1, 1, 1]), F('bot.MoveTimer', 'f', -1, 9, far=False),
      F('self.bIsHeliDustEffectActive', 'b', choices=[0, 1, 1, 1]), F('hit', 'b', choices=[0, 1, 1, 1]), F('time', 'f', 0, 1, far=False), *axes('floor', -9000, 9000, far=False), *axes('player.Location', -9000, 9000, far=False), F('cloud.bSuppressSpawning', 'b'),
      *axes('emitter.Location', -9000, 9000, far=False), F('self.Physics', 'y', choices=[0]), F('self.BreathTime', 'f', choices=[0]), F('self.Role', 'y', choices=[3]), *[F(f'{k}.bDeleteMe', 'b', choices=[0]) for k in ('self', 'bot', 'player', 'emitter')]],
     [*FLIGHT.outputs, ('bot.MoveTimer', 'f'), ('cloud.bSuppressSpawning', 'b'), *[(f'emitter.Location+{4 * k}', 'f') for k in range(3)], *[(f'ray+{4 * k}', 'f') for k in range(9)], ('flags', 'i'), ('event.amount', 'i'), ('amount', 'f'), ('lod', 'i')],
     near={**FLIGHT.near, **{f'ray+{4 * k}': .001 for k in range(6)}, **{f'emitter.Location+{4 * k}': .001 for k in range(3)}}, title='ATdVehicle_Helicopter::TickSpecial, with its flight (0x01230990) and the dust under the rotor', args=['dt'], host_args=[], shape=flies_low,
     refs={'self.Controller': 'bot', 'self.myController': 'bot', 'self.HeliDustEffectEmitter': 'emitter', 'emitter.ParticleSystemComponent': 'cloud'},
     code=[*HELI_MATH['code'], (0x1230990, 0x1231784), (0xB52D80, 0xB52DEB)], tables=HELI_MATH['tables'], globals={**HELI_MATH['globals'], 0x1FFBCA4: 0x3000},
     stubs={**FLIGHT.stubs, 0xC14910: Stub('the floor', 7, floor_below), 0x1117920: Stub('a name', 3, dust_name), 0xD58B00: Stub('SetFloatParameter', 3, dust_amount), 0xD58930: Stub('SetLODLevel', 1, dust_lod)},
     note='the picture of the particles is not compared')


def along_the_way(v, r):
    a, b, t = ([real(v[f'{o}.Location+{4 * k}']) for k in range(3)] for o in ('node', 'goal', 'self'))
    if r.random() < .7:
        s = r.uniform(-.2, 1.1)
        for k in range(3):
            v[f'self.Location+{4 * k}'] = bits(a[k] + (b[k] - a[k]) * s + r.uniform(-200, 200))


def skip_event(m, this, args):
    if args and args[0] != 0x1003:
        raise BenchFailure(f'event {args[0]:x}')
    m.log['event.SkipPathNode'] = m.log.get('event.SkipPathNode', 0) + 1


case('helicopter_way', 0x122F8A0, 0x122FB80, 'src/core/me_helicopter_route.cpp:aim_along', {'self': 'TdVehicle_Helicopter', 'bot': 'TdAI_HeliController', 'node': 'NavigationPoint', 'goal': 'NavigationPoint', 'cylinder': 'CylinderComponent'},
     [*[x for o in ('self', 'node', 'goal') for x in axes(o + '.Location', -9000, 9000, far=False)], *axes('self.Velocity', -1500, 1500, far=False), F('self.Anchor', 'r:node', choices=[1, 1, 1, 0]), F('bot.ScriptedMoveTarget', 'r:goal', choices=[0, 0, 0, 1])],
     [('ret', 'b'), ('event.SkipPathNode', 'i'), *[(f'self.WantedPosition+{4 * k}', 'f') for k in range(3)]], title='ATdVehicle_Helicopter::moveToward', args=[0, '&goal'], ret='b', host_args=[], shape=along_the_way,
     refs={'self.myController': 'bot', 'self.Controller': 'bot', 'bot.Pawn': 'self', 'self.CylinderComponent': 'cylinder'}, globals={0x1F75D40: bits(700.), 0x2055A34: 0x1003, 0x2055A38: 0},
     stubs={0x122F020: Stub('skip the node', 0, skip_event), 0x11090D0: Stub('find a script function', 3, lambda m, this, args: args[0]), 0xB8E5D0: Stub('run it', 3, skip_event)})


def heard(m, args, number, name):
    if args[0] != number:
        raise BenchFailure(f'event {args[0]:x}')
    m.log['event.' + name] = m.log.get('event.' + name, 0) + 1


# The wall of shields: the node of the player among the ends of the wide links.
def wall(v, r):
    on_the_map(v, r)
    for k in range(3):
        v[f'manager.LastSeenLocation+{4 * k}'] = v[f'at+{4 * k}']


case('shield_node', 0x1247ED0, 0x12480B3, 'src/core/me_navigation.cpp:me_update_shield_node', {**_a[4], 'team': 'AITeam', 'master': 'TdAI_Riot'},
     _a[5] + [*axes('manager.LastSeenLocation', -800, 800, far=False), F('master.FormationCollisionRadius', 'f', choices=[0, bits(30.), bits(40.), bits(60.)]), F('manager.PlayerNavigationPointForShieldWall', 'r:n0')],
     [('manager.PlayerNavigationPointForShieldWall', 'r:n0'), ('event.NotifyNewPlayerNavigationPointForShieldWall', 'i')],
     **{**_k, 'title': 'ATdAIManager::UpdatePlayerNavigationPointForShieldWall', 'this': 'manager', 'args': ['&team'], 'ret': None, 'host': 'shield_node', 'shape': wall, 'near': {}, 'refs': {**_k['refs'], 'team.ShieldFormationMaster': 'master'},
        'globals': {**_k['globals'], 0x2055994: 0x1004, 0x2055998: 0}, 'code': _k['code'] + [(0x1247ED0, 0x12480B3)],
        'stubs': {**_k['stubs'], 0x11090D0: Stub('find a script function', 3, lambda m, this, args: args[0]), 0xB8E5D0: Stub('run it', 3, lambda m, this, args: heard(m, args, 0x1004, 'NotifyNewPlayerNavigationPointForShieldWall'))},
        'note': 'four nodes and three links'})


# What the screen shows when she is hit. A write into the material is recorded: how many, which parameter, which value.
def set_scalar(m, this, args):
    if this != m.objects['material'] or args[1]:
        raise BenchFailure('another material or a numbered name')
    n = m.log.get('event.scalars', 0)
    m.log.update({'event.scalars': n + 1, f'scalar{n}.name': args[0], f'scalar{n}': args[2]})


ENVELOPES = {'plain': ('PPStrength', 'PP', ''), 'shock': ('PPInstantShock', 'PPI', ''), 'distortion': ('PPDistortion', 'PPD', ''), 'heavy': ('PPStrengthHeavy', 'PP', 'Heavy'), 'charged': ('PPStrengthCharged', 'PP', 'Charged')}


def envelope_fields(kind):
    _, a, z = ENVELOPES[kind]
    timers = [f'self.{a}{k}{z}' for k in ('FadeInTimer', 'PeakDurationTimer', 'FadeOutTimer')]
    return timers, ([] if kind == 'charged' else [f'self.{a}FadeInStart{z}']) + [f'self.{a}{k}{z}' for k in ('TargetStrength', 'CurrentStrength')]


def hud_case(name, pc, end, title, cls, kinds, host, extra=(), code=(), saturation=False, note=''):
    starts = host == 'hud_start'
    inputs, outputs, near = [F('strength', 'f', 0, 1.2), F('second', 'f', -1, 1)] if starts else [F('dt', 'f', 0, .07)], [('self.bIsActive', 'b')], {}
    for n, kind in enumerate(kinds):
        block, (timers, strengths) = ENVELOPES[kind][0], envelope_fields(kind)
        inputs += [F(f'self.{block}+0', 'i', choices=[0x1101 + n]), F(f'self.{block}+4', 'i', choices=[0]), *[F(f'self.{block}+{k}', 'f', 0, 2, edges=[0, .5]) for k in (8, 12, 16)]]
        inputs += [] if starts else [F(k, 'f', 0, 2, edges=[0, .01]) for k in timers]
        inputs += [F(k, 'f', 0, 1, edges=[0, 1]) for k in strengths if not starts or 'Current' in k]
        outputs += [(k, 'f') for k in timers + strengths]
    if not starts:
        inputs += [F('effect.bShowInGame', 'b')]
        outputs += [('effect.bShowInGame', 'b')]
    inputs += [F('self.bIsActive', 'b')]
    calls = 0 if starts and not any('DirectionName' in f.key for f in extra) else len(kinds)
    outputs += [('event.scalars', 'i')] + [x for n in range(calls) for x in ((f'scalar{n}.name', 'i'), (f'scalar{n}', 'f'))]

    def shape(v, r):
        """A timer is seldom longer than the time it counts, and often only one of the three runs."""
        for kind in kinds:
            running = r.choice((0, 0, 1, 1, 2, 2, 3, None))
            for k, timer in enumerate(envelope_fields(kind)[0]):
                length = real(v[f'self.{ENVELOPES[kind][0]}+{8 + 4 * k}'])
                if running is not None and timer in v and r.random() < .9:
                    v[timer] = bits(length * r.random() if k == running else 0. if k < running else length)

    case(name, pc, end, 'src/core/me_hud_effects.cpp', {'self': cls, 'effect': 'MaterialEffect', 'material': 'MaterialInstanceConstant'}, inputs + list(extra), outputs, title=title, host=host, host_args=[],
         args=['strength', 'second'] if starts else ['dt'], refs={'self.Effect': 'effect', 'self.MaterialInstance': 'material'}, shape=None if starts else shape,
         code=[*code] + ([] if starts else [(0xD0FD90, 0xD0FE26)]), stubs={0xE58650: Stub('write into the material', 3, set_scalar)}, note=note)


DIRECTION = [F('self.DirectionName+0', 'i', choices=[0x1109]), F('self.DirectionName+4', 'i', choices=[0])]
WAITS = 'the Vita does not draw these effects yet, the values only'
PLAIN_STEP = [(0x1262AB0, 0x1262C93)]
for _n, _a, _z, _c, _k, _x, _code in (
        ('start', 0x1262A60, 0x1262AAA, 'TdHudEffect', ['plain'], [], []),
        ('start_taser', 0x1262F80, 0x1263016, 'TdHudEffect_Taser', ['plain', 'shock'], [], []),
        ('start_fall', 0x1263220, 0x12632E0, 'TdHudEffect_FallDamage', ['plain', 'distortion'], DIRECTION, []),
        ('start_blow', 0x12634B0, 0x1263524, 'TdHudEffect_Melee', ['plain'], DIRECTION, []),
        ('start_grenade', 0x1263530, 0x12635E7, 'TdHudEffect_Flashbang', ['plain', 'heavy'], [F('self.Type', 'y', choices=[0, 0, 1, 1, 2])], [])):
    hud_case('hud_' + _n, _a, _z, f'U{_c}::Activate', _c, _k, 'hud_start', _x, _code, note=WAITS)
for _n, _a, _z, _c, _k, _code in (
        ('step', 0x1262AB0, 0x1262C93, 'TdHudEffect', ['plain'], []),
        ('step_taser', 0x1263020, 0x1263219, 'TdHudEffect_Taser', ['plain', 'shock'], PLAIN_STEP),
        ('step_fall', 0x12632E0, 0x12634B0, 'TdHudEffect_FallDamage', ['plain', 'distortion'], PLAIN_STEP),
        ('step_grenade', 0x12648B0, 0x1264938, 'TdHudEffect_Flashbang', ['plain', 'heavy'], [*PLAIN_STEP, (0x12635F0, 0x126375C)]),
        ('step_charge', 0x1262DB0, 0x1262F7E, 'TdHudEffect_ReactionTime', ['charged'], [])):
    hud_case('hud_' + _n, _a, _z, f'U{_c}::Tick', _c, _k, 'hud_step', [], _code, note=WAITS)
hud_case('hud_step_saturation', 0x1263760, 0x1263898, 'UTdHudEffect_Saturation::Tick', 'TdHudEffect_Saturation', ['plain'], 'hud_saturation', note=WAITS)

import cases_ledges
import guard_moves  # the moves of the policemen
import bot_pawn  # the policemen themselves
import cases_light  # noqa: E402  the haze, the blur of speed, one tick of the HUD effects
import cover_cases
cover_cases.cases(case, {SINES: SINE_TABLE})
import cases_decal  # noqa: E402  the marks of bullets
import cases_head  # noqa: E402  the head and the eyelids of the policemen
import cases_sounds  # noqa: E402  the limit of one sound
CASES += cases_sounds.CASES
import cases_td  # noqa: E402  the Td* natives of the pawns, controllers, volumes and nodes
CASES += cases_td.CASES
import cases_walls  # noqa: E402  the flight of a move against walls
CASES += cases_walls.CASES
import cases_pursuit  # noqa: E402  the moves of the pursuit cop
CASES += cases_pursuit.CASES
import cases_level  # noqa: E402  what a level or a thing in it asks for
CASES += cases_level.CASES
import cases_scene  # noqa: E402  Faith's own body in a scene
CASES += cases_scene.CASES
import cases_player  # noqa: E402  her controller around a scene and a load
CASES += cases_player.CASES
import cases_pawn  # noqa: E402  the functions of the pawn
CASES += cases_pawn.CASES
import cases_walk  # noqa: E402  how the pawns move
CASES += cases_walk.CASES
import cases_masks  # noqa: E402  masks of bones, rotations in a clip
CASES += cases_masks.CASES
import cases_movers  # noqa: E402  movers that push a pawn
CASES += cases_movers.CASES
import cases_touches  # noqa: E402  the pairs of actors that touch
CASES += cases_touches.CASES
import cases_anim  # noqa: E402  the nodes of the animation trees
CASES += list(cases_anim.CASES)
import cases_nodes  # noqa: E402  nodes, bone controls, sequence actions, sounds and HUD effects
CASES += cases_nodes.CASES
import cases_kismet
CASES += cases_kismet.CASES
import cases_particles  # noqa: E402  particles that meet the world
CASES += cases_particles.CASES
import cases_crowd  # noqa: E402  the pedestrians
CASES += cases_crowd.CASES
import cases_writer  # noqa: E402  the weapon, the flinch, the scripted sounds, how far a guard fights
CASES += cases_writer.CASES
import controller_cases  # the controller of the policemen, the legs of a route, the groups of cover
controller_cases.cases(case, {SINES: SINE_TABLE}, CASES)
import cases_matinee  # the inputs of a Matinee
CASES += cases_matinee.CASES
import cases_script  # the words of the scripts
CASES += cases_script.CASES
import cases_joined  # two repairs at once
CASES += cases_joined.CASES

# A hit: which effect it starts, the blur, her wound, and the tick of the manager that moves them all.
HITS = {'bullet': ('TdHudEffect_Bullet', 'BulletHitEffect', []), 'taser': ('TdHudEffect_Taser', 'TaserHitEffect', ['plain', 'shock']), 'shock': ('TdHudEffect_ElectricShock', 'ElectricShockHitEffect', ['plain', 'shock']),
        'blast': ('TdHudEffect_ExplosionDamage', 'ExplosionDamageEffect', []), 'fall': ('TdHudEffect_FallDamage', 'FallDamageEffect', ['plain', 'distortion']), 'blow': ('TdHudEffect_Melee', 'MeleeHitEffect', ['plain']),
        'flash': ('TdHudEffect_Flashbang', 'FlashbangEffect', ['plain', 'heavy'])}
SHOWN = {k: v for k, v in HITS.items() if v[2]}
WOUND = [f'self.PPHSS{k}' for k in ('FadeInTimer', 'PeakDurationTimer', 'FadeOutTimer', 'FadeInStart', 'TargetStrength', 'CurrentStrength')]
BLUR = [f'self.HitEffect{k}' for k in ('BlurFadeInTimer', 'BlurTimer', 'BlurFadeOutTimer', 'BlurFadeInDuration', 'BlurFadeOutDuration', 'BlurFadeInStart', 'FocusDistance', 'FocusDistanceStart', 'MaxFarBlurAmount')]
HIT_FLAGS = [F(f'self.bEnable{k}', 'b', choices=[1, 1, 1, 0]) for k in ('HitEffect', 'HitEffectPP', 'HitEffectBlur', 'FallDamageEffect', 'HealthEffect')]
HEALTH_NAME = 0x1FFF


def of(label, keys):
    return [k.replace('self.', label + '.') for k in keys]


def durations(key, first):
    return [F(f'{key}+{k}', 'f', 0, 2, edges=[0, .5]) for k in range(first, first + 12, 4)]


def one_runs(v, r, timers, lengths):
    running = r.choice((0, 0, 1, 1, 2, 2, 3, None))
    for k, (timer, length) in enumerate(zip(timers, lengths)):
        if running is not None and r.random() < .9 and not (k == running and not real(v[length])):
            v[timer] = bits(real(v[length]) * r.random() if k == running else 0. if k < running else real(v[length]))


def view_jerks(m, this, args):
    if this != m.objects['pawn']:
        raise BenchFailure('another pawn')
    m.log.update({'event.view': m.log.get('event.view', 0) + 1, 'view.side': args[0], 'view.taser': args[1]})


SIDE_MATH = dict(code=[(0x4A0D70, 0x4A0F10), (0x4250E0, 0x42516C), (0x1172280, 0x11722BD), (0x11714A0, 0x117172D), (0x1171730, 0x11717F7)], tables={SINES: SINE_TABLE},
                 stubs={0x1311908: Stub('acos', 0, arc, 'd', 1), 0x13118EA: Stub('asin', 0, lambda m, this, args: math.asin(max(-1., min(1., number_on_top(m)))), 'd', 1)})
FROM = [*axes('dir', -1, 1), *[F(f'pawn.Rotation+{4 * k}', 'i', -70000, 70000) for k in range(3)]]
case('hit_side', 0x1262930, 0x1262A5F, 'src/core/me_hud_effects.cpp:me_hit_side', {'self': 'TdHudEffectManager', 'pawn': 'TdPlayerPawn'}, FROM, [('ret', 'f')], title='UTdHudEffectManager::GetRelativeHitPos', args=[f'dir+{4 * k}' for k in range(3)], ret='f',
     refs={'self.ThePlayerPawn': 'pawn'}, near={'ret': 1e-5}, note='the arc of a cosine near 1: at most 0.004 degrees', **SIDE_MATH)
case('display_hit', 0x1264410, 0x126488B, 'src/core/me_hud_effects.cpp:me_start_hit', {'self': 'TdHudEffectManager', 'pawn': 'TdPlayerPawn', 'lens': 'DOFAndBloomEffect', 'material': 'MaterialInstanceConstant', 'cloud': 'ParticleSystem', **{k: v[0] for k, v in HITS.items()}},
     [*FROM, F('damage', 'i', 0, 130, edges=[100, 99]), F('kind', 'y', 0, 8), *HIT_FLAGS, F('self.SpazzElapse', 'f', choices=[0, 0, 0, bits(.1), bits(-.01)]), F('self.SpazzThrottle', 'f', 0, .4), F('pawn.TaserDamageLevel', 'f', 0, 150), F('pawn.StunDamageLevel', 'f', 0, 150),
      F('lens.MaxFarBlurAmount', 'f', 0, 1), F('lens.FocusDistance', 'f', 0, 2000), *durations('self.PPHealthSaturationSettings', 8), *[F(k, 'f', 0, 1) for k in WOUND + BLUR],
      *[F(f'{k}.Blur+{n}', 'f', 0, 1 if n == 16 else 3) for k in HITS for n in range(0, 20, 4)], *[F(f'flash.BlurHeavy+{n}', 'f', 0, 1 if n == 16 else 3) for n in range(0, 20, 4)],
      *[F(f'{k}.bEnablePPEffect', 'b', choices=[1, 1, 0]) for k in SHOWN], *[F(f'{k}.bIsActive', 'b') for k in SHOWN], F('flash.Type', 'y', 0, 2),
      *[x for k, v in SHOWN.items() for e in v[2] for x in (*durations(f'{k}.{ENVELOPES[e][0]}', 8), *[F(y, 'f', 0, 1) for y in of(k, sum(envelope_fields(e), []))])],
      F('fall.DirectionName+0', 'i', choices=[0x1109]), F('fall.DirectionName+4', 'i', choices=[0]), F('blow.DirectionName+0', 'i', choices=[0x110A]), F('blow.DirectionName+4', 'i', choices=[0]), *axes('bullet.ParticleOrigin', -50, 50), *axes('taser.ParticleOrigin', -50, 50)],
     [('self.SpazzElapse', 'f'), *[(k, 'f') for k in WOUND + BLUR], *[(f'{k}.bIsActive', 'b') for k in SHOWN], ('flash.Type', 'y'), *dict.fromkeys((y, 'f') for k, v in SHOWN.items() for e in v[2] for y in of(k, sum(envelope_fields(e), []))),
      ('event.scalars', 'i'), ('scalar0.name', 'i'), ('scalar0', 'f'), ('event.view', 'i'), ('view.side', 'f'), ('view.taser', 'i'), ('event.particles', 'i'), ('event.black', 'i')],
     title='UTdHudEffectManager::DisplayHit', args=[*[f'dir+{4 * k}' for k in range(3)], 'damage', 'kind'], host_args=[], refs={'self.ThePlayerPawn': 'pawn', 'self.DOFAndBloomPP': 'lens', **{f'self.{v[1]}': k for k, v in HITS.items()},
           'fall.MaterialInstance': 'material', 'blow.MaterialInstance': 'material', 'bullet.Particles': 'cloud', 'taser.Particles': 'cloud'}, tables=SIDE_MATH['tables'], near={'view.side': 1e-5, 'scalar0': 1e-5},
     code=[*SIDE_MATH['code'], (0x1262930, 0x1262A5F), (0x12624E0, 0x126254A), (0x1261330, 0x12613B0), (0x1262F80, 0x1263016), (0x1263220, 0x12632E0), (0x12634B0, 0x1263524), (0x1263530, 0x12635E7), (0x1262A60, 0x1262AAA)],
     stubs={**SIDE_MATH['stubs'], 0xE58650: Stub('write into the material', 3, set_scalar), 0x12B0D60: Stub('her view jerks', 2, view_jerks), 0x1262550: logged('particles', args=5), 0x12615E0: logged('black', args=6)},
     note='each kind of hit. The cloud of particles before her eye is asked for, not made')


def wound_and_effects(v, r):
    one_runs(v, r, WOUND[:3], [f'self.PPHealthSaturationSettings+{k}' for k in (8, 12, 16)])
    v['self.HitEffectBlurTimer'], hold = bits(r.random()), v['self.HitEffectBlurTimer']
    one_runs(v, r, BLUR[:3], [BLUR[3], BLUR[1], BLUR[4]])
    for label, (_, _, kinds) in SHOWN.items():
        for kind in kinds:
            one_runs(v, r, of(label, envelope_fields(kind)[0]), [f'{label}.{ENVELOPES[kind][0]}+{k}' for k in (8, 12, 16)])
    one_runs(v, r, ['pale.PPFadeInTimer', 'pale.PPPeakDurationTimer', 'pale.PPFadeOutTimer'], [f'pale.PPStrength+{k}' for k in (8, 12, 16)])


def name_of_text(m, this, args):
    m.uc.mem_write(this, struct.pack('<2I', HEALTH_NAME, 0))
    return this


MOVED = {**{k: (v[0], v[2]) for k, v in SHOWN.items()}, 'pale': ('TdHudEffect_Saturation', ['plain'])}
case('hud_manager', 0x1265490, 0x1265577, 'src/core/me_hud_effects.cpp:me_step_hud_effects', {'self': 'TdHudEffectManager', 'hud': 'TdHUD', 'pawn': 'TdPlayerPawn', 'lens': 'DOFAndBloomEffect', 'rest': 'DOFAndBloomEffect', 'material': 'MaterialInstanceConstant',
     'wound': 'MaterialEffect', **{k: v[0] for k, v in MOVED.items()}, **{k + '_pp': 'MaterialEffect' for k in MOVED}},
     [F('dt', 'f', 0, .07), F('real', 'f', 0, .07), *HIT_FLAGS, F('self.bEnableSaturationEffect', 'b', choices=[1, 1, 0]), F('self.bEnableDeathEffect', 'b', choices=[0]), F('self.bEnableHitEffectParticles', 'b', choices=[0]), F('self.bEnableReactionTimeEffect', 'b', choices=[0]),
      F('self.ThePlayerPawn', 'r:pawn', choices=[1, 1, 1, 0]), F('pawn.Health', 'i', 0, 130, edges=[99, 100]), F('self.SpazzElapse', 'f', 0, .2, edges=[0]), F('lens.MaxFarBlurAmount', 'f', 0, 1), F('lens.FocusDistance', 'f', 0, 2000), F('rest.FocusDistance', 'f', 0, 2000),
      F('self.PPHealthSaturationSettings+0', 'i', choices=[0x1201]), F('self.PPHealthSaturationSettings+4', 'i', choices=[0]), *durations('self.PPHealthSaturationSettings', 8), *[F(k, 'f', 0, 1, edges=[0]) for k in WOUND + BLUR], F('wound.bShowInGame', 'b'),
      *[F(f'{k}.{b}', 'b', choices=[1, 1, 0]) for k in MOVED for b in ('bEnablePPEffect', 'bIsActive')], *[F(f'{k}_pp.bShowInGame', 'b') for k in MOVED],
      *[x for i, (k, v) in enumerate(MOVED.items()) for n, e in enumerate(v[1]) for x in (F(f'{k}.{ENVELOPES[e][0]}+0', 'i', choices=[0x1101 + 16 * i + n]), F(f'{k}.{ENVELOPES[e][0]}+4', 'i', choices=[0]), *durations(f'{k}.{ENVELOPES[e][0]}', 8),
        *[F(y, 'f', 0, 1) for y in of(k, sum(envelope_fields(e), []))])]],
     [('self.SpazzElapse', 'f'), *[(k, 'f') for k in WOUND + BLUR], ('lens.MaxFarBlurAmount', 'f'), ('lens.FocusDistance', 'f'), ('wound.bShowInGame', 'b'), *[(f'{k}.bIsActive', 'b') for k in MOVED], *[(f'{k}_pp.bShowInGame', 'b') for k in MOVED],
      *dict.fromkeys((y, 'f') for k, v in MOVED.items() for e in v[1] for y in of(k, sum(envelope_fields(e), []))), ('event.scalars', 'i'), *[x for n in range(12) for x in ((f'scalar{n}.name', 'i'), (f'scalar{n}', 'f'))]],
     title='UTdHudEffectManager::Tick', args=['dt', 'real'], host_args=[], arrays={'self.HudImpactEffects': len(SHOWN)}, shape=wound_and_effects,
     refs={'hud.EffectManager': 'self', 'self.DOFAndBloomPP': 'lens', 'self.HealthEffect': 'wound', 'self.HealthEffectMaterialInstance': 'material', 'self.SaturationEffect': 'pale', **{f'self.HudImpactEffects[{n}]': k for n, k in enumerate(SHOWN)},
           **{f'{k}.Effect': k + '_pp' for k in MOVED}, **{f'{k}.MaterialInstance': 'material' for k in MOVED}},
     code=[(0x1262030, 0x1262076), (0x1261E00, 0x126202C), (0x1261BE0, 0x1261DF7), (0xD0FD90, 0xD0FE26), *PLAIN_STEP, (0x1263020, 0x1263219), (0x12632E0, 0x12634B0), (0x12648B0, 0x1264938), (0x12635F0, 0x126375C), (0x1263760, 0x1263898)],
     stubs={0xE58650: Stub('write into the material', 3, set_scalar), 0x1117920: Stub('a name from a text', 3, name_of_text), 0xADA210: Stub('the class of the lens', 0, lambda m, this, args: m.objects['rest']),
            0x10FC960: Stub('its default object', 1, lambda m, this, args: this)}, note='with the blur 0x01261e00, the wound 0x01261be0 and the list 0x01262030. The death, the particles and the reaction time are not part of it')


# The arms of Faith in first person, and what decides which one follows her view.
MOVES = {'walk': 'TdMove:TdMove_Walking', 'jump': 'TdMove_Jump', 'ledge': 'TdMove_Grab', 'ladder': 'TdMove_Climb'}
MOVE_AT = {**{n: k for n, k in enumerate(MOVES)}, 17: 'walk', 47: 'walk', 63: 'walk'}
AIMS = [F('pawn.MovementState', 'y', choices=[0, 0, 1, 2, 2, 3, 3, 17, 47, 63]), F('pawn.WeaponAnimState', 'y', 0, 5), F('pawn.CurrentWalkingState', 'y', 0, 5), F('pawn.AgainstWallState', 'y', 0, 3),
        F('pawn.MyWeapon', 'r:weapon', choices=[1, 1, 0]), F('weapon.WeaponType', 'y', 0, 2), F('walk.AimMode', 'y', choices=[4, 4, 4, 0, 1, 2, 3]), F('jump.AimMode', 'y', choices=[4, 3]),
        F('ledge.AimMode', 'y', choices=[3, 4]), F('ladder.AimMode', 'y', choices=[3, 4]), F('ledge.GrabType', 'y', choices=[0, 1, 1, 2]), F('ledge.bSlopedLedge', 'b'),
        F('ledge.StartTurningAngle', 'f', choices=[bits(8192.), bits(6000.5)]), F('ladder.StartTurningAngle', 'i', choices=[8192, 5000]), *[F(f'{o}.Rotation+{k}', 'i', -70000, 70000) for o in ('view', 'pawn') for k in (4, 0, 8)]]
ARMS = dict(objects={'pawn': 'TdPlayerPawn', 'view': 'TdPlayerController', 'weapon': 'TdWeapon', **MOVES}, arrays={'pawn.Moves': 64},
            refs={'pawn.Controller': 'view', **{f'pawn.Moves[{n}]': k for n, k in MOVE_AT.items()}, **{f'{k}.PawnOwner': 'pawn' for k in MOVES}})
ARM_CODE = [(0xBA4980, 0xBA4983), (0xF2DFE0, 0xF2E006), (0x11F2D70, 0x11F2D76), (0x11F3640, 0x11F3645), (0x11F2DD0, 0x11F2E82), (0x11F2E90, 0x11F2EA9), (0x11F30E0, 0x11F316D), (0xEEDC30, 0xEEDC93)]
case('aim_of_view', 0x12BA920, 0x12BAA50, 'src/core/animtree.cpp:td_view_mode', ARMS['objects'], [F('looks', 'b'), *AIMS], [('ret', 'y')], host='aim_mode', title='ATdPawn::GetAimMode, which arms aim', args=['looks'], ret='y', this='pawn', host_args=[],
     arrays=ARMS['arrays'], refs=ARMS['refs'], code=ARM_CODE, note='with the answers of the moves: 0x011f2d70, 0x011f3640 (a jump), 0x011f2dd0 (a ledge), 0x011f30e0 (a ladder)')
case('arm_strength', 0x1222D50, 0x1222E1B, 'src/core/animtree.cpp:tick_arms', {'self': 'TdSkelControlAim1p', 'mesh': 'TdSkeletalMeshComponent', **ARMS['objects']},
     [F('dt', 'f', 0, .07), *AIMS, F('self.AimingType', 'y', choices=[2, 3]), F('self.bSetStrengthFromAnimNode', 'b', choices=[0]), F('self.ControlStrength', 'f', 0, 1, edges=[0, 1]), F('self.StrengthTarget', 'f', choices=[0, bits(1.)]),
      F('self.BlendTimeToGo', 'f', 0, .5, edges=[0, .1], far=False)], [(f'self.{k}', 'f') for k in ('ControlStrength', 'StrengthTarget', 'BlendTimeToGo')], ignored={'self.SkelComponent': 'the component that he hands in'}, title='UTdSkelControlAim1p::TickSkelControl', args=['dt', '&mesh'],
     host_args=[], arrays=ARMS['arrays'], refs={**ARMS['refs'], 'mesh.Owner': 'pawn'}, code=[(0x12BA920, 0x12BAA50), (0xD10650, 0xD106B5), (0xD132A0, 0xD134B1), *ARM_CODE], stubs={0x11C3390: path_cast('TdPawn', 'pawn')}, globals={0x1F78AA0: 0})
case('arm_way', 0x12220C0, 0x12221F4, 'src/core/animtree.cpp:arm_aim', {'self': 'TdSkelControlAim1p', 'pawn': 'TdPlayerPawn', 'view': 'TdPlayerController', 'neck': 'TdSwanNeck'},
     [*[F(f'{o}.Rotation+{4 * k}', 'i', -70000, 70000) for o in ('view', 'pawn') for k in range(3)], *[F(f'pawn.PlayerCameraRotation+{4 * k}', 'i', -70000, 70000) for k in range(3)], *axes('neck.Translation', -60, 60, far=False),
      F('self.AimingType', 'y', choices=[2, 3])], [('self.BoneRotation+0', 'i'), ('self.BoneRotation+8', 'i'), *[(f'self.BoneTranslation+{4 * k}', 'f') for k in range(3)]], title='UTdSkelControlAim1p::UpdateTransformation', args=['&pawn'], host_args=[],
     refs={'pawn.Controller': 'view', 'pawn.SwanNeck1p': 'neck'}, code=[(0xEEDC30, 0xEEDC93), (0x11B3A00, 0x11B3A57), (0x4A0D70, 0x4A0F10)], tables={SINES: our_sines},
     ignored={'self.BoneRotationSpace': 'always the space of the component, as ours', 'self.BoneTranslationSpace': 'always the space of the world, as ours'})
import cases_sight  # what a script sees around a place
CASES += cases_sight.CASES


# Which actors touch. The box of the first comes from its cylinder, as in the game.
def reach(v, r):
    for k in range(3):
        at = real(v[f'self.Location+{4 * k}'])
        v[f'other.Location+{4 * k}'] = bits(at + r.uniform(-1, 1) * (420, 420, 200)[k])
        v[f'cyl.Bounds+{4 * k}'] = v[f'cyl.LocalToWorld+{48 + 4 * k}'] = v[f'self.Location+{4 * k}']
        v[f'cyl.Bounds+{12 + 4 * k}'] = v['cyl.CollisionHeight' if k == 2 else 'cyl.CollisionRadius']
        v[f'ring.Bounds+{4 * k}'] = v[f'ring.LocalToWorld+{48 + 4 * k}'] = v[f'other.Location+{4 * k}']


def component_cast(name, *labels):
    def answer(m, this, args):
        at, = struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4, 4))
        return at if at in [m.objects[x] for x in labels] else 0
    return Stub(f'is a {name}', 0, answer)


for name, primary, note in (('touch_pickup', 'mesh', 'the other is a weapon on the ground: its primary component is a mesh without a shape'),
                            ('touch_cylinder', 'ring', 'the other moves with its cylinder')):
    case(name, 0xB93A80, 0xB93F01, 'src/core/actor_collision.cpp:2745',
         {'self': 'TdPlayerPawn', 'other': 'TdPickup', 'cyl': 'CylinderComponent', 'ring': 'CylinderComponent', 'mesh': 'SkeletalMeshComponent'},
         [*axes('self.Location', -4000, 4000), *axes('other.Location', -4000, 4000), F('cyl.CollisionRadius', 'f', 20, 60, far=False),
          F('cyl.CollisionHeight', 'f', 30, 100, far=False), F('ring.CollisionRadius', 'f', 20, 300, far=False),
          F('ring.CollisionHeight', 'f', 20, 100, far=False), F('ring.CollideActors', 'b', choices=[1, 1, 1, 0]),
          F('ring.BlockNonZeroExtent', 'b', choices=[1, 1, 1, 0]), F('mesh.CollideActors', 'b'), F('mesh.BlockNonZeroExtent', 'b'),
          F('self.bCollideActors', 'b', choices=[1]), F('other.bCollideActors', 'b', choices=[1, 1, 1, 0]),
          F('self.Physics', 'y', choices=[1, 2]), F('other.Physics', 'y', choices=[2, 0]), F('self.bStatic', 'b', choices=[0]), F('self.bCollideComplex', 'b', choices=[0]),
          F('self.Base', 'r:other', choices=[0, 0, 0, 1]), F('other.Base', 'r:self', choices=[0, 0, 0, 1]),
          F('other.Components[0]', 'r:ring', choices=[1]), F('other.Components[1]', 'r:mesh', choices=[1])] +
         [F(f'{c}.Bounds+{4 * k}', 'f', -4500, 4500) for c in ('cyl',) for k in range(6)] + [F(f'ring.Bounds+{4 * k}', 'f', -4500, 4500) for k in range(3)] +
         [F(f'{c}.LocalToWorld+{48 + 4 * k}', 'f', -4500, 4500) for c in ('cyl', 'ring') for k in range(3)],
         [('ret', 'b')], title='AActor::IsOverlapping', args=['&other', 0, 0], host_args=[], ret='b', shape=reach, host='touch', note=note,
         refs={'self.CollisionComponent': 'cyl', 'other.CollisionComponent': primary, 'cyl.Owner': 'self', 'ring.Owner': 'other', 'mesh.Owner': 'other'},
         arrays={'other.Components': 2}, globals={0x1FFBCA4: 0x3000, 0x1FFBF34: 0, 0x1FFBF38: 0, 0x1FFBF3C: 0},
         code=[(0xB5F760, 0xB5F763), (0xB5F7D0, 0xB5F7D3), (0xB52710, 0xB52730), (0xB900B0, 0xB900CD), (0xB8F170, 0xB8F18B),
               (0x4B6B70, 0x4B6C10), (0x695AC0, 0x695B70), (0x843280, 0x8432C5), (0xD33260, 0xD3362C)],
         stubs={0xB822C0: Stub('the WorldInfo', 0, lambda m, this, args: 0), 0xB92990: component_cast('CylinderComponent', 'cyl', 'ring'),
                0x7DC7B0: component_cast('PrimitiveComponent', 'cyl', 'ring', 'mesh'),
                0xD502F0: Stub('point against the mesh', 4, lambda m, this, args: 1)})


# Script turns the collision of a component on or off. The case plays the two arguments of the call.
def next_flag(m, this, args):
    n = m.log['asked'] = m.log.get('asked', 0) + 1
    m.uc.mem_write(args[1], struct.pack('<I', m.log['values']['collide' if n == 1 else 'block']))
    return 0


case('component_collision', 0xD32520, 0xD325FB, 'src/core/natives_engine.cpp:933', {'self': 'CylinderComponent', 'owner': 'TdPickup'},
     [F('collide', 'b'), F('block', 'b'), F('self.CollideActors', 'b'), F('self.BlockActors', 'b'), F('owner.bCollideActors', 'b'),
      F('owner.bBlockActors', 'b')],
     [('self.CollideActors', 'b'), ('self.BlockActors', 'b'), ('owner.bCollideActors', 'b'), ('owner.bBlockActors', 'b')],
     title='UPrimitiveComponent::SetActorCollision', args=['&frame', 0], host_args=['collide', 'block'], host='native:SetActorCollision',
     blocks={'frame': 32, 'code': 8}, readable=['code'], ignored={'frame+12': 'the place in the script'}, refs={'self.Owner': 'owner', 'frame+8': 'self', 'frame+12': 'code'},
     words={'code+0': 0x00162727}, globals={0x20504E0 + 4 * 0x27: 0xD32600},
     stubs={0xD32600: Stub('the next argument', 2, next_flag), 0xC169A0: Stub('attach again later', 0, lambda m, this, args: 0)})
import cases_bodies  # noqa: E402  what two bodies that touch tell
CASES += cases_bodies.CASES
import cases_contact  # noqa: E402  which actor stops which
CASES += cases_contact.CASES
