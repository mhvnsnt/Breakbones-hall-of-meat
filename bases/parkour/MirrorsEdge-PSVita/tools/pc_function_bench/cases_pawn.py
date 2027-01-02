"""The functions of the pawn. Addresses, field names and thresholds only."""
import math
import struct
from bench import Case, F, bits, real
from pcfn import BenchFailure, Stub

CASES = []
CHILD = 'Engine.AnimNodeBlendBase.AnimBlendChild'
GROUP = 'Engine.AnimNodeSynch.SynchGroup'
SINES = {0x2028088: struct.pack('<16384f', *(math.sin(i * 2. * math.pi / 16384) for i in range(16384)))}  # as in cases.py
STRENGTH = (0xD10650, 0xD106B6)  # USkelControlBase::SetSkelControlStrength


def case(*a, **k):
    CASES.append(Case(*a, **k))


def stack(m, n=0):
    from unicorn import x86_const as ux
    return struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4 + 4 * n, 4))[0]


def axes(key, lo, hi, **k):
    return [F(f'{key}+{4 * n}', 'f', lo, hi, **k) for n in range(3)]


def label(m, at):
    return next((k for k, v in m.objects.items() if v == at), None)


def count(key, answer=0):
    """A call that counts itself in the log."""
    def note(m, this, args):
        m.log[key] = m.log.get(key, 0) + 1
        return answer
    return note


# The legs of the third person mesh follow those of the first.
SHARED = [('SharedMasterRelativePosition', 'f'), ('SharedMasterMoveDelta', 'f')]
case('sync_legs', 0x12B9F80, 0x12B9FCD, 'src/core/me_player.cpp:117', {'self': 'TdPlayerPawn', 'first': 'AnimNodeSynch', 'third': 'AnimNodeSynch'},
     [F(f'{n}.Groups[{g}].{k}', t, -2, 2) for n in ('first', 'third') for g in range(3) for k, t in SHARED]
     + [F(f'third.Groups[{g}].bUseSharedMasterControlNode', 'b') for g in range(3)],
     [(f'{n}.Groups[{g}].{k}', t) for n in ('first', 'third') for g in range(3) for k, t in SHARED], title='ATdPawn::SyncLegMovement',
     refs={'self.MasterSync1p': 'first', 'self.MasterSync3p': 'third'}, arrays={'first.Groups': 3, 'third.Groups': 3},
     elements={'first.Groups': GROUP, 'third.Groups': GROUP}, host='native:SyncLegMovement', host_args=[])

ROOTS = {'first': 'SkelControlSingleBone', 'third': 'SkelControlSingleBone'}
case('root_offset', 0x12B2430, 0x12B2545, 'src/core/me_player.cpp:157', {'self': 'TdPlayerPawn', **ROOTS},
     [F('x', 'f', -60, 60, edges=[.1, -.1]), F('y', 'f', -.2, .2, edges=[.1]), F('z', 'f', -.2, .2, edges=[.1]), F('blend', 'f', 0, 2), F('space', 'y', 0, 4),
      F('self.RootControl1p', 'r:first'), F('self.RootControl3p', 'r:third'),
      *[F(f'{n}.{k}', 'f', 0, 1) for n in ROOTS for k in ('StrengthTarget', 'BlendTimeToGo', 'ControlStrength')]],
     [(f'{n}.{k}', 'f') for n in ROOTS for k in ('StrengthTarget', 'BlendTimeToGo', 'ControlStrength', *[f'BoneTranslation+{4 * i}' for i in range(3)])]
     + [(f'{n}.BoneTranslationSpace', 'y') for n in ROOTS], title='ATdPawn::SetRootOffset', args=['x', 'y', 'z', 'blend', 'space'],
     host='native:SetRootOffset', code=[STRENGTH])

case('mesh_height', 0x12B1610, 0x12B1654, 'src/core/me_parkour.cpp:247',
     {'self': 'TdPlayerPawn', 'first': 'TdSkeletalMeshComponent', 'third': 'TdSkeletalMeshComponent'},
     [F('target', 'f', -120, 20), F('force', 'b'), F('self.TargetMeshTranslationZ', 'f', -120, 20), F('self.Mesh1p', 'r:first'), F('self.Mesh3p', 'r:third', choices=[1]),
      F('first.Translation+8', 'f', -120, 20), F('third.Translation+8', 'f', -120, 20)],
     [('self.TargetMeshTranslationZ', 'f'), ('first.Translation+8', 'f'), ('third.Translation+8', 'f')],
     title='ATdPawn::SetTargetMeshZ with ATdPawn::vf_428', args=['target', 'force'], host='native:SetTargetMeshZ',
     code=[(0x12BA240, 0x12BA2D2)])


