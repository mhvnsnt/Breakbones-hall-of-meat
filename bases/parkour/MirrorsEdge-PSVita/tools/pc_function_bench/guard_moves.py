"""The moves of the policemen: turning in a run, the blow, the fall, the stop. Read at the end of cases.py."""
import numpy as np
from cases import *
from cases import axes, logged, BenchFailure, NAME, SINES, SINE_TABLE, case, path_cast, vector, zero

SET_MOVE = {0x20555D0: 0x1010, 0x20555D4: 0}
NAME[0x1010] = 'SetMove'


def script_call(m, this, args):
    """A script function, run: counted, with the first byte of what it is given."""
    name = NAME[args[0]]
    m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
    if args[1]:
        m.log['given.' + name] = m.uc.mem_read(args[1], 1)[0]


def can_do_move(m, this, args):
    m.log['event.CanDoMove'] = m.log.get('event.CanDoMove', 0) + 1
    m.log['given.CanDoMove'] = args[0] & 0xFF
    return m.log['values']['answer.CanDoMove']


def set_rotation(m, this, args):
    m.uc.mem_write(m.objects['pawn'] + m.layout.fields('TdBotPawn')['Rotation'][0], struct.pack('<3I', *args))
    return 1


SCRIPT = {0x11090D0: Stub('find a script function', 3, lambda m, this, args: args[0] if args[0] in NAME else m.stop(f'unknown name {args[0]:x}')),
          0xB8E5D0: Stub('run a script function', 3, script_call), 0x114AB80: Stub('run a script function', 3, script_call)}
IS_POLICEMAN = {0x11F3660: path_cast('policeman', 'pawn')}


def run_back(v, r):
    """A goal somewhere round him, often the end of the order, at a distance and an angle near the limits."""
    if r.random() < .1:
        return
    yaw = (v['pawn.Rotation+4'] ^ 0x80000000) - 0x80000000
    turn = r.choice((90, 125, 180, -90, -125, r.uniform(-180, 180))) + r.choice((0, 0, r.uniform(-1, 1)))
    a, d = (yaw * 360 / 65536 + turn) * math.pi / 180, r.choice((99., 100., 101., 400., r.uniform(5, 2000)))
    end = 'goal.Location' if v['bot.MoveGoal'] else 'bot.MovePoint'
    same = r.random() < .6
    for k, x in enumerate((math.cos(a) * d, math.sin(a) * d, r.choice((0., r.uniform(-80, 80))))):
        v[f'point+{4 * k}'] = bits(real(v[f'pawn.Location+{4 * k}']) + x)
        if same:
            v[f'{end}+{4 * k}'] = v[f'point+{4 * k}']
    if r.random() < .8:
        v.update({'pawn.CurrentWalkingState': 4, 'pawn.bIsWalking': 0, 'pawn.MovementState': 1, 'answer.CanDoMove': 1})


RUNNER = [*axes('point', -5000, 5000), F('away', 'f', 0, 2000, edges=[100]), *axes('pawn.Location', -5000, 5000), *[F(f'pawn.Rotation+{4 * k}', 'i', -70000, 70000) for k in range(3)],
          F('pawn.CurrentWalkingState', 'y', 0, 5), F('pawn.bIsWalking', 'b'), F('pawn.bRunPastNode', 'b'), F('pawn.MovementState', 'y', 0, 3),
          F('bot.MoveGoal', 'r:goal'), *axes('goal.Location', -5000, 5000), *axes('bot.MovePoint', -5000, 5000), F('bot.bFirstMoveTowards', 'b'), F('answer.CanDoMove', 'i', choices=[0, 1])]
RUN = {'pawn': 'TdBotPawn', 'bot': 'TdAIController', 'goal': 'PathNode'}
case('turn_running', 0x1234440, 0x1234654, 'src/core/me_path.cpp turn_running', RUN, RUNNER,
     [('ret', 'b'), ('pawn.bRunPastNode', 'b'), *[(f'{a}.{n}', t) for n in ('CanDoMove', 'SetMove') for a, t in (('event', 'i'), ('given', 'i'))]],
     title='ATdBotPawn::UpdateTurnRunning (our name), the turn-around in a run', this='pawn', args=['&point', 'away'], host_args=[], ret='b', shape=run_back,
     refs={'pawn.myController': 'bot'}, blocks={'point': 12}, code=[(0x12B1730, 0x12B1742), (0x116E670, 0x116E6CE), (0xB516F0, 0xB5172E), (0xEEDC10, 0xEEDC26)],
     stubs={**SCRIPT, 0x12337C0: Stub('CanDoMove', 1, can_do_move)}, globals=SET_MOVE)
case('turn_running_tick', 0x120B770, 0x120B7F4, 'src/core/me_path.cpp me_tick_bot_gait', {'self': 'TdMove_BotTurnRunning', 'pawn': 'TdBotPawn', 'bot': 'TdAIController'},
     [F('dt', 'f', .001, .1, far=False), F('self.RotationCompensationRate', 'f', -200, 200, far=False), F('pawn.bIsUsingRootRotation', 'b'), F('pawn.LegRotation', 'i', -70000, 70000),
      *[F(f'pawn.Rotation+{4 * k}', 'i', -70000, 70000) for k in range(3)], F('pawn.MovementState', 'y', choices=[44])],
     [*[(f'pawn.Rotation+{4 * k}', 'i') for k in range(3)], ('pawn.LegRotation', 'i')], title='UTdMove_BotTurnRunning::PrePerformPhysics', args=['dt'], host='bot_gait',
     refs={'self.PawnOwner': 'pawn', 'pawn.myController': 'bot'}, stubs={**IS_POLICEMAN, 0x1206DF0: Stub('the parent', 1, zero), 0xEEF970: Stub('SetRotation', 3, set_rotation)},
     note='the parent function is answered')


def in_full_run(v, r):
    run_back(v, r)
    if math.dist(*([real(v[f'{a}+{4 * k}']) for k in range(3)] for a in ('point', 'pawn.Location'))) < 150:
        v['point+0'] = bits(real(v['pawn.Location+0']) + 400.)
    v['away'] = bits(400.)