def placed(v, r):
    """LocalToWorld as the component keeps it: the RotOrigin of the rig, whose Y points down, the turn of the mesh, that of the pawn, the place.
    The pawn has turned since the last tick of the body: the matrix has the yaw of before."""
    v['self.Rotation+4'] &= 0xFFFF
    yaw, own = (int.from_bytes(v[k].to_bytes(4, 'little'), 'little', signed=True) * math.pi / 32768 for k in ('self.Rotation+4', 'mesh.Rotation+4'))
    yaw -= int.from_bytes(v['since'].to_bytes(4, 'little'), 'little', signed=True) * math.pi / 32768
    c, s = math.cos(yaw + own), math.sin(yaw + own)
    rows = [(s, -c, 0, 0), (0, 0, -1, 0), (c, s, 0, 0),
            [real(v[f'self.Location+{4 * k}']) + (real(v['mesh.Translation+8']) if k == 2 else 0) for k in range(3)] + [1]]
    for i in range(4):
        for k in range(4):
            v[f'mesh.LocalToWorld+{16 * i + 4 * k}'] = bits(rows[i][k])


MATRIX = [4 * k for k in range(16)]
case('leg_matrix', 0x12BA830, 0x12BA8A9, 'src/core/me_parkour.cpp:847', {'self': 'TdBotPawn', 'mesh': 'TdSkeletalMeshComponent'},
     [F('yaw', 'i', -32768, 32767), F('since', 'i', -4000, 4000), F('self.Rotation+4', 'i', 0, 65535), F('mesh.Rotation+4', 'i', choices=[0, -16384 & 0xFFFFFFFF]), *axes('self.Location', -9000, 9000, far=False),
      F('mesh.Translation+8', 'f', -100, 0, far=False), *[F(k, 'i', choices=[0]) for k in ('mesh.Rotation+0', 'mesh.Rotation+8')],
      *[F(k, 'f', choices=[0]) for k in ('mesh.Translation+0', 'mesh.Translation+4')], *[F(f'mesh.LocalToWorld+{k}', 'f') for k in MATRIX]],
     [(f'mesh.LocalToLegRotatedWorld+{k}', 'f') for k in MATRIX], title='ATdPawn::UpdateLegToWorldMatrix', args=['yaw'], host='leg_matrix', host_args=[],
     refs={'self.Mesh': 'mesh'}, code=[(0x4A0D70, 0x4A0F10), (0x4465B0, 0x446800)], shape=placed, tables=SINES, near={f'mesh.LocalToLegRotatedWorld+{k}': 2e-7 for k in MATRIX[:12]},
     note='the mesh turns about the vertical alone and stands over the origin of the pawn; ours leaves the turn of the rig out, the bench puts it in')


def cleared(m, this, args):
    m.log['cleared'] = 1


case('set_physics', 0x12B0CA0, 0x12B0D56, 'src/core/natives_engine.cpp:7463', {'self': 'TdPlayerPawn', 'cylinder': 'CylinderComponent'},
     [F('to', 'y', 0, 15), F('self.Physics', 'y', 0, 15), F('self.bLockBase', 'b', choices=[1]), F('self.bStatic', 'b', choices=[0]), F('self.bDeleteMe', 'b', choices=[0]), F('self.Location+8', 'f', -9000, 9000), F('cylinder.CollisionHeight', 'f', 0, 100),
      F('self.bIsWallWalking', 'b'), F('self.NewFloorSmooth', 'f', -9, 9), F('self.EnterFallingHeight', 'f', -9, 9), F('self.AnimLockRefCount', 'y', 0, 9)],
     [('self.bIsWallWalking', 'b'), ('self.NewFloorSmooth', 'f'), ('self.EnterFallingHeight', 'f'), ('self.AnimLockRefCount', 'y'), ('cleared', 'b')],
     title='ATdPawn::setPhysics', args=['to', 0, 0, 0, bits(1.)], refs={'self.CylinderComponent': 'cylinder', 'self.CollisionComponent': 'cylinder'},
     globals={0x20567F8: 0, 0x20567F4: 0}, stubs={0xEF02E0: Stub('ClearTimer', 3, cleared), 0xEFA9E0: Stub('AActor::setPhysics', 5, count('base'))},
     note='AActor::setPhysics is answered, the base is locked')

case('tick_special', 0x12C4650, 0x12C46A6, 'src/core/me_parkour.cpp:2531', {'self': 'TdPlayerPawn'},
     [F('dt', 'f', .001, .4, far=False), F('self.bDeleteMe', 'b', choices=[0]), F('self.GravityModifierTimer', 'f', -.1, 1), F('self.GravityModifier', 'f', 0, 2),
      F('self.Role', 'y', choices=[2]), F('self.Physics', 'y', choices=[1]), F('self.MovementState', 'y', choices=[0]), F('self.ASPollSlots', 'i', choices=[10]),
      F('self.ASFilterTime', 'f', choices=[bits(1.)]), F('self.ASPollInterval', 'f', choices=[bits(.1)]), F('self.ASSlotPointer', 'i', choices=[0])],
     [('self.GravityModifierTimer', 'f'), ('self.GravityModifier', 'f')], title='ATdPlayerPawn::TickSpecial', args=['dt'],
     stubs={0x12BED30: Stub('ATdPawn::TickSpecial', 1, count('base')), 0x12C3E60: Stub('sounds', 1, count('sounds'))},
     note='the timer of gravity: the tick of the class above and the sounds are answered')

# The nine kinds of custom animation, each with its node for either view.
SLOTS = [('CustomCannedNode1p', 'CustomCannedNode3p'), ('CustomCannedUpperBodyNode1p', 'CustomCannedUpperBodyNode3p'), ('CustomFullBodyNode1p', 'CustomFullBodyNode3p'),
         ('CustomFullBodyDirNode1p', 'CustomFullBodyDirNode3p'), ('CustomUpperBodyNode1p', 'CustomUpperBodyNode3p'), ('CustomLowerBodyNode1p', 'CustomLowerBodyNode3p'),
         ('CustomCameraNode',), ('CustomWeaponNode1p', 'CustomWeaponNode3p'), ('CustomFaceNode',)]
NODES = {f'n{i}': name for i, name in enumerate(n for pair in SLOTS for n in pair)}
SEQUENCES = {n: 's' + n[1:] for n in NODES}


def the_sequence(m, this, args):
    n = label(m, this)
    m.log['asked.' + n] = 1
    return m.objects['s' + n[1:]]


def notified(m, this, args):
    m.log['event.OnAnimationStopped'] = m.log.get('event.OnAnimationStopped', 0) + 1
    m.log['told.' + label(m, args[0])] = 1


def slot_choice(v, r):
    v['kind'] = r.randrange(9) if r.random() < .95 else 9


STATE = [F(f'self.{name}', f'r:{n}', choices=[0, 1, 1, 1]) for n, name in NODES.items()]
WEIGHTS = [f'{n}.Children[{k}].Weight' for n in NODES for k in (0, 1)]
case('stop_custom_anim', 0x12BAB30, 0x12BAD9E, 'src/core/me_player.cpp:744',
     {'self': 'TdPlayerPawn', 'move': 'TdMove', **{n: 'TdAnimNodeSlot' for n in NODES}, **{s: 'AnimNodeSequence' for s in SEQUENCES.values()}},
     [F('kind', 'y', 0, 9), F('blend', 'f', 0, 1), *STATE, F('self.MovementState', 'y', choices=[0]), F('move.CurrentCustomAnimName', 'i', 1, 3, far=False),
      F('move.CurrentCustomAnimName+4', 'i', choices=[0]), *[F(f'{s}.AnimSeqName', 'i', 1, 3, far=False) for s in SEQUENCES.values()],
      *[F(f'{s}.AnimSeqName+4', 'i', choices=[0]) for s in SEQUENCES.values()], *[F(f'{n}.bIsPlayingCustomAnim', 'b') for n in NODES],
      *[F(w, 'f', 0, 1) for w in WEIGHTS], *[F(f'{n}.BlendTimeToGo', 'f', 0, 1) for n in NODES], *[F(f'{n}.TargetChildIndex', 'i', choices=[0, 1]) for n in NODES],
      *[F(f'{n}.CustomChildIndex', 'i', choices=[0, 1, 1, 1]) for n in NODES]],
     [(f'{n}.bIsPlayingCustomAnim', 'b') for n in NODES] + [(w, 'f') for w in WEIGHTS] + [(f'{n}.TargetWeight[{k}]', 'f') for n in NODES for k in (0, 1)]
     + [(f'{n}.BlendTimeToGo', 'f') for n in NODES] + [(f'{n}.TargetChildIndex', 'i') for n in NODES] + [('event.OnAnimationStopped', 'i')],
     title='ATdPawn::StopCustomAnim with UAnimNodeSlot::StopCustomAnim, UAnimNodeSlot::GetCustomAnimNodeSeq', args=['kind', 'blend'], host='native:StopCustomAnim',
     arrays={'self.Moves': 1, **{f'{n}.Children': 2 for n in NODES}, **{f'{n}.TargetWeight': 2 for n in NODES}}, elements={f'{n}.Children': CHILD for n in NODES},
     refs={'self.Moves[0]': 'move', **{f'{n}.Children[1].Anim': s for n, s in SEQUENCES.items()}}, code=[(0xCF3180, 0xCF31A5), (0xCF3270, 0xCF3293), (0xCEFF80, 0xCF0036)],
     stubs={0x12B0600: Stub('OnAnimationStopped', 1, notified), 0xCF0580: Stub('cast', 0, lambda m, this, args: stack(m))}, shape=slot_choice)