STEP = {'pawn.ThisTick': ('f', 1 / 30), 'pawn.Physics': ('y', 1), 'pawn.Velocity+0': ('f', 500.), 'pawn.AnimationWalkSpeed': ('f', 150.), 'pawn.AnimationRunSpeed': ('f', 500.),
        **{f'bot.{k}': ('b', 0) for k in ('bForceMoveTowardToReturn', 'bMoveJustFinished', 'bClearFirstMoveTowards', 'bWaitForRotation', 'bIsWalkingToNode', 'bAdjusting',
                                         'HaltAfterMoveToGoal', 'IsMovingToCover')},
        **{f'pawn.{k}': ('b', 0) for k in ('bAIIgnoreMoveInput', 'bHasStoppedAtFinalGoal')}}
case('turn_running_step', 0x1234440, 0x1234654, 'src/core/me_path.cpp walk_toward', RUN,
     [F(x.key, x.kind, choices=[4]) if x.key.endswith('WalkingState') else F(x.key, x.kind, choices=[1]) if x.key.endswith('MovementState') else F(x.key, x.kind, choices=[0]) if x.key == 'pawn.bIsWalking' else
      F(x.key, x.kind, choices=[1]) if x.key == 'answer.CanDoMove' else F(x.key, x.kind, -5000, 5000, far=False) if 'Location' in x.key or 'point+' in x.key else x for x in RUNNER] +
     [F(k, t, choices=[bits(x) if t == 'f' else x]) for k, (t, x) in STEP.items()],
     [(f'{a}.{n}', 'i') for n in ('CanDoMove', 'SetMove') for a in ('event', 'given')], title='the turn-around in a run, asked by the whole step of ours', this='pawn', args=['&point', 'away'], host='step_scripts', host_args=[], ret='b',
     shape=in_full_run, refs={'pawn.myController': 'bot', 'pawn.Controller': 'bot', 'bot.Pawn': 'pawn'}, blocks={'point': 12}, code=[(0x12B1730, 0x12B1742), (0x116E670, 0x116E6CE), (0xB516F0, 0xB5172E), (0xEEDC10, 0xEEDC26)],
     stubs={**SCRIPT, 0x12337C0: Stub('CanDoMove', 1, can_do_move)}, globals=SET_MOVE, ignored={'pawn.bRunPastNode': 'compared in turn_running'})


# The blow, the fall, the stop.
NAME.update({0x1011: 'TestHit', 0x1012: 'TriggerHitPlayer', 0x1013: 'TriggerHit', 0x1014: 'OnAfterFirstAnimation', 0x1015: 'CloseToGround'})


def test_hit(m, this, args):
    m.log['event.TestHit'] = m.log.get('event.TestHit', 0) + 1
    return m.log['values']['answer.TestHit']


ATTACK = {'RotationSpeed': 0x18, 'RotationLimitAngle': 0x1C, 'HitDetectionStartTime': 0x20, 'PredictionTime': 0x24, 'PredictionWeight': 0x28}
A = {k: f'self.AttackProperties+{v}' for k, v in ATTACK.items()}


def blow(v, r):
    """She is near him, often in front, at angles near the limit of the turn."""
    if r.random() < .1:
        return
    yaw = (v['pawn.Rotation+4'] ^ 0x80000000) - 0x80000000
    a = yaw * math.pi / 32768 + r.choice((r.uniform(-.05, .05), r.uniform(-math.pi, math.pi), math.acos(-.44807) + r.uniform(-1e-3, 1e-3)))
    d = r.choice((0., 1e-5, r.uniform(20, 300)))
    if r.random() < .8:
        v['pawn.Rotation+0'] = 0
    for k, x in enumerate((math.cos(a) * d, math.sin(a) * d, r.choice((0., r.uniform(-60, 60))))):
        v[f'enemy.Location+{4 * k}'] = bits(real(v[f'pawn.Location+{4 * k}']) + x)
        for f in ('EnemyStartLocation', 'PredictedEnemyLocation'):
            v[f'self.{f}+{4 * k}'] = bits(real(v[f'enemy.Location+{4 * k}']) + r.uniform(-150, 150))
    if r.random() < .6:
        v.update({A['PredictionTime']: bits(-.1), A['RotationSpeed']: bits(360.), A['RotationLimitAngle']: bits(180.)})


TURNED = [(f'{a}+{4 * k}', 'i') for a in ('pawn.Rotation', 'self.WantedRotation') for k in range(3)]
case('melee_turn', 0x120ACC0, 0x120B3AB, 'src/core/me_parkour.cpp tick_bot_melee', {'self': 'TdMove_BotMelee', 'pawn': 'TdBotPawn', 'bot': 'TdAIController', 'enemy': 'TdPlayerPawn'},
     [F('dt', 'f', .001, .1, far=False), F('self.MoveActiveTime', 'f', 0, 2, edges=[.3], far=False), *[x for a in ('pawn.Location', 'enemy.Location', 'self.EnemyStartLocation', 'self.PredictedEnemyLocation') for x in axes(a, -5000, 5000)],
      *[F(k, 'i', -70000, 70000) for k, _ in TURNED], F('pawn.LegRotation', 'i', -70000, 70000), F(A['RotationSpeed'], 'f', 0, 720, far=False), F(A['RotationLimitAngle'], 'f', 0, 360, far=False),
      F(A['HitDetectionStartTime'], 'f', -1, 1), F(A['PredictionTime'], 'f', -.1, 1), F(A['PredictionWeight'], 'f', 0, 1), F('answer.TestHit', 'i', choices=[0, 1]), F('self.DrawDebug', 'b', choices=[0])],
     [*TURNED, ('pawn.LegRotation', 'i'), (A['PredictionTime'], 'f'), *[(f'self.PredictedEnemyLocation+{4 * k}', 'f') for k in range(3)],
      *[(f'event.{n}', 'i') for n in ('TestHit', 'TriggerHitPlayer', 'TriggerHit', 'OnAfterFirstAnimation')]],
     title='UTdMove_BotMelee::PrePerformPhysics', args=['dt'], shape=blow, refs={'self.PawnOwner': 'pawn', 'pawn.myController': 'bot', 'bot.myEnemy': 'enemy'},
     code=[(0x11F89E0, 0x11F8AB5), (0x116E670, 0x116E6CE), (0x1172060, 0x117208E), (0x4A0D70, 0x4A0F10), (0x4250E0, 0x42519E), (0xEEDC30, 0xEEDC93)], tables={SINES: SINE_TABLE},
     stubs={**IS_POLICEMAN, 0x1206DF0: Stub('the parent', 1, zero), 0x11C3390: path_cast('player', 'enemy'), 0xEEF970: Stub('SetRotation', 3, set_rotation), 0x11F2410: Stub('TestHit', 0, test_hit),
            0x11F23B0: logged('TriggerHitPlayer'), 0x11F23E0: logged('TriggerHit'), 0x11F2450: logged('OnAfterFirstAnimation')},
     note='the parent function is answered; the lines of DrawDebug are not drawn by ours')