case('get_custom_animation', 0x12B1760, 0x12B18C9, 'src/core/me_parkour.cpp:283',
     {'self': 'TdPlayerPawn', 'first': 'TdSkeletalMeshComponent', 'third': 'TdSkeletalMeshComponent', **{n: 'TdAnimNodeSlot' for n in NODES}, **{s: 'AnimNodeSequence' for s in SEQUENCES.values()}},
     [F('kind', 'y', 0, 9), *STATE, F('self.Mesh', 'r:first')], [(f'asked.{n}', 'b') for n in NODES], title='ATdPawn::GetCustomAnimation', args=['kind'], host_args=[],
     refs={'self.Mesh1p': 'first', 'self.Mesh3p': 'third'}, stubs={0xCF3270: Stub('GetCustomAnimNodeSeq', 0, the_sequence)}, shape=slot_choice)


def played(m, this, args):
    if not args[0]:
        return
    n = label(m, args[0])
    m.log['played.' + n] = m.log.get('played.' + n, 0) + 1
    m.log['motion.' + n] = args[8]
    for key, v in zip(('name', 'rate', 'in', 'out', 'loop', 'over', 'turn'), (args[1], *args[3:8], args[9])):
        m.log['started.' + key] = v


SWITCH = [F(k, 'i', choices=[0, 1]) for k in ('loop', 'over', 'motion', 'turn')]
case('play_custom_anim', 0x12B1A40, 0x12B21DC, 'src/core/me_parkour.cpp:314',
     {'self': 'TdPlayerPawn', 'first': 'TdSkeletalMeshComponent', 'third': 'TdSkeletalMeshComponent', **{n: 'TdAnimNodeSlot' for n in NODES}, **{s: 'AnimNodeSequence' for s in SEQUENCES.values()}},
     [F('kind', 'y', 0, 9), F('name', 'i', 1, 9, far=False), F('zero', 'i', choices=[0]), F('rate', 'f', -2, 2), F('in', 'f', 0, 1), F('out', 'f', 0, 1), *SWITCH, *STATE,
      F('self.Mesh', 'r:first'), F('self.MovementState', 'y', choices=[1])],
     [(f'{k}.{n}', 'b') for n in NODES for k in ('played', 'motion')] + [(f'started.{k}', 'f' if k in ('rate', 'in', 'out') else 'i') for k in ('name', 'rate', 'in', 'out', 'loop', 'over', 'turn')],
     title='ATdPawn::PlayCustomAnim', args=['kind', 'name', 'zero', 'rate', 'in', 'out', 'loop', 'over', 'motion', 'turn'], host_args=[],
     refs={'self.Mesh1p': 'first', 'self.Mesh3p': 'third'}, stubs={0x12BAA50: Stub('play in one node', 10, played), 0x12BEC20: Stub('tell the other machines', 10, count('told'))},
     shape=slot_choice)


# The steps of a policeman: his start, his stop and his turns. The tick of the class above is answered.
def turned(m, this, args):
    """SetRotation: the bench stores the angles, as ours does."""
    at = this + m.layout.fields('TdBotPawn')['Rotation'][0]
    for k in range(12):
        m.written.setdefault(at + k, m.uc.mem_read(at + k, 1)[0])
    m.uc.mem_write(at, struct.pack('<3I', *args))


YAW = dict(lo=-70000, hi=70000)
BASE = {0x1206DF0: Stub('tick of the class above', 1, count('base')), 0x11FCE10: Stub('tick of the class above', 1, count('base')),
        0x11F3660: Stub('cast', 0, lambda m, this, args: stack(m)), 0xEEF970: Stub('SetRotation', 3, turned)}
BODY = [F(f'pawn.Rotation+{k}', 'i', **YAW) for k in (0, 4, 8)] + [F('pawn.LegRotation', 'i', **YAW), F('dt', 'f', .001, .4, far=False)]
BODY_OUT = [('pawn.Rotation+0', 'i'), ('pawn.Rotation+4', 'i'), ('pawn.Rotation+8', 'i'), ('pawn.LegRotation', 'i')]
case('bot_turn_standing', 0x120B690, 0x120B763, 'src/core/me_sp01.cpp:658', {'self': 'TdMove_BotTurnStanding', 'pawn': 'TdBotPawn'},
     [*BODY, F('self.TimeIntoRotation', 'f', 0, 2, far=False), F('self.RotationTime', 'f', .1, 2, far=False), F('self.bRotatePawn', 'b'),
      *[F(f'self.{k}', 'i', **YAW) for k in ('DeltaRotationYaw', 'DeltaLegRotationYaw', 'InitialPawnRotationYaw', 'InitialLegRotationYaw')]],
     [*BODY_OUT, ('self.TimeIntoRotation', 'f')], title='UTdMove_BotTurnStanding::TickMove', args=['dt'], host='bot_turn', host_args=[],
     refs={'self.PawnOwner': 'pawn'}, stubs=BASE, note='the tick of TdPhysicsMove is answered')
case('bot_stop', 0x11FDFD0, 0x11FE0C5, 'src/core/me_path.cpp:1131', {'self': 'TdMove_BotStop', 'pawn': 'TdBotPawn'},
     [*BODY, F('pawn.MovementState', 'y', choices=[41]), F('self.TimeIntoRotation', 'f', 0, 2, far=False), F('self.RotationTime', 'f', .1, 2, far=False),
      F('self.bStopAnimationStarted', 'b', choices=[1]), F('self.bUseLegRotation', 'b'), F('self.bUsePawnRotation', 'b'),
      *[F(f'self.{k}', 'i', **YAW) for k in ('DeltaPawnRotationYaw', 'DeltaLegRotationYaw', 'InitialPawnRotationYaw', 'InitialLegRotationYaw')]],
     [*BODY_OUT, ('self.TimeIntoRotation', 'f')], title='UTdMove_BotStop::TickMove', args=['dt'], host='bot_gait', host_args=[], refs={'self.PawnOwner': 'pawn'}, stubs=BASE,
     note='the tick of TdMove is answered, the clip of the stop has started')


def destination(m, this, args):
    m.log['event.GetMoveToDestination'] = m.log.get('event.GetMoveToDestination', 0) + 1
    m.uc.mem_write(args[0], struct.pack('<3I', *(m.log['values'][f'to+{4 * k}'] for k in range(3))))
    return args[0]


def tracked(m, this, args):
    m.log['track'] = args[0]
    m.log['event.UpdateLegToWorldMatrix'] = m.log.get('event.UpdateLegToWorldMatrix', 0) + 1


def toward(v, r):
    """Mostly a place that lies where he already turns to, so that the way is corrected."""
    if r.random() < .8:
        yaw, far = r.uniform(-math.pi, math.pi), r.uniform(50, 3000)
        v['to+0'], v['to+4'] = bits(real(v['pawn.Location+0']) + far * math.cos(yaw)), bits(real(v['pawn.Location+4']) + far * math.sin(yaw))
        v['self.WantedRotation+4'] = int(yaw * 65535 / 2 / math.pi + r.uniform(-2600, 2600)) & 0xFFFFFFFF


case('bot_start', 0x120B3B0, 0x120B684, 'src/core/me_path.cpp:1138', {'self': 'TdMove_BotStart', 'pawn': 'TdBotPawn', 'bot': 'TdAIController', 'world': 'WorldInfo', 'game': 'GameInfo'},
     [*BODY, F('pawn.MovementState', 'y', choices=[42, 43]), *axes('pawn.Location', -9000, 9000, far=False), *axes('to', -9000, 9000, far=False), F('pawn.bGoingForward', 'b'),
      F('self.TimeIntoAnimation', 'f', 0, 2, far=False), F('self.AnimationLength', 'f', .1, 2, far=False), F('self.bUseLegRotation', 'b'), F('self.bUsePawnRotation', 'b'),
      F('self.bDrawDebug', 'b', choices=[0]), *[F(f'self.WantedRotation+{k}', 'i', -32768, 32767) for k in (0, 4, 8)],
      *[F(f'self.{k}', 'i', **YAW) for k in ('DeltaPawnRotationYaw', 'DeltaLegRotationYaw', 'InitialPawnRotationYaw', 'InitialLegRotationYaw', 'AnimationTurnAngle')]],
     [*BODY_OUT, ('self.TimeIntoAnimation', 'f'), ('self.DeltaPawnRotationYaw', 'i'), ('self.DeltaLegRotationYaw', 'i'), ('track', 'i'),
      ('self.WantedRotation+4', 'i'), ('event.GetMoveToDestination', 'i'), ('event.UpdateLegToWorldMatrix', 'i')], title='UTdMove_BotStart::TickMove', args=['dt'], host='bot_gait', host_args=['to+0', 'to+4', 'to+8', 'dt'],
     refs={'self.PawnOwner': 'pawn', 'self.BotOwner': 'pawn', 'pawn.myController': 'bot', 'world.Game': 'game'}, globals={0x1FFBCA4: 0}, code=[(0x11FA870, 0x11FA8D0), (0x116E670, 0x116E6CE)], shape=toward,
     stubs={**BASE, 0xB822C0: Stub('GetWorldInfo', 0, lambda m, this, args: m.objects['world']), 0x11F37F0: Stub('GetMoveToDestination', 1, destination),
            0xEEDEE0: Stub('IsPaused', 0, lambda m, this, args: 0), 0x12BA830: Stub('UpdateLegToWorldMatrix', 1, tracked)}, note='the tick of TdPhysicsMove is answered, the game is not paused',
     ignored={'self.WantedRotation+0': 'nobody reads the pitch', 'self.WantedRotation+8': 'nobody reads the roll'},
     near={k: 1 for k in ('self.WantedRotation+4', 'pawn.Rotation+4', 'pawn.LegRotation', 'self.DeltaPawnRotationYaw', 'self.DeltaLegRotationYaw', 'track')})