def ground(m, this, args):
    hit, source, end, start, flags, extent, light = args
    for name, at in (('end', end), ('start', start), ('extent', extent)):
        for k, x in enumerate(vector(m, at)):
            m.log[f'trace.{name}+{4 * k}'] = x
    m.log['trace.flags'] = flags | 0x400  # 00C14910 adds it
    if source != m.objects['pawn'] or light:
        raise BenchFailure('the trace has another source')
    if not m.log['values']['hit']:
        return 1
    m.uc.mem_write(hit + 8, struct.pack('<3I', *vector(m, start)[:2], m.log['values']['ground']))
    return 0


def falling(v, r):
    if r.random() < .9:
        feet, speed = real(v['pawn.Location+8']) - real(v['cylinder.CollisionHeight']), r.choice((-600., -1000., r.uniform(-1500, -1)))
        v['pawn.Velocity+8'], v['hit'] = bits(speed), int(r.random() < .9)
        v['ground'] = bits(feet + r.choice((speed / 2 + r.choice((0., r.uniform(-2, 2))), -r.uniform(0, 500))))


case('falling_bot', 0x1207800, 0x120796C, 'src/core/me_parkour.cpp tick_bot_fall', {'self': 'TdMove_FallingBot', 'pawn': 'TdBotPawn', 'cylinder': 'CylinderComponent'},
     [F('dt', 'f', .001, .1), F('self.bPrepareLanding', 'b', choices=[0, 0, 0, 1]), F('pawn.Velocity+8', 'f', -1500, 300), *axes('pawn.Location', -5000, 5000), F('cylinder.CollisionHeight', 'f', 40, 100),
      F('hit', 'b'), F('ground', 'f', -6000, 5000)],
     [('event.CloseToGround', 'i'), ('trace.flags', 'i'), *[(f'trace.{n}+{4 * k}', 'f') for n in ('start', 'end', 'extent') for k in range(3)]],
     title='UTdMove_FallingBot::PrePerformPhysics', args=['dt'], shape=falling, refs={'self.PawnOwner': 'pawn', 'pawn.CylinderComponent': 'cylinder'},
     stubs={0x1206DF0: Stub('the parent', 1, zero), 0x11F21B0: logged('CloseToGround'), 0xC14910: Stub('a line in the world', 7, ground)}, globals={0x1FFBCA4: 0},
     note='the parent function and the line are answered; ours asks for the height of the line that it wants')


def stopping(v, r):
    """One tick of a stop: his speed is a little beside the way he looks."""
    v['pawn.ThisTick'] = v['dt']
    if r.random() < .9:
        a, s = r.uniform(-math.pi, math.pi), r.choice((r.uniform(1, 600), 500.))
        b = a + r.choice((0., math.radians(20), r.uniform(-1, 1)))
        for k, f in enumerate((math.cos, math.sin)):
            v[f'pawn.Velocity+{4 * k}'], v[f'pawn.VelocityDir+{4 * k}'], v[f'pawn.DirectionOfMovement+{4 * k}'] = bits(f(a) * s), bits(f(a)), bits(f(b))
        for f in ('Velocity', 'VelocityDir', 'DirectionOfMovement'):
            v[f'pawn.{f}+8'] = 0


case('bot_stop_tick', 0x11FDFD0, 0x11FE0C5, 'src/core/me_path.cpp me_tick_bot_gait', {'self': 'TdMove_BotStop', 'pawn': 'TdBotPawn', 'bot': 'TdAIController'},
     [F('dt', 'f', .005, .1, far=False), F('pawn.ThisTick', 'f', .005, .1, far=False), F('pawn.MovementState', 'y', choices=[41]), F('self.bStopAnimationStarted', 'b'), F('self.bUseLegRotation', 'b'), F('self.bUsePawnRotation', 'b'),
      F('self.TimeIntoRotation', 'f', 0, 1, far=False), F('self.RotationTime', 'f', .1, 1, far=False), *[F(f'self.{k}', 'i', -40000, 40000) for k in ('DeltaLegRotationYaw', 'InitialLegRotationYaw', 'DeltaPawnRotationYaw', 'InitialPawnRotationYaw')],
      *[F(f'pawn.Rotation+{4 * k}', 'i', -70000, 70000) for k in range(3)], F('pawn.LegRotation', 'i', -70000, 70000), *[x for f, m in (('Velocity', 600), ('VelocityDir', 1), ('DirectionOfMovement', 1)) for x in axes(f'pawn.{f}', -m, m, far=False)],
      F('pawn.bIsSlowWalking', 'b'), F('pawn.bIsWalking', 'b'), F('pawn.DeltaRotation', 'i', -1400, 1400, edges=[200, -200]), F('pawn.AnimationWalkSpeed', 'f', 100, 200, far=False), F('pawn.AnimationRunSpeed', 'f', 350, 600, far=False),
      *[F(f'pawn.{k}', 'f', .1, 1, far=False) for k in ('StandToWalk', 'WalkToRun', 'RunToWalk')], F('bot.bUseMomentum', 'b')],
     [('self.TimeIntoRotation', 'f'), *[(f'pawn.Rotation+{4 * k}', 'i') for k in range(3)], ('pawn.LegRotation', 'i'), *[(f'pawn.Acceleration+{4 * k}', 'f') for k in range(3)]],
     title='UTdMove_BotStop::PrePerformPhysics', args=['dt'], host='bot_gait', shape=stopping, refs={'self.PawnOwner': 'pawn', 'pawn.myController': 'bot'}, code=[(0x1235300, 0x12355D4)],
     stubs={**IS_POLICEMAN, 0x11FCE10: Stub('the parent', 1, zero), 0xEEF970: Stub('SetRotation', 3, set_rotation)}, globals={0x1F75D44: 200}, near={f'pawn.Acceleration+{4 * k}': .02 for k in range(3)},
     note='with the acceleration of the step, 01235300; the parent function is answered')