# The second cylinder of a pawn. The source is a number, only the two casts look at it:
# 1 nobody, 2 another actor, 3 a TdPawn, 4 a guard, 5 the player.
SOURCES = {'other': 'KActor', 'plain': 'TdPawn', 'guard': 'TdBotPawn', 'faith': 'TdPlayerPawn'}


def cast(name, least):
    def answer(m, this, args):
        who = stack(m)
        return who if who >= least and who > 2 else 0
    return Stub(name, 0, answer)


for name, cls, end, where in (('should_trace', 'TdPlayerPawn', 0x12C383C, 0x12C3800), ('should_trace_guard', 'TdBotPawn', 0x12C3E53, 0x12C3E00)):
    case(name, where, end, 'src/core/actor_collision.cpp:4452', {'self': cls, 'wide': 'CylinderComponent', **SOURCES},
         [F('source', 'i', choices=[1, 2, 3, 4, 5]), F('flags', 'i', choices=[0, 1, 0x10, 0x11, 0x20DE, 0x20DF, 0x2086, 0x80]), F('self.bStationary', 'b'),
          F('self.ActorCylinderComponent', 'r:wide', choices=[0, 1, 1, 1]), F('wide.CollisionRadius', 'f', choices=[bits(45.)]), F('wide.CollisionHeight', 'f', choices=[bits(90.)]),
          F('wide.CollideActors', 'b', choices=[1]), F('wide.BlockNonZeroExtent', 'b', choices=[1])],
         [('ret', 'b')], args=['&wide', 'source', 'flags'], ret='b', host='should_trace', code=[(0xF2E070, 0xF2E095)],
         title=('ATdPawn' if cls == 'TdPlayerPawn' else 'ATdBotPawn') + '::ShouldTrace, APawn::ShouldTrace',
         stubs={0x11C3390: cast('is a TdPawn', 3), 0x1211470: cast('is a TdPlayerPawn', 5)},
         note='ours asks for the second cylinder where the trace needs it; the flags of the component are on')

# The moves that follow the physics. Each looks for the move that comes after it.
def found_name(m, this, args):
    if args[0] != 0x1100 or args[1]:
        raise BenchFailure(f'looks for the script function {args[0]:x}, {args[1]}')
    return args[0]


def asked_move(m, this, args):
    if args[0] != 0x1100:
        raise BenchFailure('another script function than SetMove')
    m.log['event.SetMove'] = m.log.get('event.SetMove', 0) + 1
    m.log['asked'] = m.uc.mem_read(args[1], 1)[0]


SET_MOVE = {0x11090D0: Stub('find a script function', 3, found_name), 0xB8E5D0: Stub('run a script function', 3, asked_move)}
SET_MOVE_NAME = {0x20555D0: 0x1100, 0x20555D4: 0}


def soft_ground(m, this, args):
    v = m.log['values']
    if v['hit']:
        m.uc.mem_write(args[0], struct.pack('<3I', 0, 0, v['hit_z']))
    return v['hit']


case('physics_move', 0x1206DF0, 0x1206F58, 'src/core/me_parkour.cpp:1799',
     {'self': 'TdPhysicsMove:TdMove_Falling', 'pawn': 'TdPlayerPawn', 'cylinder': 'CylinderComponent', 'soft': 'TdMove_SoftLanding', 'ground': 'PhysicalMaterial',
      'property': 'TdPhysicalMaterialProperty'},
     [F('dt', 'f', .001, .1, far=False), F('hit', 'i', choices=[0, 1, 1, 1]), F('hit_z', 'f', -900, 900), F('pawn.Location+8', 'f', -900, 900), F('pawn.Velocity+8', 'f', -2000, 200),
      F('cylinder.CollisionHeight', 'f', 40, 100), *[F(f'self.{k}', 'b') for k in ('bCheckForSoftLanding', 'bCheckExitToFalling', 'bCheckExitToUncontrolledFalling')],
      F('self.SoftLandingZSpeedThreshold', 'f', -1500, 0), F('self.ExitToFallingZSpeed', 'f', -1500, 0), F('pawn.EnterFallingHeight', 'f', -900, 2000),
      F('pawn.FallingUncontrolledHeight', 'f', 0, 1500), F('pawn.bIsUsingRootRotation', 'b', choices=[0, 0, 0, 1]), F('pawn.Moves[78]', 'r:soft', choices=[0, 1, 1, 1]),
      F('property.bEnableSoftLanding', 'b', choices=[1]), F('pawn.bCollideWorld', 'b')],
     [('event.SetMove', 'i'), ('asked', 'i')], title='UTdPhysicsMove::TickMove', args=['dt'], host='physics_move', host_args=['dt', 'hit', 'hit_z'],
     refs={'self.PawnOwner': 'pawn', 'pawn.CylinderComponent': 'cylinder', 'ground.PhysicalMaterialProperty': 'property'}, arrays={'pawn.Moves': 79},
     globals=SET_MOVE_NAME, stubs={**SET_MOVE, 0x11FCE10: Stub('tick of the class above', 1, count('base')), 0x11F9970: Stub('look for soft ground', 1, soft_ground),
                                   0x12069D0: Stub('is a TdMove_SoftLanding', 0, lambda m, this, args: stack(m))},
     note='the tick of TdMove and the look for soft ground are answered')


# The start of a pawn: a full second of rest in the history of her speed, and the thrust that her speed curves give.
def filled(m, this, args):
    label = next(k for k in ('ASTimeData', 'ASDistanceData') if m.objects['self'] + m.layout.fields('TdPlayerPawn')[k][0] == this)
    count_, size = args[1:3]
    assert args[0] == 0 and size == 4 and count_ <= 16
    m.log[label] = count_
    m.compare(struct.unpack('<I', m.uc.mem_read(this, 4))[0], 64)
    m.uc.mem_write(this + 4, struct.pack('<I', count_))
    return 0


def cleared(m, this, args):
    m.uc.mem_write(stack(m), bytes(stack(m, 2)))
    return 0


HISTORY = ('ASTimeData', 'ASDistanceData')
case('pawn_begin', 0x12C34E0, 0x12C35DA, 'src/core/me_player.cpp:1540', {'self': 'TdPlayerPawn'},
     [F('self.ASFilterTime', 'f', 0, 3, edges=[1]), F('self.ASPollSlots', 'i', -2, 16, far=False, edges=[10])],
     [('self.ASFilterTime', 'f'), ('self.ASPollInterval', 'f'), ('self.ASPollSlots', 'i'), *[(k, 'i') for k in HISTORY], *[(f'self.{k}[{n}]', 'f') for k in HISTORY for n in range(10)], ('event.curves', 'i')],
     title='ATdPawn::PostBeginPlay', arrays={f'self.{k}': 16 for k in HISTORY},
     stubs={0xF2DF50: Stub('APawn::PostBeginPlay', 0, lambda m, t, a: 0), 0x12C2DB0: Stub('the curves', 3, count('event.curves')), 0x40AD30: Stub('FArray::Insert', 4, filled),
            0x1311002: Stub('memset', 0, cleared)})


def insert(m, this, args):
    """FArray::Insert for the points of a curve. The list of the inverse is on the stack and starts empty."""
    index, more, size = args[:3]
    data, num, room = struct.unpack('<Iii', m.uc.mem_read(this, 12))
    if not data:
        data = m.spans_by_label['pool']
        m.compare(data, 0x14 * 128)
    m.compare(data, 0x14 * (num + more))
    tail = bytes(m.uc.mem_read(data + index * size, (num - index) * size))
    m.uc.mem_write(data + index * size, bytes(more * size) + tail)
    m.allow(data, 0x14 * (num + more))
    m.uc.mem_write(this, struct.pack('<Iii', data, num + more, num + more))
    return 0


def curve(v, r):
    """Later is faster, as in the game."""
    n = v['speed+4']
    t, s = (sorted(real(v[f'points+{20 * k + o}']) for k in range(6)) for o in (0, 4))
    for k in range(6):
        v[f'points+{20 * k}'], v[f'points+{20 * k + 4}'] = bits(t[k] + .01 * k), bits(s[k] + k)
    if n:
        v['points+0'] = r.choice([0, v['points+0']])


HEAP = 0x2056160  # any global memory: an allocator that is its own table
case('accel_curve', 0x12C2DB0, 0x12C334B, 'src/core/me_player.cpp:350', {'self': 'TdPlayerPawn'},
     [F('speed+4', 'i', choices=[2, 3, 4, 5, 6]), F('speed+12', 'i', choices=[0]), *[F(f'points+{20 * k + o}', 'f', lo, hi, far=False) for k in range(6) for o, lo, hi in ((0, 0, 5), (4, 0, 800))],
      *[F(f'points+{20 * k + 16}', 'i', choices=[0]) for k in range(6)]],
     [('accel+4', 'i'), *[(f'out+{20 * k + o}', 'f') for k in range(11) for o in (0, 4)], *[(f'out+{20 * k + 16}', 'y') for k in range(11)]],
     title='the thrust that a speed curve of ATdPawn gives', args=['&speed', '&accel', 10], host_args=[], shape=curve,
     blocks={'speed': 16, 'points': 120, 'accel': 16, 'out': 220, 'pool': 0x14 * 128}, refs={'speed+0': 'points', 'accel+0': 'out'},
     code=[(0xD4A1D0, 0xD4A368), (0xDE4980, 0xDE4A4A)], globals={0x2018708: HEAP, 0x1F78AA0: 0}, tables={HEAP: struct.pack('<4I', HEAP, 0, 0x404320, 0x404330)},
     stubs={0x40AD30: Stub('FArray::Insert', 4, insert), 0x404320: Stub('FMalloc::Realloc', 3, lambda m, t, a: a[0]), 0x404330: Stub('FMalloc::Free', 1, lambda m, t, a: 0)})