def neighbours(v, r):
    for n in range(2):
        a, d = r.uniform(-math.pi, math.pi), r.choice((20., 49.99, 50., 50.01, r.uniform(0, 120)))
        for k, f in enumerate((math.cos, math.sin)):
            v[f'pawn{n}.Location+{4 * k}'] = bits(real(v[f'point+{4 * k}']) + f(a) * d)
        if r.random() < .6:
            v[f'pawn{n}.VelocityMagnitude2D'] = 0


case('colleague_stands', 0x1247790, 0x124783B, 'src/core/me_navigation.cpp me_place_taken',
     {'manager': 'TdAIManager', 'self': 'TdAIController', **{f'bot{n}': 'TdAIController' for n in range(2)}, **{f'pawn{n}': 'TdBotPawn' for n in range(2)}},
     [*axes('point', -5000, 5000), *[F(f'bot{n}.bIsImmobile', 'b') for n in range(2)], *[F(f'pawn{n}.VelocityMagnitude2D', 'f', 0, 500) for n in range(2)], *[x for n in range(2) for x in axes(f'pawn{n}.Location', -5000, 5000)]],
     [('ret', 'b')], title='ATdAIManager::IsPointOccupied (our name), a colleague stands there', this='manager', args=['&point', '&self'], host_args=[], ret='b', shape=neighbours, arrays={'manager.AIControllers': 3},
     refs={'manager.AIControllers[0]': 'bot0', 'manager.AIControllers[1]': 'self', 'manager.AIControllers[2]': 'bot1', 'self.AIManager': 'manager',
           **{f'bot{n}.{k}': f'pawn{n}' for n in range(2) for k in ('Pawn', 'myPawn')}}, blocks={'point': 12})


# The wall in front of a policeman who walks.
def notify_hit_wall(m, this, args):
    m.log['event.NotifyHitWall'] = m.log.get('event.NotifyHitWall', 0) + 1
    return m.log['values']['answer.NotifyHitWall']


def move_pawn(m, this, args):
    at = m.objects['pawn'] + m.layout.fields('TdBotPawn')['Location'][0]
    m.uc.mem_write(at, struct.pack('<3f', *(np.float32(real(a)) + np.float32(real(b)) for a, b in zip(vector(m, at), vector(m, args[1])))))
    return 1


def against_wall(v, r):
    """The wall across his way, at an angle near the limit of MinHitWall, sometimes a slope."""
    if r.random() < .1:
        return
    a = r.uniform(-math.pi, math.pi)
    b = a + r.choice((math.pi, 2 * math.pi / 3 + r.uniform(-1e-4, 1e-4), r.uniform(-math.pi, math.pi)))
    d, up = r.uniform(1, 2000), r.choice((0., 0., r.uniform(-.6, .6)))
    for k, (x, n) in enumerate(((math.cos(a) * d, math.cos(b)), (math.sin(a) * d, math.sin(b)), (r.choice((0., r.uniform(-300, 300))), 0.))):
        v[f'bot.Destination+{4 * k}'] = bits(real(v[f'pawn.Location+{4 * k}']) + x)
        v[f'normal+{4 * k}'] = bits(n * math.sqrt(1 - up * up) if k < 2 else up)
    v['bot.MinHitWall'] = bits(-.5)


case('hit_wall', 0xEFE520, 0xEFF102, 'src/core/movement.cpp walk_into_wall', {'pawn': 'TdBotPawn', 'bot': 'TdAIController', 'wall': 'StaticMeshActor'},
     [*axes('normal', -1, 1, far=False), *axes('pawn.Location', -5000, 5000, far=False), *axes('bot.Destination', -5000, 5000, far=False), F('pawn.Acceleration+0', 'f', choices=[bits(0.), bits(300.), bits(300.), bits(300.)]),
      *[F(f'pawn.Acceleration+{k}', 'f', choices=[0]) for k in (4, 8)], F('bot.MinHitWall', 'f', -1, 1, far=False), F('answer.NotifyHitWall', 'i', choices=[0, 1]), F('pawn.MaxStepHeight', 'f', choices=[bits(35.)]), F('pawn.Physics', 'y', choices=[1]),
      F('pawn.bDirectHitWall', 'b', choices=[0, 0, 0, 1]), F('pawn.bCanCrouch', 'b', choices=[0]), F('bot.bAdjustFromWalls', 'b', choices=[0]), F('bot.bNotifyFallingHitWall', 'b'), F('wall.bWorldGeometry', 'b'), F('pawn.bDeleteMe', 'b', choices=[0])],
     [('event.NotifyHitWall', 'i'), ('event.HitWall', 'i'), *[(f'pawn.Location+{4 * k}', 'f') for k in range(3)]],
     title='APawn::processHitWall, a policeman who walks', this='pawn', args=['normal+0', 'normal+4', 'normal+8', '&wall', 0], host_args=[], shape=against_wall,
     refs={'pawn.Controller': 'bot', 'bot.Pawn': 'pawn'},
     code=[(0xFA4440, 0xFA448B), (0x4250A0, 0x4250D5), (0x48DAB0, 0x48DB0D), (0xF2DFE0, 0xF2E006), (0xB5F780, 0xB5F783), (0xB5F7A0, 0xB5F7A3), (0xB5F800, 0xB5F803)],
     stubs={0xEF9ED0: Stub('NotifyHitWall', 4, notify_hit_wall), 0xEF9A20: Stub('HitWall', 5, logged('HitWall').answer), 0xC12050: Stub('MoveActor', 5, move_pawn), 0xFA9520: Stub('AdjustFromWall', 4, zero)}, globals={0x1FFBCA4: 0},
     note='the move is made in an empty world; the pawn branch, the vehicles and the falling part are not asked')


# The place he steers to.
def on_his_leg(v, r):
    """A leg, and he is somewhere along it, often near its end."""
    if r.random() < .1:
        return
    a, length, run = r.uniform(-math.pi, math.pi), r.choice((0., r.uniform(20, 2000), r.uniform(20, 300))), real(v['pawn.AnimationRunSpeed'])
    v['pawn.VelocityMagnitude2D'] = bits(r.choice((0., 150., run, r.uniform(0, run))))
    along = r.choice((r.uniform(-50, length + 50), length - r.uniform(0, 400)))
    side = r.uniform(-60, 60)
    for f, d, e in (('point', length, 0), ('pawn.Location', along, side)):
        for k, x in enumerate((math.cos(a) * d - math.sin(a) * e, math.sin(a) * d + math.cos(a) * e, r.uniform(-50, 50) if length else 0.)):
            for start in ('bot.StartingLocation', 'anchor.Location'):
                v[f'{f}+{4 * k}'] = bits(real(v[f'{start}+{4 * k}']) + x)
    for k in range(3):
        v[f'anchor.Location+{4 * k}'] = v[f'bot.StartingLocation+{4 * k}']
    v['away'] = bits(math.dist(*([real(v[f'{f}+{4 * k}']) for k in range(3)] for f in ('point', 'pawn.Location'))))


case('path_aim', 0x12349E0, 0x1234D10, 'src/core/me_path.cpp path_aim', {'pawn': 'TdBotPawn', 'bot': 'TdAIController', 'anchor': 'PathNode', 'path': 'ReachSpec', 'node': 'PathNode'},
     [*[x for a in ('point', 'pawn.Location', 'bot.StartingLocation', 'anchor.Location') for x in axes(a, -5000, 5000, far=False)], F('away', 'f', 0, 2000, far=False), F('pawn.Anchor', 'r:anchor'), F('bot.CurrentPath', 'r:path'),
      F('path.CollisionRadius', 'i', 30, 200, edges=[100, 101]), F('pawn.MaxLookAhead', 'i', 50, 400), F('pawn.VelocityMagnitude2D', 'f', 0, 600, far=False), F('pawn.AnimationRunSpeed', 'f', 350, 600, far=False),
      F('bot.bFirstMoveTowards', 'b'), F('bot.bFirstDestination', 'b'), F('pawn.bRunPastNode', 'b'), F('node.bIsSkippable', 'b'), F('node.bNeedsVelocityToTrigger', 'b')],
     [(f'pawn.aimPos+{4 * k}', 'f') for k in range(3)], title='ATdBotPawn::GetAimPos (our name), the place he steers to', this='pawn', args=['&yaw', '&point', 'away'], host_args=[], shape=on_his_leg,
     refs={'pawn.myController': 'bot', 'bot.Pawn': 'pawn', 'bot.RouteCache[0]': 'node'}, arrays={'bot.RouteCache': 1}, blocks={'point': 12, 'yaw': 4}, code=[(0x11E7FD0, 0x11E800E), (0x116E670, 0x116E6CE)],
     ignored={'yaw+0': 'the yaw of the way to the place, which ours takes later'}, note='ours writes the place in walk_toward')


# Lining up with a jump or a vault.
NAME[0x1018] = 'SetWalking'
SET_WALKING = {0x1FF9250: 0x1018, 0x1FF9254: 0}


def route_case(head, second):
    """Three nodes ahead of him. The classes of the first two change the rule."""
    kinds = {'node0': head, 'node1': second, 'node2': 'TdMoveNode_Vault'}
    casts = {k: (c, 'TdMoveNode' if c.startswith('TdMoveNode') else '') for k, c in kinds.items()}

    def cast(name):
        return path_cast(name, *[k for k, c in casts.items() if name in c])
    objects = {'pawn': 'TdBotPawn', 'bot': 'TdAIController', **kinds}
    inputs = [*[x for a in ('pawn.Location', 'bot.Destination', *(f'node{n}.Location' for n in range(3))) for x in axes(a, -5000, 5000, far=False)], *axes('pawn.DirectionOfMovement', -1, 1, far=False),
              F('pawn.CurrentWalkingState', 'y', choices=[0, 1, 2, 3, 4]), *[F(f'node{n}.bNeedsVelocityToTrigger', 'b') for n in range(3)], *[F(f'node{n}.bIsSpecialMove', 'b') for n in range(3)],
              *[F(f'{k}.bForceWalkToStartNode', 'b', choices=[0, 0, 0, 1]) for k, c in kinds.items() if c.startswith('TdMoveNode')]]
    return dict(objects=objects, inputs=inputs, refs={'pawn.myController': 'bot', 'pawn.Controller': 'bot', 'bot.Pawn': 'pawn', 'bot.myPawn': 'pawn', **{f'bot.RouteCache[{n}]': f'node{n}' for n in range(3)}},
                arrays={'bot.RouteCache': 3}, stubs={0x11EB960: cast('TdMoveNode_GrabHeave'), 0x11EB900: cast('TdMoveNode')})


def corner(v, r):
    """Legs and corners near the limits."""
    if r.random() < .1:
        return
    a, at = r.uniform(-math.pi, math.pi), [real(v[f'pawn.Location+{4 * k}']) for k in range(3)]
    a0 = a
    for n, lengths in enumerate(((250., 350., 450., 520.), (280., 330., 380., 430., 480., 520.), (300.,))):
        d = r.choice((r.choice(lengths) + r.uniform(-30, 30), r.uniform(3, 60), r.uniform(5, 600))) if n == 0 else r.choice(lengths) + r.uniform(-30, 30)
        at = [at[0] + math.cos(a) * d, at[1] + math.sin(a) * d, at[2] + r.choice((0., r.uniform(-40, 40)))]
        for k in range(3):
            v[f'node{n}.Location+{4 * k}'] = bits(at[k])
            if n == 0:
                v[f'bot.Destination+{4 * k}'] = bits(at[k])
        a += r.choice((0., math.acos(r.choice((.7, .5, .2, -.1, -.3, -.5))) * r.choice((1, -1)) + r.uniform(-.05, .05), r.uniform(-math.pi, math.pi)))
    b = a0 + r.choice((0., r.uniform(-.4, .4), r.uniform(-math.pi, math.pi)))
    v['pawn.DirectionOfMovement+0'], v['pawn.DirectionOfMovement+4'], v['pawn.DirectionOfMovement+8'] = bits(math.cos(b)), bits(math.sin(b)), 0
    v['node1.bNeedsVelocityToTrigger'] = int(r.random() < .85)