for cls, start in (('TdPawn', 0x12B3000), ('TdPlayerPawn', 0x12B4870)):
    case('taser_' + cls.lower(), start, start + 0x44, 'src/core/me_player.cpp:225', {'self': cls}, [F('self.TaserDamageLevel', 'f', -20, 130, edges=[0, 100])], [('ret', 'f')], title=f'A{cls}::vf_420',
         ret='f', host='native:GetMobilityMultiplier', host_args=[])

# The pawn that a level script means by its local pawn: that of the first controller of a player.
case('local_pawn', 0x1254F10, 0x1254F6A, 'src/core/kismet.cpp:5928', {'self': 'SeqVar_TdLocalPawn', 'man': 'TdAIController', 'player': 'TdPlayerController', 'pawn': 'TdPlayerPawn', 'guard': 'TdBotPawn'},
     [F('man.Pawn', 'r:guard'), F('player.Pawn', 'r:pawn'), F('player.bIsPlayer', 'b', choices=[1]), F('player.bDeleteMe', 'b', choices=[0]), F('man.bDeleteMe', 'b', choices=[0])], [('self.ObjValue', 'r:pawn')], title='USeqVar_TdLocalPawn::vf_16C', args=[0], host_args=[], host='local_pawn',
     refs={'man.NextController': 'player'}, empty=['player.NextController'], globals={0x1FFBCA4: 0x1000}, code=[(0xB97660, 0xB9766A), (0x11F0180, 0x11F0183)], rows=8,
     stubs={0xB82C60: Stub('UWorld::GetFirstController', 0, lambda m, t, a: m.objects['man'])})


# The moves of a pawn: 42 slots, each with the number of a class, or 0 for none. A move is told by its class and by the first slot that has it.
MOVES = 42


def a_move(m, this, args):
    kind, owner = stack(m), stack(m, 1)
    made = m.log['made'] = m.log.get('made', 0) + 1
    at = m.spans_by_label['room'] + 64 * made
    m.uc.mem_write(at, struct.pack('<II', kind, owner))
    m.compare(at + 0x3C, 4)
    return at


def room_for_moves(m, this, args):
    m.uc.mem_write(this + 4, struct.pack('<i', args[0]))
    return 0


def moves_found(m):
    slots = struct.unpack(f'<{MOVES}I', m.uc.mem_read(m.spans_by_label['slots'], 4 * MOVES))
    for n, at in enumerate(slots):
        kind, outer, *_, owner = struct.unpack('<16I', m.uc.mem_read(at, 64)) if at else (0,) * 16
        m.log[f'got+{4 * n}'] = kind * 100 + slots.index(at) if at else 0
        m.log[f'whose+{4 * n}'] = int(bool(at) and outer == owner == m.objects['self'])
    m.uc.mem_write(m.objects['self'] + 0x600, bytes(4))


case('moves_made', 0x12BDFD0, 0x12BE0E9, 'src/core/me_player.cpp:67', {'self': 'TdPlayerPawn'}, [F(f'types+{4 * n}', 'i', choices=[1, 2, 3] if n in (4, 40) else [0, 1, 2, 3]) for n in range(MOVES)],
     [(f'{k}+{4 * n}', 'i') for n in range(MOVES) for k in ('got', 'whose')], title='ATdPawn::InitMoveObjects', args=[], host_args=[],
     blocks={'types': 4 * MOVES, 'slots': 4 * MOVES, 'room': 64 * (MOVES + 1)}, lists={'self.MoveClasses': ('types', MOVES), 'self.Moves': ('slots', 0)}, scratch={'slots': 4 * MOVES, 'room': 64 * (MOVES + 1)}, readable=['slots', 'room'],
     stubs={0x1110DD0: Stub('make an object', 0, a_move), 0x12B2710: Stub('only a TdMove', 0, lambda m, this, args: stack(m)), 0x40ADC0: Stub('make room', 3, room_for_moves)},
     globals={0x20186F4: 0}, setup=lambda m: m.compare(m.objects['self'] + 0x600, 4), sample=1000, after=moves_found, ignored={'self.Moves': 'compared as `got`: the class, and the first slot with the same move'})