def distance_and_way(v, r):
    corner(v, r)
    d = [real(v[f'bot.Destination+{4 * k}']) - real(v[f'pawn.Location+{4 * k}']) for k in range(3)]
    for k in range(3):
        v[f'delta+{4 * k}'] = bits(d[k])
    v['away'] = bits(math.hypot(*d))
    if r.random() < .7:
        v['pawn.CurrentWalkingState'], v['pawn.VelocityMagnitude'] = 2, bits(r.uniform(0, 260))


KINDS = (('PathNode', 'TdMoveNode_Vault', ''), ('TdMoveNode_GrabHeave', 'TdMoveNode_Vault', '_grab'), ('TdMoveNode_Vault', 'TdMoveNode_GrabHeave', '_vault'))
for _head, _second, _tail in KINDS:
    c = route_case(_head, _second)
    case('forced_to_walk' + _tail, 0x11ED320, 0x11ED909, 'src/core/me_path.cpp forced_to_walk', c['objects'], [F('i', 'i', choices=[0, 0, 1]), *c['inputs']], [('ret', 'b')],
         title='ATdAIController::IsForcedToWalkToNextNode', this='bot', args=['i'], host='forced_to_walk', host_args=[], ret='b', shape=corner, refs=c['refs'], arrays=c['arrays'], stubs=c['stubs'],
         code=[(0x11E7C00, 0x11E7C9B)], note=f'a route of {_head}, {_second} and a vault')
    case('line_up' + _tail, 0x1234200, 0x123443A, 'src/core/me_path.cpp line_up', c['objects'],
         [*axes('delta', -500, 500, far=False), F('away', 'f', 0, 600, edges=[250], far=False), *c['inputs'], F('bot.bIsWalkingToNode', 'b'), F('bot.bWaitForRotation', 'b', choices=[0, 0, 0, 1]), F('bot.MoveTimer', 'f', 0, 10, far=False),
          F('pawn.bIsWalking', 'b'), F('pawn.MovementState', 'y', choices=[1, 1, 1, 2]), F('pawn.VelocityMagnitude', 'f', 0, 600, far=False), F('pawn.AnimationWalkSpeed', 'f', 100, 200, far=False),
          *[F(f'pawn.{f}+{4 * k}', 'f', choices=[bits(100.)]) for f in ('Acceleration', 'Velocity') for k in range(3)], F('pawn.CurrentRotationSpeed', 'i', -900, 900)],
         [('bot.bIsWalkingToNode', 'b'), ('bot.bWaitForRotation', 'b'), ('bot.MoveTimer', 'f'), ('pawn.CurrentRotationSpeed', 'i'), ('event.SetWalking', 'i'), ('given.SetWalking', 'i'),
          *[(f'pawn.{f}+{4 * k}', 'f') for f in ('Acceleration', 'Velocity') for k in range(3)]],
         title='ATdBotPawn::UpdateWalkingToNode (our name), lining up with a jump or a vault', this='pawn', args=['&delta', 'away'], host='line_up', host_args=[], shape=distance_and_way, refs=c['refs'], arrays=c['arrays'],
         stubs={**c['stubs'], **SCRIPT}, blocks={'delta': 12}, globals=SET_WALKING, code=[(0x11E7C00, 0x11E7C9B), (0x11E7E40, 0x11E7E5C), (0x11EE270, 0x11EE3D3), (0x11ED320, 0x11ED909), (0x12B1730, 0x12B1742)],
         note=f'a route of {_head}, {_second} and a vault')

case('passed_move_node', 0x123B270, 0x123B3EF, 'src/core/me_path.cpp passed_move_node', {'node': 'TdMoveNode_Vault', 'pawn': 'TdBotPawn'},
     [*[x for a in ('next', 'node.Location', 'pawn.Location') for x in axes(a, -5000, 5000, far=False)], *axes('pawn.Velocity', -600, 600, far=False), *[F(f'pawn.Rotation+{4 * k}', 'i', -70000, 70000) for k in range(3)]],
     [('ret', 'b')], title='ATdMoveNode::HasPassed (our name), he has passed the node of a jump or a vault', this='node', args=['&pawn', '&next'], host_args=[], ret='b', blocks={'next': 12},
     code=[(0x4250E0, 0x42519E), (0x1172060, 0x117208E), (0x4A0D70, 0x4A0F10)], tables={SINES: SINE_TABLE})
case('facing_wanted', 0xF2E980, 0xF2E9BB, 'src/core/me_path.cpp facing_wanted', {'pawn': 'TdBotPawn'},
     [F('pawn.DesiredRotation+4', 'i', -70000, 70000), F('pawn.Rotation+4', 'i', -70000, 70000), F('pawn.AllowedYawError', 'i', 0, 4000)], [('ret', 'b')],
     title='APawn::ReachedDesiredRotation', this='pawn', args=[], ret='b', host_args=[],
     shape=lambda v, r: v.update({'pawn.DesiredRotation+4': (v['pawn.Rotation+4'] + r.choice((1, -1)) * v['pawn.AllowedYawError'] + r.choice((0, 1, -1, 65536))) & 0xFFFFFFFF}) if r.random() < .7 else None)


# He starts, and he stops: the clip that carries him into his walk, his run, or a turn on the spot. What the scripts are asked, and what they are given.
NAME.update({0x1020: 'SetFocusPoint', 0x1021: 'SetMoveDestination', 0x1022: 'PreStopMove'})


def carried_call(m, this, args):
    """A script function, run: counted, with the point it is given; one of them says yes or no."""
    script_call(m, this, args)
    name = NAME[args[0]]
    if name in ('SetFocusPoint', 'SetMoveDestination'):
        for k in range(3):
            m.log[f'to.{name}+{4 * k}'] = struct.unpack('<I', m.uc.mem_read(args[1] + 4 * k, 4))[0]
    if name == 'PreStopMove':
        m.uc.mem_write(args[1], struct.pack('<I', m.log['values']['may.stop']))


def may_do(m, this, args):
    m.log['event.CanDoMove'] = m.log.get('event.CanDoMove', 0) + 1
    m.log['given.CanDoMove'] = args[0] & 0xFF
    return m.log['values'][f'may.{args[0] & 0xFF}']


def about_to_start(v, r):
    """A goal round him, often close to straight ahead; at rest, slow, or already at his pace."""
    yaw = (v['pawn.Rotation+4'] ^ 0x80000000) - 0x80000000
    a = yaw * math.pi / 32768 + r.choice((0., .3176, -.3176, r.uniform(-3.1, 3.1))) + r.choice((0., r.uniform(-.02, .02)))
    d = r.choice((9., 11., 300., r.uniform(12, 3000)))
    v.update({'delta+0': bits(math.cos(a) * d), 'delta+4': bits(math.sin(a) * d), 'delta+8': 0, 'away': bits(d)})
    speed = r.choice((0., 0., r.uniform(0, 160), real(v['pawn.AnimationWalkSpeed']) + r.choice((-15.5, -14.5, 4.5, 5.5)), 500.))
    b = r.uniform(-3.1, 3.1)
    v.update({'pawn.Velocity+0': bits(math.cos(b) * speed), 'pawn.Velocity+4': bits(math.sin(b) * speed)})
    if r.random() < .7:
        v['pawn.MovementState'] = 1
    if r.random() < .5:
        v['pawn.CurrentWalkingState'] = 0
    v['pawn.StartedRunningTimeStamp'] = bits(real(v['level.TimeSeconds']) - r.choice((.4, .6, .5, 10.)))
    if v['bot.MoveGoal'] == 0 or r.random() < .5:
        for k in range(3):
            v[f'bot.MovePoint+{4 * k}'] = bits(real(v[f'pawn.Location+{4 * k}']) + real(v[f'delta+{4 * k}']) + r.choice((0., 0., 2., 4.)))


def about_to_stop(v, r):
    about_to_start(v, r)
    if r.random() < .6:
        v.update({'pawn.Velocity+0': bits(500.), 'pawn.MovementState': 1, 'bot.IsMovingToCover': 0, 'bot.HaltAfterMoveToGoal': 1, 'may.41': 1})
        if v['bot.MoveGoal'] and r.random() < .5:
            v['bot.MoveTarget'] = 1


CARRIED = {**RUN, 'animation': 'TdAIAnimationController', 'turning': 'TdMove_BotTurnStanding', 'stopping': 'TdMove_BotStop', 'level': 'WorldInfo'}
ON_HIS_FEET = [F(f'delta+{k}', 'f', choices=[0]) for k in (0, 4, 8)] + [F('away', 'f', choices=[0]), *axes('pawn.Location', -5000, 5000, far=False), F('pawn.Rotation+0', 'i', choices=[0]), F('pawn.Rotation+4', 'i', -70000, 70000),
    F('pawn.Rotation+8', 'i', choices=[0]), *axes('pawn.Velocity', 0, 0, far=False), *axes('pawn.Acceleration', -900, 900, far=False), F('pawn.CurrentWalkingState', 'y', 0, 5), F('pawn.bIsWalking', 'b'), F('pawn.bIsCrouched', 'b', choices=[0]),
    F('pawn.MovementState', 'y', 0, 3), F('pawn.CurrentRotationSpeed', 'i', -9000, 9000), F('pawn.MaxRotationSpeed', 'i', 0, 9000), F('pawn.AnimationWalkSpeed', 'f', 60, 200, far=False), F('pawn.StartedRunningTimeStamp', 'f', 0, 1),
    F('level.TimeSeconds', 'f', 20, 900, far=False), F('animation.AnimationState', 'y', choices=[0, 0, 0, 1, 2]), F('bot.MoveGoal', 'r:goal'), F('bot.MoveTarget', 'r:goal'), *axes('bot.MovePoint', -5000, 5000, far=False),
    F('bot.IsMovingToCover', 'b', choices=[0, 0, 0, 1]), F('bot.HaltAfterMoveToGoal', 'b', choices=[1, 1, 1, 0]), *[F(f'may.{n}', 'i', choices=[0, 1]) for n in (41, 42, 43, 45)], F('may.stop', 'i', choices=[0, 1, 1])]
SCRIPTS_SEEN = [('ret', 'b'), *[(f'{a}.{n}', 'i') for n in ('CanDoMove', 'SetMove') for a in ('event', 'given')]]
CARRY = dict(this='pawn', args=['&delta', 'away'], host_args=[], ret='b', shape=about_to_start, blocks={'delta': 12}, arrays={'pawn.Moves': 46}, tables={SINES: SINE_TABLE},
             refs={'pawn.myController': 'bot', 'pawn.myAnimationController': 'animation', 'animation.AiPawn': 'pawn', 'pawn.WorldInfo': 'level', 'pawn.Moves[45]': 'turning', 'pawn.Moves[41]': 'stopping'},
             globals={**SET_MOVE, 0x2055744: 0x1020, 0x2055748: 0, 0x205574C: 0x1021, 0x2055750: 0, 0x20559E4: 0x1022, 0x20559E8: 0})
PLACES = {f'to.{n}+{k}': .01 for n in ('SetFocusPoint', 'SetMoveDestination') for k in (0, 4, 8)}
CARRY_STUBS = {**{at: s for at, s in SCRIPT.items() if at != 0x114AB80 and at != 0xB8E5D0}, 0xB8E5D0: Stub('run a script function', 3, carried_call), 0x114AB80: Stub('run a script function', 3, carried_call), 0x12337C0: Stub('CanDoMove', 1, may_do),
               0x1236E90: path_cast('turn on the spot', 'turning'), 0x1236EF0: path_cast('stop', 'stopping'), 0x12B1760: Stub('no custom animation', 1, zero)}
IN_A_CROUCH = [(0x1232F80, 0x1232FB4), (0x120CF90, 0x120CF9D), (0x120D170, 0x120D1CA)]
case('start_moving', 0x1237600, 0x1237B9A, 'src/core/me_path.cpp start_moving', CARRIED, ON_HIS_FEET,
     [*SCRIPTS_SEEN, ('event.SetFocusPoint', 'i'), *[(f'to.SetFocusPoint+{k}', 'f') for k in (0, 4, 8)], ('pawn.StartedRunningTimeStamp', 'f'), *[(f'pawn.{a}+{k}', 'f') for a in ('Velocity', 'Acceleration') for k in (0, 4, 8)]],
     title='ATdBotPawn (our name: StartMoving), the walk, the run or the turn that begins his way', near={k: x for k, x in PLACES.items() if 'Focus' in k}, stubs=CARRY_STUBS,
     code=[(0x12B1730, 0x12B1742), (0x1233960, 0x12339B2), (0x1172060, 0x117208E), (0x4A0D70, 0x4A0F10), *IN_A_CROUCH], **CARRY)
case('stop_moving', 0x1237BA0, 0x1237D6E, 'src/core/me_path.cpp stop_moving', CARRIED, ON_HIS_FEET,
     [*SCRIPTS_SEEN, ('event.SetMoveDestination', 'i'), *[(f'to.SetMoveDestination+{k}', 'f') for k in (0, 4, 8)], ('event.PreStopMove', 'i')],
     title='ATdBotPawn (our name: StopMoving), the stop at the end of his way', near={k: x for k, x in PLACES.items() if 'Dest' in k}, stubs=CARRY_STUBS,
     code=[(0x12B1730, 0x12B1742), (0x12338F0, 0x1233942), (0x1232490, 0x12324D0)], **{**CARRY, 'shape': about_to_stop})


# He lets go of the next place of his route before he reaches it, as early as his look-ahead allows. On his first leg another rule comes first.
def near_the_next(v, r):
    """A leg of his route, him beside it, in a run or a walk along it, at a distance near the limits."""
    a, d = r.uniform(-3.1, 3.1), r.uniform(150, 1500)
    start = 'bot.StartingLocation' if v['bot.bFirstDestination'] or not v['self.Anchor'] else 'old.Location'
    away, side = r.choice((99., 101., 399., 401., r.uniform(1, 200), r.uniform(1, 700))), r.choice((0., r.uniform(-60, 60)))
    x, y = math.cos(a), math.sin(a)
    here = [real(v[f'self.Location+{4 * k}']) for k in range(3)]
    end = [here[0] + x * away - y * side, here[1] + y * away + x * side, here[2] - r.choice((0., 0., 40., 149., 151.))]
    speed, b = r.choice((0., 150., 500., r.uniform(0, 650))), a + r.choice((0., 0., r.uniform(-3.1, 3.1)))
    for k in range(3):
        v[f'point+{4 * k}'] = bits(end[k])
        v[f'{start}+{4 * k}'] = v[f'point+{4 * k}'] if r.random() < .03 else bits(end[k] - (x * d, y * d, 0.)[k])
        v[f'self.Velocity+{4 * k}'] = bits((math.cos(b) * speed, math.sin(b) * speed, 0.)[k])
    turn = a + r.choice((0., .4, .5, -.44, r.uniform(-3.1, 3.1)))
    for place in ('node1.Location', 'bot.MovePoint'):
        far = r.uniform(100, 900)
        for k in range(3):
            v[f'{place}+{4 * k}'] = bits(end[k] + (math.cos(turn) * far, math.sin(turn) * far, 0.)[k])
    v['self.VelocityMagnitude2D'] = bits(speed)
    v['away'] = bits(math.dist(here, end))


NEXT_IN = [*ROUTE_IN, *DROP_IN, *[F(f'point+{k}', 'f', choices=[0]) for k in (0, 4, 8)], F('away', 'f', choices=[0]), *axes('self.Location', -3000, 3000, far=False), *axes('self.Velocity', 0, 0, far=False),
           *[x for a in ('old.Location', 'node1.Location', 'bot.StartingLocation', 'bot.MovePoint') for x in axes(a, 0, 0, far=False)], F('self.Anchor', 'r:old', choices=[1, 1, 1, 0]), F('bot.CurrentPath', 'r:spec0'),
           F('spec0.CollisionRadius', 'i', 30, 200, edges=[100, 101]), F('spec0.reachFlags', 'i', choices=[1, 8, 9]), F('self.MaxLookAhead', 'i', 50, 400), F('self.VelocityMagnitude2D', 'f', choices=[0]),
           F('self.AnimationRunSpeed', 'f', 350, 600, far=False), F('self.CurrentWalkingState', 'y', choices=[4, 4, 3, 2]), F('bot.bFirstDestination', 'b'), F('bot.bSkipReachableTest', 'b', choices=[0])]
NEXT = dict(this='self', args=['&point', 'away'], ret='b', host='next_node', host_args=[], blocks={'point': 12}, shape=near_the_next, **{**ON_ROUTE, 'code': [*ON_ROUTE['code'], (0x11E7FD0, 0x11E800E), (0x11E7E40, 0x11E7E6F), (0x4250E0, 0x425196)]})
NEXT_OUT = [('ret', 'b'), *DROP_OUT, ('bot.bSkipReachableTest', 'b')]
case('next_node_first', 0x12347C0, 0x12349D6, 'src/core/me_path.cpp pass_node', GUARD, [*NEXT_IN, F('bot.bFirstMoveTowards', 'b', choices=[1]), F('bot.bIsWalkingToNode', 'b', choices=[1])], NEXT_OUT,
     title='ATdBotPawn (our name: PassFirstNode), the next place of his route on his first leg', note='he walks to a node, which only the rule of 0x01234d10 reads: that one then says no', **NEXT)
case('next_node', 0x1234D10, 0x1234FD9, 'src/core/me_path.cpp pass_node', GUARD, [*NEXT_IN, F('bot.bFirstMoveTowards', 'b', choices=[0]), few('bot.bIsWalkingToNode', 0, 0, 0, 1), F('bot.bWaitForRotation', 'b', choices=[0])], NEXT_OUT,
     title='ATdBotPawn (our name: PassNode), the next place of his route', note='he does not wait for a turn: the tick has ended before, on both sides', **NEXT)
