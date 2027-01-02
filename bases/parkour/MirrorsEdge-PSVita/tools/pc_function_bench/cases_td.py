"""The Td* natives of the pawns, the controllers, the volumes and the path nodes. Addresses, field names and thresholds only."""
import math
import struct
import unicorn.x86_const as ux
from bench import Case, F, bits, real
import contacts
from pcfn import BenchFailure, Stub

CASES = []
VECTOR = 'Core.Object.Vector'
XYZ = (0, 4, 8)


def case(*a, **k):
    CASES.append(Case(*a, **k))


def axes(key, lo, hi, **k):
    return [F(f'{key}+{n}', 'f', lo, hi, **k) for n in XYZ]


def out3(key):
    return [(f'{key}+{n}', 'f') for n in XYZ]


def label(m, at):
    return next((k for k, v in m.objects.items() if v == at), None)


def is_a(name, *labels):
    """The engine asks if an object is of a class: yes for the objects of these labels."""
    def answer(m, this, args):
        at, = struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4, 4))
        return at if at in [m.objects[x] for x in labels] else 0
    return Stub(f'is a {name}', 0, answer)


# The steps of a ladder and of a pipe.
STEP = (0x12AB3B0, 0x12AB49C)  # ATdLadderVolume::GetLadderLocation
LAST = (0x12AA0E0, 0x12AA10F)
LADDER = [F('self.LadderType', 'y', 0, 2), *axes('self.WallNormal', -1, 1, far=False), *axes('self.MoveDirection', -1, 1, far=False),
          *[F(f'self.{k}', 'f', -60, 60, far=False) for k in ('XYOffsetPipe', 'ZOffsetPipe', 'XYOffsetLadder', 'ZOffsetLadder')]]


def ladder(name, pc, end, line, count, inputs, outputs, title, ret, **k):
    def climbs(v, r):
        """Steps of one length, as the editor lays them."""
        z, step = r.uniform(-3000, 3000), r.choice([16., 25., 40.])
        for i in range(count):
            v[f'self.PawnLadderLocations[{i}]+8'] = bits(z + i * step)
        if 'z' in v and r.random() < .9:
            v['z'] = bits(z + r.uniform(-1.5, count + .5) * step)

    case(name, pc, end, f'src/core/me_ladder.cpp:{line}', {'self': 'TdLadderVolume'},
         [*LADDER, *[f for i in range(count) for f in axes(f'self.PawnLadderLocations[{i}]', -3000, 3000, far=False)], *inputs], outputs,
         title='ATdLadderVolume::' + title, ret=ret, arrays={'self.PawnLadderLocations': count}, elements={'self.PawnLadderLocations': VECTOR},
         host='native:' + title.split(' ')[0], shape=climbs, **k)


ladder('ladder_location', *STEP, 42, 6, [F('index', 'i', -2, 8)], out3('ret'), 'GetLadderLocation', None, args=['&ret', 'index'], host_args=['index'],
       blocks={'ret': 12})
for n in (2, 6):
    ladder(f'ladder_last_{n}', *LAST, 32, n, [], [('ret', 'i')], f'GetLastStep ({n} steps)', 'i')
Z = [F('z', 'f', -3000, 3000)]
ladder('ladder_closest', 0x12A9FE0, 0x12AA073, 48, 6, Z, [('ret', 'i')], 'GetClosestStep', 'i', args=['z'], code=[STEP])
ladder('ladder_up', 0x12AA080, 0x12AA0D5, 78, 6, Z, [('ret', 'i')], 'GetClosestStepUp', 'i', args=['z'], code=[STEP])
for n in (2, 6):
    ladder(f'ladder_down_{n}', 0x12A88D0, 0x12A891E, 82, n, Z, [('ret', 'i')], f'GetClosestStepDown ({n} steps)', 'i', args=['z'], code=[STEP, LAST])

# The curve of a beam, a ledge or a zip line.
POINTS = [f for k in ('Start', 'Middle', 'End') for f in axes(f'self.{k}', -3000, 3000, far=False)]
case('spline_slope', 0x12A9580, 0x12A973D, 'src/core/me_parkour.cpp:937', {'self': 'TdZiplineVolume'}, [*POINTS, F('t', 'f', 0, 1)], out3('ret'),
     title='ATdMovementVolume::GetSlopeOnSpline', args=['&ret', 't'], host_args=['t'], blocks={'ret': 12}, host='native:GetSlopeOnSpline',
     near={f'ret+{n}': 2.4e-7 for n in XYZ})


def curve(v, r):
    """The samples of a real curve, and a place near it."""
    n = 9
    p = [[r.uniform(-1500, 1500) for _ in range(3)] for _ in range(3)]
    if r.random() < .5:
        p[1] = [(a + b) / 2 for a, b in zip(p[0], p[2])]
    for i in range(n):
        t = i / (n - 1)
        for k in range(3):
            v[f'self.SplineLocations[{i}]+{4 * k}'] = bits((1 - t) ** 2 * p[0][k] + 2 * t * (1 - t) * p[1][k] + t * t * p[2][k])
    if r.random() < .9:
        i = r.randrange(n)
        for k in range(3):
            v[f'at+{4 * k}'] = bits(real(v[f'self.SplineLocations[{i}]+{4 * k}']) + r.uniform(-150, 150))


case('spline_closest', 0x12A9740, 0x12A9F0B, 'src/core/me_parkour.cpp:39', {'self': 'TdBalanceWalkVolume'},
     [*axes('at', -3000, 3000, far=False), F('hint', 'i', -1, 7, far=False), F('self.NumSplineSegments', 'i', choices=[8]),
      *[f for i in range(9) for f in axes(f'self.SplineLocations[{i}]', -3000, 3000, far=False)]],
     [*out3('point'), ('param', 'f')], title='ATdMovementVolume::FindClosestPointOnDSpline', args=['at+0', 'at+4', 'at+8', '&point', '&param', 'hint'],
     blocks={'point': 12, 'param': 4}, arrays={'self.SplineLocations': 9}, elements={'self.SplineLocations': VECTOR}, shape=curve, host='spline_closest', host_args=[])

# Small ones of the pawns.
ARMOR = [f'Armor{a}{b}' for a in ('Bullets', 'Melee') for b in ('Head', 'Body', 'Legs')]
for name, pc, end, cls in (('armor_player', 0x12B25C0, 0x12B26BC, 'TdPlayerPawn'),):
    case(name, pc, end, 'src/core/me_player.cpp:208', {'self': cls},
         [F('level', 'i', -1, 3), *[F(f'self.{k}Settings+{n}', 'f', 0, 5) for k in ARMOR for n in XYZ], *[F(f'self.{k}', 'f', 0, 5) for k in ARMOR]],
         [(f'self.{k}', 'f') for k in ARMOR], title='ATdPawn::SetArmorDifficultyLevel', args=['level'], host='native:SetArmorDifficultyLevel')
MOVES = {f'move{i}': 'TdMove:TdMove_Walking' for i in range(3)}
case('one_shot_penalty_sniper', 0x12BA900, 0x12BA914, 'src/core/me_ai.cpp:364', {'self': 'TdPlayerPawn', **MOVES},
     [F('self.MovementState', 'y', 0, 2), *[F(f'{k}.AiAimOneShotPenalty', 'f', 0, 5) for k in MOVES]], [('ret', 'f')],
     title='ATdPawn::GetAIAimingOneShotPenaltySniper', ret='f', host='native:GetAIAimingOneShotPenaltySniper', arrays={'self.Moves': 3},
     refs={f'self.Moves[{i}]': k for i, k in enumerate(MOVES)})
RANGE = [F(f'self.{k}', 'b') for k in ('bUseTemporaryCombatRange', 'bForceCombatRange_Preferred', 'bChaseAI')]
case('min_combat_distance', 0x1236DC0, 0x1236E4D, 'src/core/me_player.cpp:1225', {'self': 'TdBotPawn', 'weapon': 'TdWeapon'},
     [*RANGE, *[F(f'self.{k}', 'f', 0, 4000) for k in ('TemporaryCombatRange', 'ForcedCombatRange_Preferred')], F('self.Weapon', 'r:weapon', choices=[0, 1, 1, 1]),
      F('self.MyWeapon', 'r:weapon', choices=[0, 1, 1, 1]), *[F(f'weapon.{k}', 'f', 0, 4000) for k in ('CombatRange_Min', 'CombatRange_Preferred', 'CombatRange_Preferred_CHASE')]],
     [('ret', 'f')], title='ATdBotPawn::GetMinCombatDistance', ret='f', host='native:GetMinCombatDistance',
     code=[(0x1236890, 0x12368E9), (0x120C3B0, 0x120C3B7), (0x120C8C0, 0x120C8EC)], refs={'weapon.Owner': 'self'}, stubs={0x11F3660: is_a('TdBotPawn', 'self')},
     shape=lambda v, r: v.update({'self.MyWeapon': v['self.Weapon']}),
     note='Weapon and MyWeapon hold the same weapon, as the scripts keep them')
AREAS = ('self', 'one', 'two')
case('grenade_area', 0x124A0A0, 0x124A1F6, 'src/core/me_ai.cpp:683', {'self': 'TdGrenadeTargetArea', 'one': 'TdGrenadeTargetArea', 'two': 'TdGrenadeTargetArea', 'pawn': 'TdPlayerPawn'},
     [F('self.bForceAIThrow', 'b', choices=[0, 0, 1]), *axes('pawn.Location', -900, 900),
      *[f for a in AREAS for f in (F(f'{a}.bUsedAsTrigger', 'b', choices=[0, 1, 1]), F(f'{a}.Radius', 'f', 0, 900), F(f'{a}.Height', 'f', 0, 900), *axes(f'{a}.Location', -900, 900))],
      F('self.TriggerAreas[1]', 'r:two')], [('ret', 'b')], title='ATdGrenadeTargetArea::IsPawnInArea', args=['&pawn'], ret='b', host='native:IsPawnInArea',
     arrays={'self.TriggerAreas': 2}, refs={'self.TriggerAreas[0]': 'one'})
case('path_limits', 0x122EC40, 0x122ECF0, 'src/core/me_navigation.cpp:453', {'self': 'TdPathLimits'},
     [*axes('at', -900, 900), *axes('self.Location', -900, 900), F('self.LimitRadius', 'f', -10, 900), F('self.LimitHeight', 'f', -10, 900), F('self.VolumeLimit', 'r:self', choices=[0])], [('ret', 'b')],
     title='ATdPathLimits::Contains', args=['at+0', 'at+4', 'at+8'], ret='b', refs={}, readable=(), host='native:Contains',
     globals={}, stubs={}, note='the limit has no volume')


def stack(m, n=0):
    return struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4 + 4 * n, 4))[0]


SINES = {0x2028088: struct.pack('<16384f', *(math.sin(i * 2. * math.pi / 16384) for i in range(16384)))}  # as in cases.py
CHILD = 'Engine.AnimNodeBlendBase.AnimBlendChild'
CURVE = 'Core.Object.InterpCurvePointFloat'
TURN = [F(f'self.Rotation+{n}', 'i', -32768, 32767) for n in XYZ]
MATRIX = (0x4A0D70, 0x4A0F10)  # FRotationMatrix

# The nine kinds of custom animation, each with its node for either view.
SLOTS = [('CustomCannedNode1p', 'CustomCannedNode3p'), ('CustomCannedUpperBodyNode1p', 'CustomCannedUpperBodyNode3p'), ('CustomFullBodyNode1p', 'CustomFullBodyNode3p'),
         ('CustomFullBodyDirNode1p', 'CustomFullBodyDirNode3p'), ('CustomUpperBodyNode1p', 'CustomUpperBodyNode3p'), ('CustomLowerBodyNode1p', 'CustomLowerBodyNode3p'),
         ('CustomCameraNode',), ('CustomWeaponNode1p', 'CustomWeaponNode3p'), ('CustomFaceNode',)]
NODES = {f'n{i}': name for i, name in enumerate(n for pair in SLOTS for n in pair)}
CLIPS = {n: 's' + n[1:] for n in NODES}


def notified(m, this, args):
    m.log['event.OnAnimationStopped'] = m.log.get('event.OnAnimationStopped', 0) + 1


case('stop_all_animations', 0x12B2370, 0x12B2425, 'src/core/me_player.cpp:762',
     {'self': 'TdPlayerPawn', 'move': 'TdMove', **{n: 'TdAnimNodeSlot' for n in NODES}, **{s: 'AnimNodeSequence' for s in CLIPS.values()}},
     [F('blend', 'f', 0, 1), *[F(f'self.{name}', f'r:{n}', choices=[0, 1, 1, 1]) for n, name in NODES.items()], F('self.MovementState', 'y', choices=[0]),
      F('move.CurrentCustomAnimName', 'i', 1, 3, far=False), F('move.CurrentCustomAnimName+4', 'i', choices=[0]),
      *[F(f'{s}.AnimSeqName', 'i', 1, 3, far=False) for s in CLIPS.values()], *[F(f'{s}.AnimSeqName+4', 'i', choices=[0]) for s in CLIPS.values()],
      *[F(f'{n}.bIsPlayingCustomAnim', 'b') for n in NODES], *[F(f'{n}.Children[{k}].Weight', 'f', 0, 1) for n in NODES for k in (0, 1)],
      *[F(f'{n}.BlendTimeToGo', 'f', 0, 1) for n in NODES], *[F(f'{n}.TargetChildIndex', 'i', choices=[0, 1]) for n in NODES],
      *[F(f'{n}.CustomChildIndex', 'i', choices=[0, 1, 1, 1]) for n in NODES]],
     [(f'{n}.bIsPlayingCustomAnim', 'b') for n in NODES] + [(f'{n}.Children[{k}].Weight', 'f') for n in NODES for k in (0, 1)]
     + [(f'{n}.TargetWeight[{k}]', 'f') for n in NODES for k in (0, 1)] + [(f'{n}.BlendTimeToGo', 'f') for n in NODES]
     + [(f'{n}.TargetChildIndex', 'i') for n in NODES] + [('event.OnAnimationStopped', 'i')],
     title='ATdPawn::StopAllCustomAnimations', args=['blend'], host='native:StopAllCustomAnimations',
     arrays={'self.Moves': 1, **{f'{n}.Children': 2 for n in NODES}, **{f'{n}.TargetWeight': 2 for n in NODES}}, elements={f'{n}.Children': CHILD for n in NODES},
     refs={'self.Moves[0]': 'move', **{f'{n}.Children[1].Anim': s for n, s in CLIPS.items()}},
     code=[(0x12BAB30, 0x12BAD9E), (0xCF3180, 0xCF31A5), (0xCF3270, 0xCF3293), (0xCEFF80, 0xCF0036)],
     stubs={0x12B0600: Stub('OnAnimationStopped', 1, notified), 0xCF0580: Stub('cast', 0, lambda m, this, args: stack(m))})


def slot_choice(v, r):
    v['kind'] = r.randrange(9) if r.random() < .95 else 9


case('blend_out_time', 0x12B2200, 0x12B234B, 'src/core/me_parkour.cpp:329', {'self': 'TdPlayerPawn', **{n: 'TdAnimNodeSlot' for n in NODES}},
     [F('kind', 'y', 0, 9), F('time', 'f', 0, 2), *[F(f'{n}.PendingBlendOutTime', 'f', 0, 2) for n in NODES]], [(f'{n}.PendingBlendOutTime', 'f') for n in NODES],
     title='ATdPawn::SetCustomAnimsBlendOutTime', args=['kind', 'time'], host='native:SetCustomAnimsBlendOutTime', refs={f'self.{name}': n for n, name in NODES.items()},
     code=[(0x120DEB0, 0x120DEC1)], shape=slot_choice)

def turned_back(m, this, args):
    """The inverse of a pure turn is its transpose."""
    a = struct.unpack('<16I', m.uc.mem_read(this, 64))
    m.uc.mem_write(args[0], struct.pack('<16I', *(a[4 * k + i] for i in range(4) for k in range(4))))
    return args[0]


PLACES = [F(f'{n}.Translation+{k}', 'f', -40, 40) for n in ('first', 'third') for k in (0, 4)]
case('offset_mesh', 0x12BA050, 0x12BA23A, 'src/core/me_parkour.cpp:255', {'self': 'TdPlayerPawn', 'first': 'TdSkeletalMeshComponent', 'third': 'TdSkeletalMeshComponent'},
     [*axes('by', -40, 40, far=False), F('world', 'b'), *TURN, F('self.Mesh1p', 'r:first'), F('self.Mesh3p', 'r:third'), *PLACES], [(f.key, 'f') for f in PLACES],
     title='ATdPawn::OffsetMeshXY', args=['by+0', 'by+4', 'by+8', 'world'], host='native:OffsetMeshXY', code=[MATRIX], tables=SINES, stubs={0x44A940: Stub('FMatrix::Inverse', 1, turned_back)},
     near={f.key: 3e-5 for f in PLACES}, note='the inverse of a turn is answered by its transpose')


def floor(m, this, args):
    """The floor of the C library: the number is on the stack, as a double."""
    return math.floor(struct.unpack('<d', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4, 8))[0])


def rising(v, r):
    if 9e-5 < math.hypot(real(v['forward']), real(v['strafe'])) < 1.1e-4:
        v['strafe'] = 0  # the edge where the stick counts as still: the last bit of the turn decides
    for name in ('Light', 'Heavy'):
        at = 0.
        for i in range(3):
            v[f'self.AccelCurve_{name}Weapon[{i}].InVal'] = bits(at)
            at = real(bits(at + r.uniform(50, 500)))


CURVES = ('AccelCurve_LightWeapon', 'AccelCurve_HeavyWeapon')
case('sprint_acceleration', 0x12BD920, 0x12BDFCE, 'src/core/me_player.cpp:393', {'self': 'TdPlayerPawn', 'weapon': 'TdWeapon', 'volume': 'PhysicsVolume'},
     [F('forward', 'f', -1, 1), F('strafe', 'f', -1, 1), F('turn', 'i', -9000, 9000, far=False), F('dt', 'f', .01, .1, far=False), *axes('self.Velocity', -900, 900, far=False), *TURN,
      F('self.Physics', 'y', 1, 2), F('self.MyWeapon', 'r:weapon'), F('weapon.WeaponType', 'y', 0, 2), F('volume.GroundFriction', 'f', 0, 12),
      *[F(f'self.{k}', 'f', lo, hi, far=False) for k, lo, hi in (('SpeedMaxBaseVelocity', 100, 500), ('SpeedSprintVelocityAccelerationFactor', 1, 60), ('SpeedTurnDecelerationFactor', 0, 9))],
      F('self.SpeedSprintEnergy', 'f', 0, 300), *[F(f'self.{c}[{i}].InVal', 'f', 0, 900, far=False) for c in CURVES for i in range(3)],
      *[F(f'self.{c}[{i}].OutVal', 'f', -100, 1200, far=False) for c in CURVES for i in range(3)], *[F(f'self.{c}[{i}].InterpMode', 'y', choices=[0]) for c in CURVES for i in range(3)]],
     out3('ret') + [('self.SpeedSprintEnergy', 'f')], title='ATdPawn::GetSprintAcceleration', args=['&ret', 'forward', 'strafe', 'turn', 'dt'], blocks={'ret': 12},
     host='native:GetSprintAcceleration', host_args=['forward', 'strafe', 'turn', 'dt'], arrays={f'self.{c}': 3 for c in CURVES}, elements={f'self.{c}': CURVE for c in CURVES},
     refs={'self.PhysicsVolume': 'volume'}, code=[MATRIX, (0xD4A1D0, 0xD4A650)], tables=SINES, stubs={0x131172C: Stub('floor', 0, floor, 'f')}, shape=rising,
     near={k: .105 for k, _ in out3('ret')}, note='the answer goes by steps of a tenth: a last bit can turn into one step')


def eyes(m, this, args):
    for at, field in zip(args, ('Location', 'Rotation')):
        for n in XYZ:
            m.uc.mem_write(at + n, struct.pack('<I', m.log['values'][f'eye.{field}+{n}']))


SCORE = [(0x11C2DC0, 0x11C2FA2), (0x1172060, 0x1172120), MATRIX]
ENEMIES = ('one', 'two', 'three')
for name, pc, end, title, who in (('aim_target', 0x11C2FB0, 0x11C3094, 'GetAATarget', 'eye'), ('melee_target', 0x11C30A0, 0x11C314A, 'GetMeleeTarget', 'pawn')):
    case(name, pc, end, 'src/core/me_player.cpp:1158', {'self': 'TdPlayerController', 'pawn': 'TdPlayerPawn', 'eye': 'TdPlayerPawn', **{e: 'TdBotPawn' for e in ENEMIES}},
         [F('range', 'f', 1, 900, far=False), *axes(f'{who}.Location', -900, 900), *[F(f'{who}.Rotation+{n}', 'i', -32768, 32767) for n in XYZ],
          *[f for i, e in enumerate(ENEMIES) for f in (*axes(f'{e}.Location', -900, 900), F(f'self.LocalEnemies[{i}].Enemy', f'r:{e}', choices=[0, 1, 1, 1, 1]), F(f'self.LocalEnemies[{i}].bVisible', 'b', choices=[0, 1, 1, 1]))],
          *[F(f'{k}.bDeleteMe', 'b', choices=[0]) for k in (*ENEMIES, 'pawn')],
          *([F('self.PlayerCamera', 'r:eye', choices=[0])] + [F(f'self.{k}+{n}', t, choices=[0]) for k, t in (('Location', 'f'), ('Rotation', 'i')) for n in XYZ] if who == 'eye' else [])],
         [(f'ret={e}', 'b') for e in ENEMIES], title=f'ATdPlayerController::{title}', args=['range'], ret='i', host=f'native:{title}', arrays={'self.LocalEnemies': 3},
         elements={'self.LocalEnemies': 'TdGame.TdPlayerController.LocalEnemy'}, refs={'self.Pawn': 'pawn', 'self.ViewTarget': 'eye'}, code=SCORE, tables=SINES,
         stubs={0x5D94F0: Stub('GetPlayerViewPoint', 2, eyes)} if who == 'eye' else {})


def box(m, this, args):
    """The box and its place are kept, the case says if it meets something."""
    for n in XYZ:
        m.log[f'trace.start+{n}'], = struct.unpack('<I', m.uc.mem_read(args[1] + n, 4))
        m.log[f'trace.extent+{n}'], = struct.unpack('<I', m.uc.mem_read(args[2] + n, 4))
    return m.log['values']['hit']


case('can_drop_weapon', 0x12BADD0, 0x12BAF7F, 'src/core/me_sp01.cpp:341', {'self': 'TdBotPawn'}, [*axes('self.Location', -9000, 9000), *TURN, F('hit', 'b')],
     [('ret', 'b'), *out3('trace.start'), *out3('trace.extent')], title='ATdPawn::CanDropWeapon', ret='b', code=[MATRIX], tables=SINES, globals={0x1FFBCA4: 0},
     stubs={0xC13B00: Stub('a box against the world', 4, box)}, near={k: 2e-3 for k, _ in out3('trace.start')}, note='our matrix of a turn multiplies in another order')

# What a link with a move costs. The set-up is that of the common link in cases.py.
import cases as links  # noqa: E402  it is complete when it loads this file


def runs(v, r):
    """Short runs and sharp turns before the link."""
    links.ways(v, r)
    v['spec.CostForHeightDiff'] = 0  # another lane repairs it, 25f523bc
    for a, b in (('from', 'before'), ('before', 'far')):
        for k in (0, 4):
            v[f'{b}.Location+{k}'] = bits(real(v[f'{a}.Location+{k}']) + r.uniform(-420, 420))


MOVES_COST = [F('before.previousPath', 'r:far', choices=[0, 1, 1, 1]), F('spec.WalkToNodeCost', 'i', 0, 2000, far=False), *axes('far.Location', -3000, 3000)]
for name, cls, node, pc, end, title in (('path_cost_move', 'TdMoveReachSpec', 'TdMoveNode', 0x12433B0, 0x12435DD, 'UTdMoveReachSpec::GetDefaultCostFor'),
                                        ('path_cost_grab', 'TdReachSpec_GrabHeave', 'TdMoveNode', 0x12433B0, 0x12435DD, 'UTdMoveReachSpec::GetDefaultCostFor, a grab'),
                                        ('path_cost_vault', 'TdReachSpec_Vault', 'TdMoveNode_Vault', 0x1244410, 0x1244457, 'UTdReachSpec_Vault::GetDefaultCostFor')):
    vault = node == 'TdMoveNode_Vault'
    case(name, pc, end, 'src/core/me_path.cpp:167', {**links.ROUTE, 'spec': cls, 'to': node, 'far': 'NavigationPoint'},
         [F(x.key, x.kind, choices=[0]) if x.key == 'to.bBlocked' else x for x in links.OPEN] + links.OWN_COST + MOVES_COST + ([F('spec.bHighVault', 'b'), F('to.iHighVaultCost', 'i', 0, 900, far=False), F('to.iVaultOntoCost', 'i', 0, 900, far=False)] if vault else []),
         [('ret', 'i')], title=title, host='path_cost', this='spec', args=['&pawn'], host_args=[], ret='i', refs=links.ROUTE_REFS,
         code=[(0x1242770, 0x1242AB5), (0xF9F910, 0xF9FAED), (0x11E7C00, 0x11E7C9B), *([(0x12433B0, 0x12435DD)] if vault else [])],
         stubs={**links.ROUTE_CASTS, 0x1240420: is_a('TdReachSpec_GrabHeave', *(['spec'] if cls.endswith('GrabHeave') else [])), 0x1243290: is_a('TdMoveNode_Vault', 'to')}, shape=runs)

# The links of the engine between two covers. They ask for a move of the pawn, and for nobody else on the two nodes.
KNOWS = [*[F(f'pawn.{k}', 'b') for k in ('bCanCoverSlip', 'bCanMantle', 'bCanClimbCeilings')], F('pawn.bCanWalk', 'b', choices=[1])]
HOLDS = [F(f'{at}.AnchoredPawn', f'r:{who}') for at, who in (('from', 'pawn'), ('to', 'other'))]
for name, cls, pc, end in (('path_cost_slot', 'SlotToSlotReachSpec', 0xF9FE10, 0xF9FE55), ('path_cost_swat', 'SwatTurnReachSpec', 0xF9FEC0, 0xF9FEEA),
                           ('path_cost_slip', 'CoverSlipReachSpec', 0xF9FEF0, 0xF9FF2A), ('path_cost_mantle', 'MantleReachSpec', 0xF9FE60, 0xF9FEBE),
                           ('path_cost_ceiling', 'FloorToCeilingReachSpec', 0xF9FF70, 0xF9FFB7), ('path_cost_wall', 'WallTransReachSpec', 0xF9FF30, 0xF9FF62)):
    case(name, pc, end, 'src/core/me_path.cpp:forced_cost', {**links.ROUTE, 'spec': cls, 'to': 'CoverSlotMarker', 'other': 'TdBotPawn'},
         links.OPEN + KNOWS + HOLDS + [F('to.bSpecialForced', 'b'), F('spec.reachFlags', 'i', choices=[0, 1, 8]), F('spec.Distance', 'i', 50, 3000, far=False), F('to.Cost', 'i', 0, 900, far=False)],
         [('ret', 'i')], title=f'U{cls}::CostFor', host='path_cost', this='spec', args=['&pawn'], host_args=[], ret='i', refs=links.ROUTE_REFS,
         code=[(0xF9F910, 0xF9FAED)], stubs={**links.ROUTE_CASTS, 0xF9F8B0: Stub('SpecialCost of the scripts', 2, links.zero)})


# What the scripts ask of a policeman.
case('is_moving', 0x11E7E70, 0x11E7E96, 'src/core/me_sp01.cpp:219', {'self': 'TdAIController', 'pawn': 'TdBotPawn'},
     [F('pawn.CurrentWalkingState', 'y', 0, 4), F('pawn.MovementState', 'y', 0, 60)], [('ret', 'b')], title='ATdAIController::IsMoving', ret='b', host='native:IsMoving', refs={'self.myPawn': 'pawn'})
case('ignores_move_input', 0x1232FD0, 0x1232FDD, 'src/core/me_sp01.cpp:228', {'self': 'TdBotPawn'}, [F('self.bAIIgnoreMoveInput', 'b')], [('ret', 'b')],
     title='ATdBotPawn::GetIgnoreMoveInput', ret='b', host='native:GetIgnoreMoveInput')
case('in_melee_state', 0x120CFA0, 0x120CFAD, 'src/core/me_sp01.cpp:213', {'self': 'TdAIAnimationController'}, [F('self.AnimationState', 'y', 0, 5)], [('ret', 'b')],
     title='ATdAIAnimationController::IsInMeleeState', ret='b', host='native:IsInMeleeState')
case('riot_is_wide', 0x11EAF30, 0x11EAF4B, 'src/core/me_sp01.cpp:242', {'self': 'TdAI_Riot', 'man': 'TdBotPawn'}, [F(f'self.Clients[{i}]', 'r:man') for i in range(5)], [('ret', 'b')],
     title='ATdAI_Riot::IsWide', ret='b', host='native:IsWide', arrays={'self.Clients': 5})


# The point that a sniper aims at.
def says(name, count, at=0):
    """A script that returns a vector: the case gives it. `at` is the argument that names the place of the answer."""
    def answer(m, this, args):
        for n in XYZ:
            m.uc.mem_write(args[at] + n, struct.pack('<I', m.log['values'][f'say.{name}+{n}']))
        return args[at]
    return Stub(name, count, answer)


def drawn(m, this, args):
    """rand() of the C library, from the seed of the case."""
    state = m.log.setdefault('state', m.log['values']['seed']) * 214013 + 2531011 & 0xFFFFFFFF
    m.log['state'] = state
    return state >> 16 & 0x7FFF


def squared(m, this, args):
    """pow(x, 2): the number is still where the PC function kept it."""
    return struct.unpack('<f', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 0x24, 4))[0] ** 2


def sniper(v, r):
    v['bot.TriggerBotAccuracy'] = bits(1.) if r.random() < .3 else v['bot.TriggerBotAccuracy']
    if r.random() < .5:  # the place where the point ends, near or far
        near = r.choice([3., 30., 300.])
        for n in XYZ:
            v[f'self.CurrentAimPoint+{n}'] = bits(real(v[f'say.GetBoneLocation+{n}']) + r.uniform(-near, near))
    if r.random() < .5:
        for n in XYZ:
            v[f'self.BlindPosAdjustment+{n}'] = bits(r.uniform(-150, 150))
    if not v.get('bot.Enemy', 1):
        v['self.AimbotState'] = 1 if v['self.AimbotState'] == 0 else v['self.AimbotState']


SNIPER = {'self': 'TdAimBotSniper', 'bot': 'TdAI_Sniper', 'enemy': 'TdPlayerPawn', 'mesh': 'TdSkeletalMeshComponent', 'area': 'TdExplosiveTargetArea', 'barrel': 'TdPlayerPawn', 'node': 'PathNode', **MOVES}
SAID = [*axes('say.GetWeaponStartTraceLocation', -4000, 4000, far=False), *axes('say.GetBoneLocation', -4000, 4000, far=False)]
FACING = [F(f'enemy.Rotation+{n}', 'i', -32768, 32767) for n in XYZ]
WALK = [F('self.RandomWalkPosition', 'f', -1, 1, far=False), F('self.RandomWalkTarget', 'f', -1, 1, far=False)]
FAR = [F('bot.EnemyDistance', 'f', 0, 4000), F('self.DistanceToLaserPoint', 'f', 0, 4000)]
BLIND = [*axes('self.BlindPosBase', -4000, 4000, far=False), *axes('self.BlindPosAdjustment', -300, 300, far=False)]
NODE = [F('bot.WhenPlayerNotVisibleAimAtThisPoint', 'r:node', choices=[0, 0, 1]), *axes('node.Location', -4000, 4000, far=False)]
FIELDS = [F('bot.AlternativeTargetArea', 'r:area', choices=[0, 0, 0, 1]), F('bot.AlternativeTarget', 'r:barrel'), *axes('area.Location', -4000, 4000, far=False),
          *axes('barrel.Location', -4000, 4000, far=False), *axes('area.OffsetFromTargetActorsPivot', -90, 90, far=False)]
MUZZLE = {0x12520F0: says('GetWeaponStartTraceLocation', 1), 0xD1A9D0: says('GetBoneLocation', 4)}
TURNED = (0x1172060, 0x1172120)
SNIPED = dict(outer={'self': 'bot'}, refs={'enemy.Mesh3p': 'mesh', **{f'enemy.Moves[{i}]': k for i, k in enumerate(MOVES)}}, arrays={'enemy.Moves': 3})
case('sniper_reset', 0x1252070, 0x1252095, 'src/core/me_ai.cpp:494', {'self': 'TdAimBotSniper'},
     [F('self.OverriddenImprovementRate', 'f', -1, 1), F('self.bPullTrigger', 'b'), F('self.HeadShotAdjustment', 'f', 0, 30), F('self.CalibrateTime', 'f', 0, 3)],
     [('self.bPullTrigger', 'b'), ('self.HeadShotAdjustment', 'f'), ('self.CalibrateTime', 'f')], title='UTdAimBotSniper::ResetAiming', host='native:ResetAiming')
case('sniper_target', 0x1253170, 0x125325E, 'src/core/me_ai.cpp:480', SNIPER, [*SAID[3:], *FIELDS], out3('ret'), title='UTdAimBotSniper::GetTargetPos', args=['&ret', '&enemy'],
     host='native:GetTargetPos', host_args=['&enemy'], blocks={'ret': 12}, readable=['ret'], stubs={0xD1A9D0: MUZZLE[0xD1A9D0]}, globals={0x2056440: 0x1000, 0x2056444: 0}, **SNIPED)
case('sniper_blind_point', 0x1252B50, 0x1253125, 'src/core/me_ai.cpp:527', SNIPER,
     [F('dt', 'f', .01, .1, far=False), *SAID[:3], *FACING, *WALK, *FAR, *BLIND, *NODE, F('bot.Enemy', 'r:enemy', choices=[0, 1, 1, 1])],
     [*out3('self.BlindPos'), *out3('self.BlindPosAdjustment'), ('self.RandomWalkTarget', 'f')], title='UTdAimBotSniper::UpdateBlindPos', args=['dt'], host='native:UpdateBlindPos', stubs={0x12520F0: MUZZLE[0x12520F0]}, near={k: 5e-4 for k in (*[f'self.BlindPos+{n}' for n in XYZ], *[f'self.BlindPosAdjustment+{n}' for n in XYZ])},
     code=[TURNED, MATRIX], tables=SINES, **SNIPED)
case('sniper_tick', 0x12539A0, 0x1254B70, 'src/core/me_ai.cpp:597', SNIPER,
     [F('dt', 'f', .01, .1, far=False), F('seed', 'i', 0, 1 << 30, far=False), F('self.AimbotState', 'y', 0, 2, far=False), F('bot.EnemyVisible', 'b'), F('bot.Enemy', 'r:enemy', choices=[0, 1, 1, 1, 1, 1, 1, 1]),
      *SAID, *FACING, *WALK, *FAR, *BLIND, *NODE, *FIELDS, *[F(f'area.Rotation+{n}', 'i', -32768, 32767) for n in XYZ], *axes('enemy.Location', -4000, 4000, far=False), *axes('bot.LastActuallySeenLocation', -4000, 4000, far=False),
      *axes('self.CurrentAimPoint', -6000, 6000, far=False), F('self.OverriddenImprovementRate', 'f', choices=[0, 0, bits(1.5)]), F('self.EnemyInvisibleTime', 'f', 0, 3), F('bot.LoseTargetTime', 'f', 0, 3),
      F('self.CalibrateTime', 'f', 0, 3, far=False), F('bot.TimeToCalibrate', 'f', .5, 3, far=False), F('bot.TimeToCalibrateOnObjectFactor', 'f', .2, 3, far=False), F('bot.TriggerBotAccuracy', 'f', 0, .9, far=False),
      F('self.CheckPullTriggerTime', 'f', 0, .4, far=False), F('bot.RandomWalkSpeed', 'f', 0, 3, far=False), F('bot.HomingInOnTargetSpeed', 'f', 0, 900, far=False), F('bot.AimOffset', 'f', 0, 300), F('self.HeadShotAdjustment', 'f', 0, 30),
      F('self.bPullTrigger', 'b'), F('enemy.MovementState', 'y', 0, 2, far=False), *[F(f'{k}.{n}', 'f', 0, 2, choices=c) for k in MOVES for n, c in (('AiAimOneShotPenalty', [0, 0, bits(.5)]), ('AiAimPenalty', None))]],
     [('self.AimbotState', 'y'), ('self.bPullTrigger', 'b'), *[(f'self.{k}', 'f') for k in ('EnemyInvisibleTime', 'RandomWalkTarget', 'RandomWalkPosition', 'CalibrateTime', 'HeadShotAdjustment', 'CheckPullTriggerTime')],
      *[o for k in ('CurrentAimPoint', 'BlindPos', 'BlindPosBase', 'BlindPosAdjustment') for o in out3(f'self.{k}')], *[(f'self.CurrentRot+{n}', 'i') for n in XYZ]],
     title='UTdAimBotSniper::Tick', args=['dt'], host='native:Tick',
     code=[(0x1252980, 0x1252A9F), (0x1252AA0, 0x1252B41), (0x1252B50, 0x1253125), (0x1253170, 0x125325E), (0x1252070, 0x1252095), (0x116E670, 0x116E6D8), (0xEEDC30, 0xEEDC93), (0x12BA8B0, 0x12BA8CA), (0x12BA900, 0x12BA914), TURNED, MATRIX],
     stubs={**MUZZLE, 0x1311720: Stub('pow(x, 2)', 0, squared, '2'), 0x12BA8D0: Stub('rand', 0, drawn)}, tables={**SINES, 0x1A8B7C8: struct.pack('<I', 0x12BA8D0)}, globals={0x2056440: 0x1000, 0x2056444: 0}, shape=sniper, **SNIPED,
     near={**{f'self.CurrentAimPoint+{n}': .03 for n in XYZ}, **{f'self.{k}+{n}': 5e-4 for k in ('BlindPos', 'BlindPosAdjustment') for n in XYZ}, 'self.CurrentRot+0': 1, 'self.CurrentRot+4': 1},
     note='one step of a rotation, 1/65536 of a turn, moves the point by .03 at 300 units')


# The place of a sniper and the place that a policeman attacks from.
def arc_cosine(m, this, args):
    """The emulator does not give the number on the x87 stack: it is computed again from the two vectors, in the order of the PC."""
    to, facing = (struct.unpack('<2f', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + at, 8)) for at in (8, 0x14))
    x = facing[1] * to[1] + facing[0] * to[0]
    return math.acos(x) if abs(x) <= 1 else math.nan


def stands(v, r):
    """Places near the rims of the volume, more often than chance gives."""
    angle, far = r.uniform(-math.pi, math.pi), r.uniform(0, 1.2) * real(v['self.AttackVolumeRadius'])
    for n, d in ((0, math.cos(angle)), (4, math.sin(angle))):
        v[f'at+{n}'] = bits(real(v[f'self.Location+{n}']) + d * far)
    v['at+8'] = bits(real(v['self.Location+8']) + r.uniform(-.6, .6) * real(v['self.AttackVolumeHeight']))


for name, cls, pc, end, inner in (('sniper_spot', 'TdSniperSpot', 0x123C7A0, 0x123C8DF, [F('self.AttackVolumeInnerRadius', 'f', 0, 800, far=False)]),):
    case(name, pc, end, 'src/core/me_sp01.cpp:370', {'self': cls},
         [*axes('at', -4000, 4000), *axes('self.Location', -4000, 4000), *TURN, F('self.AttackVolumeRadius', 'f', 100, 3000, far=False), F('self.AttackVolumeHeight', 'f', 50, 900, far=False),
          F('self.AttackVolumeAngle', 'f', 10, 360, far=False), *inner], [('ret', 'b')], title=f'A{cls}::PointInside', args=['at+0', 'at+4', 'at+8'], ret='b', host='native:PointInside', shape=stands,
         code=[(0x4250E0, 0x42519E), MATRIX], tables=SINES, stubs={0x1311908: Stub('acos', 0, arc_cosine, '1')})


# A man leaves his team.
CREW = ('one', 'two', 'three')
LEFT = 0x7000  # the name OnMemberRemoved


def left(m, this, args):
    """The event comes last: the list and the leader are what the function leaves."""
    if args[0] != LEFT:
        raise BenchFailure(f'fires the event {args[0]:x}')
    data, count = struct.unpack('<Ii', m.uc.mem_read(this + 0x1C8, 8))
    row = struct.unpack(f'<{count}I', m.uc.mem_read(data, 4 * count))
    m.log['count'] = count
    for i in range(2):
        m.log[f'member{i}'] = CREW.index(label(m, row[i])) if i < count else 9
    m.log['event.OnMemberRemoved'] = m.log.get('event.OnMemberRemoved', 0) + 1
    m.uc.mem_write(this + 0x1CC, struct.pack('<i', 3))  # the next row starts with three men


def taken_out(m, this, args):
    """TArray::Remove of one pointer."""
    data, count, most = struct.unpack('<Iii', m.uc.mem_read(this, 12))
    row = struct.unpack(f'<{count}I', m.uc.mem_read(data, 4 * count))
    row = row[:args[0]] + row[args[0] + args[1]:]
    m.uc.mem_write(data, struct.pack(f'<{len(row)}I', *row))
    m.uc.mem_write(this + 4, struct.pack('<i', len(row)))


def squad(v, r):
    for i in range(3):
        v[f'self.Members[{i}]'] = 1


for gone in CREW:
    case(f'team_remove_{gone}', 0x122C5A0, 0x122C60D, 'src/core/me_sp01.cpp:396', {'self': 'AITeam', **{k: 'TdAIController' for k in CREW}},
         [F(f'self.Members[{i}]', f'r:{k}') for i, k in enumerate(CREW)] + [F('self.Leader', f'r:{gone}')], [('count', 'i'), ('member0', 'i'), ('member1', 'i'), *[(f'self.Leader', f'r:{k}') for k in CREW], ('event.OnMemberRemoved', 'i')],
         title='AAITeam::RemoveMember', args=[f'&{gone}'], host=f'team_remove_{gone}', host_args=[], arrays={'self.Members': 3}, shape=squad, rows=4, note='the event OnMemberRemoved is fired on both sides, READ', code=[(0x122C500, 0x122C541)],
         stubs={0x10DE6C0: Stub('remove from the array', 4, taken_out), 0x11090D0: Stub('find the event', 3, lambda m, this, args: args[0]), 0xB8E5D0: Stub('run it', 3, left)},
         globals={0x20559B4: LEFT, 0x20559B8: 0})

# The sniper whose point has settled on something that explodes. What he does otherwise has the case of another lane.
def fires(m, this, args):
    m.log['event.FireWhenReady'] = m.log.get('event.FireWhenReady', 0) + 1


case('sniper_fires_at_area', 0x11EAF50, 0x11EAF92, 'src/core/me_ai.cpp:918', {'self': 'TdAI_Sniper', 'aim': 'TdAimBotSniper', 'normal': 'TdAimBot', 'pawn': 'TdBotPawn', 'area': 'TdExplosiveTargetArea'},
     [F('self.AlternativeTargetArea', 'r:area'), F('self.SniperAimBot', 'r:aim', choices=[1]), F('self.AimBot', 'r:aim', choices=[0, 1, 1, 1]), F('aim.CalibrateTime', 'f', 0, 3), F('self.TimeToCalibrate', 'f', 0, 3), F('pawn.bWantsToFire', 'b')],
     [('event.FireWhenReady', 'i')], title='ATdAI_Sniper::CheckFireCondition', host='sniper_fires_at_area', host_args=[], refs={'self.myPawn': 'pawn'},
     stubs={0x11E7770: Stub('FireWhenReady', 0, fires), 0x11EA200: Stub('the test of every policeman', 0, lambda m, this, args: 0)}, note='without a template the test of every policeman does nothing')

# The two clips that bring a policeman into a fight and out of it.
UPPER = {'upper1': 'TdAnimNodeSlot', 'upper3': 'TdAnimNodeSlot', 'clip1': 'AnimNodeSequence', 'clip3': 'AnimNodeSequence', 'mesh1': 'TdSkeletalMeshComponent', 'mesh3': 'TdSkeletalMeshComponent'}
case('busy_melee', 0x120D1D0, 0x120D22A, 'src/core/me_sp01.cpp:208', {'self': 'TdAIAnimationController', 'pawn': 'TdBotPawn', **UPPER},
     [F('pawn.Mesh', 'r:mesh1'), F('pawn.CustomUpperBodyNode1p', 'r:upper1', choices=[0, 1, 1, 1]), F('pawn.CustomUpperBodyNode3p', 'r:upper3', choices=[0, 1, 1, 1]),
      *[f for k in '13' for f in (F(f'upper{k}.CustomChildIndex', 'i', choices=[0, 1, 1, 1]), F(f'upper{k}.bIsPlayingCustomAnim', 'b', choices=[1]), F(f'clip{k}.bPlaying', 'b', choices=[0, 1, 1]), F(f'clip{k}.AnimSeqName', 'i', 1, 3, far=False), F(f'clip{k}.AnimSeqName+4', 'i', choices=[0]))]],
     [('ret', 'b')], title='ATdAIAnimationController::IsBusyMelee', ret='b', host='busy_melee', host_args=[], refs={'self.AiPawn': 'pawn', 'pawn.Mesh1p': 'mesh1', 'pawn.Mesh3p': 'mesh3', 'upper1.Children[1].Anim': 'clip1', 'upper3.Children[1].Anim': 'clip3'},
     arrays={'upper1.Children': 2, 'upper3.Children': 2}, elements={'upper1.Children': CHILD, 'upper3.Children': CHILD}, code=[(0x12B1760, 0x12B18CA), (0xCF3270, 0xCF3293)],
     globals={0x2056188: 1, 0x205618C: 0, 0x2056190: 2, 0x2056194: 0}, stubs={0xCF0580: Stub('cast', 0, lambda m, this, args: stack(m))})


# The physics of the run along a wall and of the climb. The world answers from the case, one collision after the other,
# and every move and every trace that the function asks for is compared.
FALLING, REACHED, BLOWS, LOOKS = 0x7100, 0x7200, 10, 6
WALL = {'self': 'TdPlayerPawn', 'move': 'TdMove:TdMove_Walking', 'cylinder': 'CylinderComponent', 'brain': 'TdPlayerController'}


def words(m, at, n=3):
    return struct.unpack(f'<{n}f', m.uc.mem_read(at, 4 * n))


def canned(m, key, hit, toward=None):
    """FCheckResult: the actor at 4, the normal at 0x14, the time at 0x20."""
    v = m.log['values']
    m.uc.mem_write(hit + 4, bytes(4))
    m.uc.mem_write(hit + 0x20, struct.pack('<f', 1.))
    if not v.get(f'{key}.hit'):
        return 1.
    normal = [real(v[f'{key}.normal+{n}']) for n in XYZ]
    if toward and sum(real(bits(a * b)) for a, b in zip(normal, toward)) > 0:
        normal = [-x for x in normal]  # the contact of a trace faces the place where it starts
    m.uc.mem_write(hit + 0x14, struct.pack('<3f', *normal))
    m.uc.mem_write(hit + 0x20, struct.pack('<I', v[f'{key}.time']))
    return real(v[f'{key}.time'])


def kept(m, key, v):
    for n, x in zip(XYZ, v):
        m.log[f'{key}+{n}'] = bits(x)


def moved(m, this, args):
    """UWorld::MoveActor: the actor, the step, the rotation, the flags, the contact."""
    actor, step = args[0], words(m, args[1])
    m.uc.mem_write(actor + 0xF4, bytes(m.uc.mem_read(args[2], 12)))
    if not any(step):
        canned(m, '', args[4])
        return 1
    n = m.log['event.moves'] = m.log.get('event.moves', 0) + 1
    if n <= BLOWS:
        kept(m, f'm{n - 1}.delta', step)
    time = canned(m, f'm{n - 1}', args[4])
    at = words(m, actor + 0xE8)
    m.uc.mem_write(actor + 0xE8, struct.pack('<3f', *(real(bits(a + real(bits(d * time)))) for a, d in zip(at, step))))
    return 1


def looked(m, this, args):
    """UWorld::SingleLineCheck: the contact, the actor, the end, the start, the flags, the box."""
    n = m.log['event.traces'] = m.log.get('event.traces', 0) + 1
    end, start = words(m, args[2]), words(m, args[3])
    if n <= LOOKS:
        kept(m, f't{n - 1}.end', end), kept(m, f't{n - 1}.start', start), kept(m, f't{n - 1}.extent', words(m, args[5]))
    way = [real(bits(a - b)) for a, b in zip(end, start)]
    time = canned(m, f't{n - 1}', args[0], way)
    m.uc.mem_write(args[0] + 8, struct.pack('<3f', *(real(bits(a + real(bits(d * time)))) for a, d in zip(start, way))))
    at = m.log['values'].get(f't{n - 1}.time', 0) if m.log['values'].get(f't{n - 1}.hit') else 0
    if contact := contacts.reported(at, words_of(m, args[3]), words_of(m, args[2]), args[4]):
        m.uc.mem_write(args[0] + 8, struct.pack('<3I', *contact[1]))
        m.uc.mem_write(args[0] + 0x20, struct.pack('<I', contact[0]))
    return 0


def words_of(m, at):
    return struct.unpack('<3I', m.uc.mem_read(at, 12))


def pushed(m, this, args):
    """CalcVelocity has its own work: here the velocity takes the acceleration and nothing else."""
    dt = real(args[1])
    v, a = words(m, this + 0x100), words(m, this + 0x10C)
    v = struct.pack('<3f', *(real(bits(x + real(bits(y * dt)))) for x, y in zip(v, a)))
    m.uc.mem_write(this + 0x100, v)
    m.uc.mem_write(this + 0x2CC, v)  # RMVelocity: CalcVelocity keeps it too


def physics_set(m, this, args):
    """0x012b0ca0: a pawn that leaves the wall is no more on it, and one that falls keeps its height."""
    was, to = m.uc.mem_read(this + 0x68, 1)[0], args[0] & 255
    if was != to:
        if was in (12, 13):
            m.uc.mem_write(this + 0x41C, struct.pack('<I', struct.unpack('<I', m.uc.mem_read(this + 0x41C, 4))[0] & ~0x400))
        if to == 2:
            m.uc.mem_write(this + 0x72C, bytes(m.uc.mem_read(this + 0xF0, 4)))
    if to == 1:
        top = struct.unpack('<f', m.uc.mem_read(this + 0xF0, 4))[0] - real(m.log['values']['cylinder.CollisionHeight'])
        m.uc.mem_write(this + 0x5A4, struct.pack('<f', real(bits(real(bits(top)) - 2.))))
    m.uc.mem_write(this + 0x68, bytes([to]))


def told(name):
    def hears(m, this, args):
        m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
    return hears


def wall_event(m, this, args):
    name = {FALLING: 'FallingOffWall', REACHED: 'ReachedWall'}[args[0]]
    m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
    if args[0] == FALLING:
        physics_set(m, this, [0])


def cylinder(m, this, args):
    v = m.log['values']
    m.uc.mem_write(args[0], struct.pack('<3I', *(v[f'cylinder.Collision{k}'] for k in ('Radius', 'Radius', 'Height'))))
    return args[0]


def along(climbs):
    def shape(v, r):
        turn = r.uniform(-math.pi, math.pi)
        lean = r.uniform(-.15, .15)
        flat = math.cos(lean)
        floor = [flat * math.cos(turn), flat * math.sin(turn), math.sin(lean)] if r.random() < .97 else [0, 0, 0]
        speed = r.uniform(-600, 600)
        v.update({f'self.Floor+{n}': bits(x) for n, x in zip(XYZ, floor)})
        v.update({f'self.Velocity+{n}': bits(x) for n, x in zip(XYZ, (-math.sin(turn) * speed, math.cos(turn) * speed, r.uniform(-100 if climbs else -300, 500)))})
        on = v['self.bIsWallWalking']
        for k in [f'm{i}' for i in range(BLOWS)] + [f't{i}' for i in range(LOOKS)]:
            off = r.choice([0, .05, .3, 1., 2.]) * r.uniform(-1, 1)  # how far the next wall turns
            up = r.uniform(-.65, .65) if r.random() < .4 or on else r.uniform(-1, 1) if r.random() < .5 else 0.
            side = math.sqrt(1 - up * up)
            v.update({f'{k}.normal+{n}': bits(x) for n, x in zip(XYZ, (side * math.cos(turn + off), side * math.sin(turn + off), up))})
            v[f'{k}.time'] = bits(r.choice([0., r.random(), r.random()]))
            v[f'{k}.hit'] = r.random() < (.4 if k[0] == 'm' else .85)
    return shape


CONTACT = [f for k in [f'm{i}' for i in range(BLOWS)] + [f't{i}' for i in range(LOOKS)] for f in (F(f'{k}.hit', 'b'), F(f'{k}.time', 'f', 0, 1, far=False), *axes(f'{k}.normal', -1, 1, far=False))]
for name, pc, end, physics, title in (('wall_run', 0x12BBA30, 0x012bcbf1, 12, 'vf_484, the run along a wall'), ('wall_climb', 0x12BCC00, 0x012bd829, 13, 'vf_488, the climb')):
    case(name, pc, end, 'src/core/movement.cpp:1948', WALL,
         [F('dt', 'f', .004, .4, far=False), F('iteration', 'i', 0, 2, far=False), F('self.Physics', 'y', choices=[physics]), *axes('self.Location', -3000, 3000, far=False), *axes('self.Velocity', -600, 600, far=False),
          *axes('self.Acceleration', -900, 900, far=False), *axes('self.Floor', -1, 1, far=False), *TURN, F('self.MaxWallStepHeight', 'f', 5, 40, far=False), F('self.MaxStepHeight', 'f', 20, 40, far=False),
          F('self.WalkableFloorZ', 'f', .6, .8, far=False), F('self.GroundSpeed', 'f', choices=[bits(1e6)]), *axes('self.RMVelocity', -1, 1, far=False), F('self.EnterFallingHeight', 'f', 0, 1, far=False), F('self.NewFloorSmooth', 'f', 0, 1, far=False), F('self.bLockBase', 'b', choices=[1]), F('self.bIsWallWalking', 'b'), F('self.bJustTeleported', 'b'), F('self.bCollideWorld', 'b', choices=[1]), F('self.bDeleteMe', 'b', choices=[0]),
          F('self.bForceMaxAccel', 'b', choices=[0]), F('self.bForceMaxAccelOneFrame', 'b', choices=[0]), F('brain.bPreciseDestination', 'b', choices=[0]), F('self.bForceRegularVelocity', 'b', choices=[1]),
          F('move.bUsePreciseLocation', 'b', choices=[1]), F('move.MoveActiveTime', 'f', 0, .5, far=False), F('move.FrictionModifier', 'f', choices=[bits(1.)]), F('self.MovementState', 'y', choices=[0]), F('self.Base', 'r:brain', choices=[0]),
          F('cylinder.CollisionRadius', 'f', 20, 40, far=False), F('cylinder.CollisionHeight', 'f', 40, 95, far=False), *CONTACT],
         [*out3('self.Location'), *out3('self.Velocity'), *out3('self.Floor'), ('self.Rotation+4', 'i'), ('self.Physics', 'y'), ('self.bIsWallWalking', 'b'), ('self.bJustTeleported', 'b'),
          ('event.FallingOffWall', 'i'), ('event.ReachedWall', 'i'), ('event.HitWall', 'i'), ('event.Landed', 'i'), *out3('self.RMVelocity'), ('self.EnterFallingHeight', 'f'), ('self.NewFloorSmooth', 'f'), ('event.moves', 'i'), ('event.traces', 'i')],
         title='ATdPawn::' + title, args=['dt', 'iteration'], host_args=[], arrays={'self.Moves': 1}, shape=along(physics == 13),
         refs={'self.Moves[0]': 'move', 'self.CylinderComponent': 'cylinder', 'self.CollisionComponent': 'cylinder', 'self.Controller': 'brain'},
         code=[(0x12B3E50, 0x012b4544), (0x12B4550, 0x12B4870), (0x12B28E0, 0x012b290e), (0x11F36F0, 0x011f371e), (0x4250E0, 0x42519E)],
         globals={0x1FFBCA4: 0x3000, 0x2055510: FALLING, 0x2055514: 0, 0x2055590: REACHED, 0x2055594: 0},
         stubs={0xC12050: Stub('MoveActor', 5, moved), 0xC14910: Stub('SingleLineCheck', 7, looked), 0x12B3050: Stub('CalcVelocity', 7, pushed), 0xB93830: Stub('the box of the pawn', 1, cylinder),
                0xF2DFE0: Stub('IsHumanControlled', 0, lambda m, this, args: 1), 0x11090D0: Stub('find the event', 3, lambda m, this, args: args[0]), 0xB8E5D0: Stub('run it', 3, wall_event),
                0x12B0CA0: Stub('SetPhysics', 5, physics_set), 0xEFE520: Stub('the blow', 5, told('HitWall')), 0xEF9960: Stub('processLanded', 4, told('Landed')), 0x12B0960: Stub('the fall', 2, lambda m, this, args: 0)},
         near={**{k: 5e-4 for k, _ in out3('self.Location')}, **{k: 2e-3 for k, _ in out3('self.Velocity')}, 'self.EnterFallingHeight': 5e-4},
         note='the world answers from the case. CalcVelocity is answered. The script that hears FallingOffWall stops the pawn. The search of a new base in SetPhysics is not part of it')


# The tick of a pawn after its move: two timers, the mesh that comes back to its place, the age of the move, the legs
# and the average speed.
def leg_angle(m, this, args):
    """The number of 0x012b0850 is on the x87 stack: its caller wrote it over the argument too."""
    return math.acos(real(struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 8, 4))[0]))


def at_rest(v, r):
    """A pawn that stands, legs near the body, a mesh near its place: what most ticks see."""
    for n in XYZ[:2]:
        if r.random() < .2:
            v[f'self.Velocity+{n}'] = bits(r.uniform(-15, 15))
        for mesh in ('one', 'three'):
            if r.random() < .5:
                v[f'{mesh}.Translation+{n}'] = bits(r.choice([0, 5e-5, r.uniform(-1, 1)]))
    if r.random() < .5:
        v['self.LegRotation'] = v['self.Rotation+4'] + r.randint(-3000, 3000) & 0xFFFFFFFF


SAMPLES = 4
case('pawn_tick', 0x12BED30, 0x12BEF6D, 'src/core/me_parkour.cpp:2516', {'self': 'TdPawn', 'move': 'TdMove', 'one': 'TdSkeletalMeshComponent', 'three': 'TdSkeletalMeshComponent'},
     [F('dt', 'f', .001, .4, far=False), F('self.EvadeTimer', 'f', -.1, .4), F('self.bIllegalLedgeTimer', 'f', -.1, .4), F('self.MovementState', 'y', choices=[0, 1, 1, 2, 15, 42, 43]), F('self.Physics', 'y', choices=[1, 1, 2]),
      F('self.bUncontrolledSlide', 'b', choices=[0]), F('self.bDeleteMe', 'b', choices=[0]), *axes('self.Velocity', -700, 700, far=False), F('self.Rotation', 'i', -9000, 9000), F('self.Rotation+4', 'i', -32768, 32767), F('self.Rotation+8', 'i', choices=[0]),
      F('self.TargetMeshTranslationZ', 'f', -100, 100), *axes('one.Translation', -60, 60), *axes('three.Translation', -60, 60), F('move.Timer', 'f', -.2, .4), F('move.MoveActiveTime', 'f', 0, 5), F('move.bUsePreciseRotation', 'b', choices=[0, 0, 1]),
      F('self.LegRotationSlowTimer', 'f', -.1, .4), F('self.LegRotation', 'i', -32768, 32767), F('self.GoBackLegAngleLimitMin', 'i', choices=[-16384 & 0xFFFFFFFF]), F('self.GoBackLegAngleLimitMax', 'i', choices=[16384]),
      F('self.LegAngleLimitFudge', 'i', choices=[2000]), F('self.bGoingForward', 'b'), F('self.AverageSpeed', 'f', 0, 700), F('self.ASPollInterval', 'f', .01, .2, far=False), F('self.ASPollTimer', 'f', 0, .2, far=False),
      F('self.ASPollSlots', 'i', choices=[SAMPLES]), F('self.ASSlotPointer', 'i', 0, SAMPLES - 1, far=False), F('self.ASDistanceAccum', 'f', 0, 60),
      *[F(f'self.{k}[{i}]', 'f', .01 if k == 'ASTimeData' else 0, .2 if k == 'ASTimeData' else 80, far=False) for k in ('ASTimeData', 'ASDistanceData') for i in range(SAMPLES)]],
     [('self.EvadeTimer', 'f'), ('self.bIllegalLedgeTimer', 'f'), *out3('one.Translation'), *out3('three.Translation'), ('move.Timer', 'f'), ('move.MoveActiveTime', 'f'), ('self.LegRotationSlowTimer', 'f'), ('self.LegRotation', 'i'),
      ('self.bGoingForward', 'b'), ('self.AverageSpeed', 'f'), ('self.ASPollTimer', 'f'), ('self.ASSlotPointer', 'i'), ('self.ASDistanceAccum', 'f'), ('event.OnMoveTimer', 'i'),
      *[(f'self.{k}[{i}]', 'f') for k in ('ASTimeData', 'ASDistanceData') for i in range(SAMPLES)]],
     title='ATdPawn::TickSpecial', args=['dt'], arrays={'self.Moves': 44, 'self.ASTimeData': SAMPLES, 'self.ASDistanceData': SAMPLES}, shape=at_rest,
     refs={**{f'self.Moves[{i}]': 'move' for i in range(44)}, 'self.Mesh1p': 'one', 'self.Mesh3p': 'three', 'move.PawnOwner': 'self'},
     code=[(0x12BA2E0, 0x12BA614), (0x12BB730, 0x12BBA22), (0x12B0850, 0x12B08F4), (0x11F2CF0, 0x11F2D61), TURNED, MATRIX, (0x4250E0, 0x42519E)], tables=SINES,
     stubs={0xB52D80: Stub('APawn::TickSpecial', 1, lambda m, this, args: 0), 0x1311908: Stub('acos', 0, leg_angle, '1'), 0x11090D0: Stub('find the event', 3, lambda m, this, args: args[0]), 0x114AB80: Stub('run it', 3, told('OnMoveTimer'))},
     globals={0x2055704: 0x7300, 0x2055708: 0}, near={'self.LegRotation': 4}, note='bUncontrolledSlide is not set')


# The floor under her feet at the edge of a ledge: two lines through each of two diameters, then a box down.
def edge(v, r):
    turn, tilt = r.uniform(-math.pi, math.pi), r.choice([0., r.uniform(0, .7), r.uniform(.5, 1.45)])
    v.update({f'normal+{n}': bits(x) for n, x in zip(XYZ, (math.sin(tilt) * math.cos(turn), math.sin(tilt) * math.sin(turn), math.cos(tilt)))})
    if r.random() < .8:
        way = turn + r.choice([0, 0, r.uniform(-3, 3)])
        size = r.choice([1., r.uniform(1, 600)])
        v.update({f'direction+{n}': bits(x) for n, x in zip(XYZ, (size * math.cos(way), size * math.sin(way), r.choice([0, r.uniform(-50, 50)])))})
    elif r.random() < .7:
        v.update({f'direction+{n}': 0 for n in XYZ})
    for i in range(5):
        way, up = r.uniform(-math.pi, math.pi), r.choice([0., r.uniform(-1, 1), r.uniform(-.3, .3)])
        v.update({f't{i}.normal+{n}': bits(x) for n, x in zip(XYZ, (math.sqrt(1 - up * up) * math.cos(way), math.sqrt(1 - up * up) * math.sin(way), up))})
        v[f't{i}.time'] = bits(r.choice([0., r.uniform(.3, .6), r.random(), r.random()]))
        v[f't{i}.hit'] = r.random() < (.6 if i < 4 else .4)
    v['m0.hit'] = r.random() < .3


def contact(k):
    return F(f'{k}.hit', 'b'), F(f'{k}.time', 'f', 0, 1, far=False), *axes(f'{k}.normal', -1, 1, far=False)


case('valid_floor', 0x12B6AC0, 0x12B74DB, 'src/core/movement.cpp:3405', {'self': 'TdPlayerPawn', 'cylinder': 'CylinderComponent'},
     [*axes('direction', -600, 600, far=False), *axes('normal', -1, 1, far=False), F('slide', 'b', choices=[0, 1, 1]), *axes('self.Location', -3000, 3000, far=False), F('self.Rotation', 'i', -9000, 9000), F('self.Rotation+4', 'i', -32768, 32767),
      F('self.Rotation+8', 'i', choices=[0]), F('self.MaxStepHeight', 'f', 20, 40, far=False), F('self.WalkableFloorZ', 'f', .6, .8, far=False), F('cylinder.CollisionRadius', 'f', 20, 40, far=False), F('cylinder.CollisionHeight', 'f', 40, 95, far=False),
      F('self.bCollideWorld', 'b', choices=[1]), F('self.bDeleteMe', 'b', choices=[0]), F('self.EvadeTimer', 'f', choices=[0]), *[f for k in ('t0', 't1', 't2', 't3', 't4', 'm0', 'm1') for f in contact(k)]],
     [('ret', 'b'), *out3('self.Location'), ('self.EvadeTimer', 'f'), ('event.moves', 'i'), ('event.traces', 'i'), *[o for i in range(LOOKS) for side in ('start', 'end') for o in out3(f't{i}.{side}')]],
     title='ATdPlayerPawn::vf_494, the floor at an edge', args=[*[f'direction+{n}' for n in XYZ], *[f'normal+{n}' for n in XYZ], 'slide'], host_args=[], ret='b', shape=edge,
     refs={'self.CylinderComponent': 'cylinder', 'self.CollisionComponent': 'cylinder'}, code=[(0x12B5EB0, 0x12B6ABB), TURNED, MATRIX, (0x4250E0, 0x42519E)], tables=SINES, globals={0x1FFBCA4: 0x3000},
     stubs={0xC12050: Stub('MoveActor', 5, moved), 0xC14910: Stub('SingleLineCheck', 7, looked), 0xB93830: Stub('the box of the pawn', 1, cylinder), 0x12BA050: Stub('OffsetMeshXY', 4, lambda m, this, args: 0)},
     near={k: 2e-2 for key in ('self.Location', *[f't{i}.{side}' for i in range(LOOKS) for side in ('start', 'end')]) for k, _ in out3(key)}, note='the world answers from the case. OffsetMeshXY has its own case')


# The edge of a roof under the next step: three probes down, one or two lines under the feet, and the look over it.
VERTIGO = 47


def roof(v, r):
    turn, size = r.uniform(-math.pi, math.pi), r.choice([r.uniform(.5, 12), r.uniform(.5, 12), 1.])
    v.update({f'delta+{n}': bits(x) for n, x in zip(XYZ, (size * math.cos(turn), size * math.sin(turn), r.choice([0, 0, r.uniform(-2, 2)])))})
    speed = r.choice([r.uniform(0, 200), r.uniform(0, 700)])
    v.update({f'self.Velocity+{n}': bits(x) for n, x in zip(XYZ, (speed * math.cos(turn), speed * math.sin(turn), 0))})
    v['self.Rotation+4'] = int((turn + r.choice([0, r.uniform(-1, 1), math.pi])) * 32768 / math.pi) & 0xFFFF
    for i in range(6):
        flat = i < 3 or i == 5
        up = r.choice([1., r.uniform(.5, 1)]) if flat else r.choice([0., r.uniform(-.3, .3), r.uniform(-1, 1)])
        way, side = turn + r.choice([0, r.uniform(-1, 1), r.uniform(-3, 3)]), math.sqrt(1 - up * up)
        v.update({f't{i}.normal+{n}': bits(x) for n, x in zip(XYZ, (side * math.cos(way), side * math.sin(way), up))})
        v[f't{i}.time'] = bits(r.choice([0., r.uniform(.5, 1), r.random(), r.random()]))
        v[f't{i}.hit'] = r.random() < (.5 if i < 3 else .85 if i < 5 else .1)
    if r.random() < .3:
        for n in XYZ:
            v[f'high.LastActualVertigoEdgePosition+{n}'] = bits(real(v[f'self.Location+{n}']) + r.uniform(-40, 40))


def new_move(m, this, args):
    m.log['event.SetMove'] = m.log.get('event.SetMove', 0) + 1
    state = m.uc.mem_read(this + 0x4FE, 1)[0]
    m.uc.mem_write(this + 0x4FE, bytes([1 if state == VERTIGO else VERTIGO]))


def timer(m, this, args):
    m.log['event.timer'] = 1


def runs(m, this, args):
    return m.log['values']['runs'] or m.log.get('event.timer', 0)


SEEN = [f't{i}.{side}' for i in range(6) for side in ('start', 'end')]
case('ledge', 0x12BE0F0, 0x12BE6CB, 'src/core/me_parkour.cpp:2568', {'self': 'TdPlayerPawn', 'move': 'TdMove', 'high': 'TdMove_Vertigo', 'cylinder': 'CylinderComponent'},
     [*axes('delta', -12, 12, far=False), F('runs', 'b', choices=[0, 0, 1]), F('say.CanDoMove', 'b', choices=[0, 1, 1]), F('self.bAvoidLedges', 'b', choices=[1, 1, 1, 1, 0]), F('move.bAvoidLedges', 'b', choices=[1, 1, 1, 1, 0]),
      F('high.bAvoidLedges', 'b', choices=[1]), F('self.MovementState', 'y', choices=[1, 1, 1, 2, 15, VERTIGO]), F('self.CurrentWalkingState', 'y', choices=[0, 1, 2, 3, 3, 4, 5]), F('self.MoveActionHint', 'y', choices=[0, 0, 0, 1, 2, 3, 4]),
      *axes('self.Location', -3000, 3000, far=False), *axes('cylinder.Translation', -5, 5, far=False), *axes('self.Velocity', -700, 700, far=False), F('self.Rotation', 'i', choices=[0]), F('self.Rotation+4', 'i', -32768, 32767, far=False),
      F('self.Rotation+8', 'i', choices=[0]), F('self.MaxStepHeight', 'f', 20, 40, far=False), F('self.WalkableFloorZ', 'f', .6, .8, far=False), F('cylinder.CollisionRadius', 'f', 20, 40, far=False), F('cylinder.CollisionHeight', 'f', 40, 95, far=False),
      F('self.bCollideWorld', 'b', choices=[1]), F('self.bDeleteMe', 'b', choices=[0]), F('self.bStatic', 'b', choices=[0]), F('self.VertigoEdgeProbingHeight', 'f', 100, 600, far=False), F('self.VertigoEdgeProbingDistance', 'f', 10, 60, far=False), F('self.VertigoEffectThreshold', 'f', 0, 1, far=False),
      F('self.EdgeCheckMaxSpeed', 'f', 50, 400, far=False), F('self.EdgeCheckDistance', 'f', 2, 30, far=False), F('self.EdgeStopMinHeight', 'f', 40, 200, far=False), *axes('high.LastActualVertigoEdgePosition', -3000, 3000, far=False),
      *[f for i in range(6) for f in contact(f't{i}')]],
     [*out3('ret'), *out3('high.LastVertigoEdgePosition'), *out3('high.LastActualVertigoEdgePosition'), ('self.MovementState', 'y'), ('event.SetMove', 'i'), ('event.CanDoMove', 'i'), ('event.timer', 'b'), ('event.traces', 'i'), *[o for k in SEEN for o in out3(k)]],
     title='ATdPlayerPawn::vf_3E4, the edge of a roof', blocks={'ret': 12}, args=['&ret', 0, 0, 0, 'delta+0', 'delta+4', 'delta+8', 0, 0, 0, 0, 0], host_args=[], ret=None, arrays={'self.Moves': 48}, shape=roof,
     refs={**{f'self.Moves[{i}]': 'high' if i == VERTIGO else 'move' for i in range(48)}, 'self.CylinderComponent': 'cylinder', 'self.CollisionComponent': 'cylinder'},
     code=[(0x12B8A30, 0x12B9F71), (0x48DAB0, 0x48DB0D), TURNED, MATRIX, (0x4250E0, 0x42519E)], tables=SINES, globals={0x1FFBCA4: 0x3000, 0x20567F4: 0x7400, 0x20567F8: 0, 0x20555D0: 0x7500, 0x20555D4: 0},
     stubs={0xC14910: Stub('SingleLineCheck', 7, looked), 0xEF0330: Stub('IsTimerActive', 3, runs), 0xEF36F0: Stub('SetTimer', 5, timer), 0x12B2780: Stub('the move of vertigo', 0, lambda m, this, args: struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4, 4))[0]),
            0x12337C0: Stub('CanDoMove', 1, lambda m, this, args: m.log.update({'event.CanDoMove': 1}) or m.log['values']['say.CanDoMove']), 0x11090D0: Stub('find the event', 3, lambda m, this, args: args[0]), 0xB8E5D0: Stub('run it', 3, new_move)},
     near={k: 1e-2 for key in ('ret', 'high.LastVertigoEdgePosition', 'high.LastActualVertigoEdgePosition', *SEEN) for k, _ in out3(key)}, note='the world answers from the case, and the scripts CanDoMove and SetMove')


# What is left of a step after a contact while she falls.
def struck(v, r):
    way, up = r.uniform(-math.pi, math.pi), r.choice([0., r.uniform(-.1, .1), r.uniform(-1, 1), r.uniform(0, .7)])
    v.update({f'hit+{20 + n}': bits(x) for n, x in zip(XYZ, (math.sqrt(1 - up * up) * math.cos(way), math.sqrt(1 - up * up) * math.sin(way), up))})


def first_word(m, this, args):
    return struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4, 4))[0]


case('slope_slide', 0x12C2980, 0x12C29A7, 'src/core/movement.cpp:2718',
     {'self': 'TdPlayerPawn', 'brain': 'TdPlayerController', 'ice': 'PhysicalMaterial', 'step': 'PhysicalMaterial', 'slips': 'TdPhysicalMaterialProperty', 'holds': 'TdPhysicalMaterialProperty'},
     [*axes('delta', -60, 60), *[F(f'hit+{20 + n}', 'f', -1, 1, far=False) for n in XYZ], F('hit+32', 'f', 0, 1), F('hit+40', 'i', choices=[0]), F('hit+44', 'r:ice', choices=[0, 1, 1]), F('self.MovementState', 'y', choices=[1, 2, 2, 2, 72]), F('self.bUncontrolledSlide', 'b', choices=[0, 0, 1]), *axes('self.UncontrolledSlideNormal', -1, 1, far=False),
      F('self.LastFootstepMaterial', 'r:step', choices=[0, 1, 1]), F('ice.PhysicalMaterialProperty', 'r:slips', choices=[0, 1, 1]), F('step.PhysicalMaterialProperty', 'r:holds', choices=[0, 1, 1]),
      F('slips.bEnableUncontrolledSlide', 'b'), F('holds.bEnableUncontrolledSlide', 'b')],
     [*out3('ret'), ('self.bUncontrolledSlide', 'b'), *out3('self.UncontrolledSlideNormal')], title='ATdPawn::vf_3F8, along a slope', shape=struck,
     blocks={'ret': 12, 'delta': 12, 'hit': 76}, args=['&ret', '&delta', '&hit'], host_args=[], refs={'self.Controller': 'brain'}, code=[(0x12BEB80, 0x12BEC1A), (0xF00A10, 0xF00C2C)], readable=['delta', 'hit'],
     stubs={0xF2DFE0: Stub('IsHumanControlled', 0, lambda m, this, args: 1), 0x11F9620: Stub('is it a material of the game', 0, first_word)}, near={k: 2e-3 for k, _ in out3('ret')},
     note='the contact names its physical material. The one that a drawn material names is not part of it')


# The fall. The world answers from the case, one collision after the other, as for the run along a wall.
DROPS, GLANCES = 16, 20
LANDING, MOVES = 0x7600, 0x5FC


def drop(v, r):
    v.update({f'self.Velocity+{n}': bits(x) for n, x in zip(XYZ, (r.choice([0, r.uniform(-8, 8), r.uniform(-900, 900)]), r.choice([0, r.uniform(-8, 8), r.uniform(-900, 900)]), r.choice([0, r.uniform(-1500, 600), r.uniform(-60, 60)])))})
    for n in XYZ[:2]:
        if 0 < abs(real(v[f'self.Velocity+{n}'])) < 3:
            v[f'self.Velocity+{n}'] = 0  # a step under a ten-thousandth of a unit has no direction for the floor test of the PC
    if r.random() < .3:
        v.update({f'self.Acceleration+{n}': 0 for n in XYZ})
    if r.random() < .6:
        v.update({f'volume.ZoneVelocity+{n}': 0 for n in XYZ})
    often = r.choice([0, .15, .5, .9])
    before = [1, 0, 0]
    for i in range(DROPS + GLANCES):
        k = f'm{i}' if i < DROPS else f't{i - DROPS}'
        way, up = r.uniform(-math.pi, math.pi), r.choice([0., r.uniform(-.1, .1), r.uniform(-1, 1), r.uniform(-1, -.7), r.uniform(.7, 1), r.uniform(0, .7), 1.])
        n = [math.sqrt(1 - up * up) * math.cos(way), math.sqrt(1 - up * up) * math.sin(way), up]
        if r.random() < .15:
            n = before
        before = n
        v.update({f'{k}.normal+{a}': bits(x) for a, x in zip(XYZ, n)})
        v[f'{k}.time'] = bits(r.choice([0., r.random(), r.random(), r.uniform(0, .15)]))
        v[f'{k}.hit'] = r.random() < (often if i < DROPS else .5)


def met(m, hit):
    """What a contact of this case adds: the actor and the component."""
    if real(struct.unpack('<I', m.uc.mem_read(hit + 0x20, 4))[0]) < 1:
        m.uc.mem_write(hit + 4, struct.pack('<I', m.objects['other' if m.log['values'].get('meets') else 'thing']))
        m.uc.mem_write(hit + 0x30, struct.pack('<I', m.objects['solid']))


def fell(m, this, args):
    moved(m, this, args)
    met(m, args[4])
    return 1


def looked_down(m, this, args):
    looked(m, this, args)
    met(m, args[0])
    return 0


def blow(m, this, args):
    if m.log['values'].get('meets'):
        return  # another pawn is no wall, 0x00efe520
    n = m.log['event.HitWall'] = m.log.get('event.HitWall', 0) + 1
    if n == m.log['values']['leaves']:
        m.uc.mem_write(this + 0x68, bytes([0]))


def landed(m, this, args):
    for name in ('event.Landed', 'event.NotifyLanded'):
        m.log[name] = m.log.get(name, 0) + 1
    m.uc.mem_write(this + 0x2A0, struct.pack('<3I', *args[:3]))
    m.uc.mem_write(this + 0x68, bytes([0]))


for name, pc, end, pawn, mind, human, title, more in (('falling', 0x12C0980, 0x12C2980, 'TdPlayerPawn', 'TdPlayerController', 1, 'ATdPlayerPawn::vf_1F8, the fall', []),
                                                    ('bot_falling', 0xF07B30, 0xF091AA, 'TdBotPawn', 'TdAIController', 0, 'APawn::vf_1F8, the fall of a policeman', [(0xB5F7A0, 0xB5F7A3), (0xB99630, 0xB99633)])):
    case(name, pc, end, 'src/core/movement.cpp:2830',
         {'self': pawn, 'brain': mind, 'cylinder': 'CylinderComponent', 'volume': 'GravityVolume', 'mesh': 'TdSkeletalMeshComponent', 'thing': 'StaticMeshActor', 'solid': 'StaticMeshComponent', 'landing': 'TdMove_Landing', **({} if human else {'other': 'TdPlayerPawn'})},
         [F('dt', 'f', .001, .16, far=False), *([] if human else [F('meets', 'b', choices=[0, 0, 0, 1])]), F('iteration', 'i', 0, 7, far=False), F('volume.GravityZ', 'f', choices=[bits(-520.), bits(-1040.), bits(-300.)]), F('self.GravityModifier', 'f', choices=[bits(1.), bits(1.), bits(.6)]), F('leaves', 'i', choices=[0, 0, 0, 0, 1, 2]), F('self.Physics', 'y', choices=[2]), *axes('self.Location', -3000, 3000, far=False), *axes('self.Velocity', -900, 900, far=False),
          *axes('self.Acceleration', -3000, 3000, far=False), F('self.Rotation', 'i', -9000, 9000, far=False), F('self.Rotation+4', 'i', -32768, 32767, far=False), F('self.Rotation+8', 'i', choices=[0]), F('self.AirControl', 'f', choices=[0, bits(.05), bits(.1), bits(.35), bits(1.)]), F('self.AccelRate', 'f', choices=[bits(2048.), bits(6144.), bits(600.)]), F('self.GroundSpeed', 'f', choices=[bits(720.), bits(400.), bits(150.)]),
          F('self.WalkableFloorZ', 'f', .6, .8, far=False), F('self.MaxStepHeight', 'f', 20, 40, far=False), *([F('self.bLockBase', 'b', choices=[1])] if human else []), F('self.bJustTeleported', 'b'), F('self.bCollideWorld', 'b', choices=[1]), F('self.bDeleteMe', 'b', choices=[0]), F('self.bDirectHitWall', 'b', choices=[1]), F('self.bStatic', 'b', choices=[0]),
          F('self.bForceRegularVelocity', 'b', choices=[0, 0, 0, 1]), F('self.bForceRMVelocity', 'b', choices=[0, 0, 1]), *axes('self.RMVelocity', -500, 500, far=False), F('mesh.RootMotionMode', 'y', choices=[0, 0, 0, 0, 1, 2, 3]), F('mesh.PreviousRMM', 'y', choices=[0, 1, 1, 2, 3]), *[F(f'mesh.RootMotionDelta+{16 + n}', 'f', -20, 20, far=False) for n in XYZ],
          F('self.MovementState', 'y', choices=[2, 2, 2, 25, 72]), F('self.EnterFallingHeight', 'f', -4000, 4000, far=False), F('landing.HardLandingHeight', 'f', choices=[bits(530.)]), F('self.EvadeTimer', 'f', choices=[0]), F('brain.bNotifyApex', 'b'),
          F('thing.bExludeFootMoves', 'b', choices=[0, 0, 1]), F('thing.bExludeHandMoves', 'b', choices=[0, 0, 1]), F('solid.bDenyFootMoves', 'b', choices=[0, 0, 1]), F('solid.bDenyHandMoves', 'b', choices=[0, 0, 1]), F('self.bUncontrolledSlide', 'b', choices=[0]), F('self.LastFootstepMaterial', 'r:solid', choices=[0]),
          F('volume.bWaterVolume', 'b', choices=[0]), *axes('volume.ZoneVelocity', -60, 60, far=False), F('volume.TerminalVelocity', 'f', choices=[bits(3500.), bits(700.)]), F('volume.FluidFriction', 'f', choices=[bits(.3)]), F('self.Buoyancy', 'f', choices=[bits(1.)]),
          F('cylinder.CollisionRadius', 'f', 20, 40, far=False), F('cylinder.CollisionHeight', 'f', 40, 95, far=False), F('cylinder.Translation', 'f', choices=[0]), F('cylinder.Translation+4', 'f', choices=[0]), F('cylinder.Translation+8', 'f', choices=[0]),
          *[f for i in range(DROPS) for f in contact(f'm{i}')], *[f for i in range(GLANCES) for f in contact(f't{i}')]],
         [*out3('self.Location'), *out3('self.Velocity'), *out3('self.Acceleration'), *out3('self.RMVelocity'), *out3('self.Floor'), *[(f'mesh.RootMotionDelta+{16 + n}', 'f') for n in XYZ], ('self.Physics', 'y'), ('self.bJustTeleported', 'b'), ('self.EvadeTimer', 'f'), ('brain.bNotifyApex', 'b'),
          ('event.HitWall', 'i'), ('event.StuckOnPawn', 'i'), ('event.Landed', 'i'), ('event.NotifyLanded', 'i'), ('event.NotifyJumpApex', 'i'), ('event.timer', 'b'), ('event.moves', 'i'), ('event.traces', 'i'), *[o for i in range(LOOKS) for side in ('start', 'end') for o in out3(f't{i}.{side}')]],
         title=title, args=['dt', 'iteration'], host_args=[], shape=drop,
         refs={'self.CylinderComponent': 'cylinder', 'self.CollisionComponent': 'cylinder', 'self.Controller': 'brain', 'self.PhysicsVolume': 'volume', 'self.Mesh': 'mesh', 'brain.Pawn': 'self'},
         code=[*more, (0xB976D0, 0xB97730), (0xB972D0, 0xB972E0), (0xEF90F0, 0xEF9160), (0xEFA230, 0xEFA279), (0xEF9260, 0xEF9318), (0xEF9AA0, 0xEF9DC4), (0xF01510, 0xF01C4C), (0x12B74E0, 0x12B785E), (0x12B0E90, 0x12B0EAE), (0x12B5EB0, 0x12B74DB), (0x12C2980, 0x12C29A7), (0x12BEB80, 0x12BEC1A), (0xF00A10, 0xF00C2C), TURNED, MATRIX, (0x4250E0, 0x42519E)],
         scratch={0x205684C: 4}, tables=SINES, globals={0x1F78AA0: 0x5A5A, 0x1FFBCA4: 0x3000, 0x205684C: 0, 0x205614C: LANDING, 0x20567F4: 0x7400, 0x20567F8: 0},
         stubs={0xC12050: Stub('MoveActor', 5, fell), 0xC14910: Stub('SingleLineCheck', 7, looked_down), 0xB93830: Stub('the box of the pawn', 1, cylinder), 0xF2DFE0: Stub('IsHumanControlled', 0, lambda m, this, args, human=human: human),
                0x10FC960: Stub('the default landing', 1, lambda m, this, args: m.objects['landing']), 0xEF36F0: Stub('SetTimer', 5, timer), 0xEFE520: Stub('the blow', 5, blow), 0xEFF5A0: Stub('processLanded', 6, landed), 0xFA6B60: Stub('NotifyJumpApex', 0, told('NotifyJumpApex')),
                0xEFA060: Stub('StuckOnPawn', 1, told('StuckOnPawn')), 0x12BA050: Stub('OffsetMeshXY', 4, lambda m, this, args: 0), 0x11F9620: Stub('is it a material of the game', 0, first_word)},
         near={**{k: 2e-3 for k, _ in out3('self.Location')}, **{k: 2e-2 for k, _ in out3('self.Velocity')}, **{k: 1e-3 for k, _ in out3('self.Acceleration')}, **{k: 1e-2 for i in range(LOOKS) for side in ('start', 'end') for k, _ in out3(f't{i}.{side}')}},
         note='the world answers from the case. No water. What follows the landing and the blow are other functions')


# Is she near enough and in front of a policeman: then the lines of sight are asked, a function with its own case.
def before_him(v, r):
    turn, reach = r.uniform(-math.pi, math.pi), real(v['pawn.SightRadius'])
    far = reach * r.choice([r.random(), r.uniform(.98, 1.02), r.uniform(0, 2)])
    up = r.uniform(-.4, .4)
    v['pawn.Rotation+4'] = int((turn + r.uniform(-2.2, 2.2)) * 32768 / math.pi) & 0xFFFF
    v.update({f'her.Location+{n}': bits(real(v[f'pawn.ViewPointLocation+{n}']) + far * x) for n, x in zip(XYZ, (math.cos(up) * math.cos(turn), math.cos(up) * math.sin(turn), math.sin(up)))})


case('sight_cone', 0x11E8850, 0x11E8B19, 'src/core/me_ai.cpp:842', {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'her': 'TdPlayerPawn'},
     [F('self.bLOSflag', 'b'), F('self.Enemy', 'r:her', choices=[0, 0, 0, 1]), F('self.Pawn', 'r:pawn', choices=[1, 1, 1, 0]), *axes('pawn.ViewPointLocation', -5000, 5000, far=False), *axes('her.Location', -5000, 5000, far=False), F('pawn.Rotation', 'i', -9000, 9000, far=False), F('pawn.Rotation+4', 'i', -32768, 32767, far=False),
      F('pawn.Rotation+8', 'i', choices=[0]), F('pawn.SightRadius', 'f', choices=[bits(9000.), bits(5000.)]), F('pawn.PeripheralVision', 'f', choices=[bits(-.2), bits(-1.), bits(.5)])],
     [('ret', 'b'), ('self.bLOSflag', 'b')], title='ATdAIController::vf_344, may he see her', args=['&her', 0], host_args=[], ret='b', shape=before_him, refs={'self.myPawn': 'pawn'},
     code=[(0xFA3850, 0xFA3855), (0xF2E060, 0xF2E063), TURNED, MATRIX, (0x4250E0, 0x42519E)], tables=SINES, stubs={0x11EBAA0: Stub('the lines of sight', 4, lambda m, this, args: 1)}, note='answers whether the lines of sight are asked, 0x011ebaa0')


# The man who shoots from the helicopter of the last chapter: he aims at her from 50 units above his centre.
case('heli_sniper', 0x11EB420, 0x11EB528, 'src/core/me_sp01.cpp:777', {'self': 'TdAI_HeliSniper', 'pawn': 'TdBotPawn:TdBotPawnNoPhysics', 'her': 'TdPlayerPawn'},
     [*axes('pawn.Location', -5000, 5000, far=False), *axes('her.Location', -5000, 5000, far=False), F('pawn.Rotation', 'i', -9000, 9000), F('pawn.Rotation+4', 'i', -70000, 70000), F('pawn.Rotation+8', 'i', -9000, 9000), F('pawn.bDeleteMe', 'b', choices=[0])],
     [(f'{k}+{n}', 'i') for k in ('self.AimingRotation', 'pawn.DesiredRotation', 'self.Rotation') for n in XYZ] + [('pawn.LegRotation', 'i')], title='ATdAI_HeliSniper::vf_398, his aim', args=[], host_args=[],
     refs={'self.myPawn': 'pawn', 'self.Pawn': 'pawn', 'self.Player': 'her'}, code=[(0x116E670, 0x116E6CE)], near={'self.AimingRotation+0': 1, 'self.AimingRotation+4': 1})

# His pawn never gets any physics.
case('no_physics', 0x12334D0, 0x12334F8, 'src/core/natives_engine.cpp:7466', {'self': 'TdBotPawn:TdBotPawnNoPhysics', 'cylinder': 'CylinderComponent'},
     [F('to', 'y', 0, 15), F('self.Physics', 'y', 0, 15), F('self.bStatic', 'b', choices=[0]), F('self.bDeleteMe', 'b', choices=[0]), F('self.Location+8', 'f', -9000, 9000), F('cylinder.CollisionHeight', 'f', 0, 100),
      F('self.bIsWallWalking', 'b'), F('self.NewFloorSmooth', 'f', -9, 9), F('self.EnterFallingHeight', 'f', -9, 9), F('self.AnimLockRefCount', 'y', 0, 9)],
     [('self.Physics', 'y'), ('self.bIsWallWalking', 'b'), ('self.NewFloorSmooth', 'f'), ('self.EnterFallingHeight', 'f'), ('self.AnimLockRefCount', 'y')], title='ATdBotPawnNoPhysics::setPhysics', args=['to', 0, 0, 0, bits(1.)],
     refs={'self.CylinderComponent': 'cylinder', 'self.CollisionComponent': 'cylinder'}, code=[(0x12B0CA0, 0x12B0D56)], globals={0x20567F8: 0, 0x20567F4: 0},
     stubs={0xEF02E0: Stub('ClearTimer', 3, lambda m, this, args: 0), 0xEFA9E0: Stub('AActor::setPhysics', 5, lambda m, this, args: m.uc.mem_write(this + 0x68, bytes([args[0] & 255])))}, note='what AActor::setPhysics does with the base is not part of it')


# What a guard does when he starts a link with a move: he prepares the move and the script starts it.
HEARD = {0x7600: ('TdShortJump', 0x2055A7C, ()), 0x7601: ('TdMediumJump', 0x2055A74, ()), 0x7602: ('TdLongJump', 0x2055A6C, ()), 0x7603: ('TdGrabHeave', 0x2055A5C, ()),
         0x7604: ('TdVaultOver', 0x2055A8C, ()), 0x7605: ('SwitchHeavyLightWeapon', 0x20555E8, ()), 0x7606: ('StopSlide', 0x2055A4C, ()),
         0x7607: ('SetPreciseLocation', 0x205575C, [*[(f'PreciseLocationToReach+{n}', n, 'f') for n in XYZ], ('InterpMode', 12, 'y'), ('PreciseLocationSpeedToUse', 16, 'f')]),
         0x7608: ('SetPreciseRotation', 0x2055764, [*[(f'PreciseRotationToReach+{n}', n, 'i') for n in XYZ], ('PreciseRotationTimeToUse', 12, 'f')]),
         0x7609: ('Slide', 0x2055A3C, [(f'EndTarget+{n}', n, 'f') for n in XYZ]), 0x760A: ('SetMove', 0x20555D0, [('NewMove', 0, 'y')])}


def hears(m, this, args):
    name, _, parms = HEARD[args[0]]
    m.log[f'event.{name}'] = m.log.get(f'event.{name}', 0) + 1
    for key, at, kind in parms:
        size = 1 if kind == 'y' else 4
        m.log[f'event.{name}.{key}'] = int.from_bytes(m.uc.mem_read(args[1] + at, size), 'little')


def heard(*names):
    return [x for name, _, parms in HEARD.values() if name in names for x in [(f'event.{name}', 'i'), *[(f'event.{name}.{key}', kind) for key, _, kind in parms]]]


def wall_ahead(m, this, args):
    looked(m, this, args)
    return 0 if m.log['values']['t0.hit'] else 1


def on_the_way(v, r):
    """The guard is near the start of the link and looks at its end."""
    turn, far, rise = r.uniform(-math.pi, math.pi), r.choice([r.uniform(50, 1000), r.uniform(440, 520), r.uniform(600, 700)]), r.choice([r.uniform(-12, 12), r.uniform(-600, 600), 0.])
    base = [r.uniform(-3000, 3000) for _ in XYZ]
    end = [base[0] + far * math.cos(turn), base[1] + far * math.sin(turn), base[2] + rise]
    for keys, place in ((('pawn.Location', 'node.Location', 'spec.StartLocation', 'node.StartLocation'), base), (('goal.Location', 'spec.EndLocation', 'node.EndLocation'), end)):
        for key in keys:
            for n, x in zip(XYZ, place):
                if f'{key}+{n}' in v:
                    v[f'{key}+{n}'] = bits(x + (0 if key == 'pawn.Location' or key == 'goal.Location' else r.uniform(-30, 30)))
    if 't0.time' in v:
        lean = turn + math.pi + r.uniform(-.6, .6)
        up = r.choice([0., 0., r.uniform(-.2, .2)])
        v.update({f't0.normal+{n}': bits(x) for n, x in zip(XYZ, (math.cos(lean) * math.cos(up), math.sin(lean) * math.cos(up), math.sin(up)))})


def link(name, at, end, node, moves, inputs, outputs, says, **k):
    """`moves`: the number of a move, its label and its class. The script tells only the classes of the moves, so the casts answer by label."""
    casts = k.pop('casts')
    objects = {'spec': f'TdReachSpec_{name}', 'bot': 'TdAIController', 'pawn': 'TdBotPawn', 'node': node, 'goal': 'NavigationPoint', 'weapon': 'TdWeapon', 'cylinder': 'CylinderComponent', 'post': 'CylinderComponent',
               **{label: cls for _, label, cls in moves}}
    case(f'link_{name.lower()}', at, end, 'src/core/me_parkour.cpp:2543', objects,
         [F('bot.bSliding', 'b'), F('bot.bCheckForLedges', 'b'), F('pawn.MyWeapon', 'r:weapon', choices=[0, 1, 1]), F('weapon.WeaponType', 'y', 0, 2), F('node.bStopAfterMove', 'b'), F('pawn.VelocityMagnitude2D', 'f', 60, 800, far=False),
          F('cylinder.CollisionRadius', 'f', 20, 40, far=False), F('cylinder.CollisionHeight', 'f', 40, 95, far=False), *inputs],
         [('bot.bCheckForLedges', 'b'), *outputs, *heard(*says)], title=f'UTdReachSpec_{name}::vf_11C', this='spec', args=['&bot'], host_args=[], host='guard_link', shape=on_the_way,
         refs={'spec.Start': 'node', 'spec.End': 'goal', 'bot.Pawn': 'pawn', 'bot.myPawn': 'pawn', 'pawn.CylinderComponent': 'cylinder', 'pawn.CollisionComponent': 'cylinder', 'node.CylinderComponent': 'post', **{f'pawn.Moves[{n}]': label for n, label, _ in moves}},
         arrays={'pawn.Moves': 72}, code=[(0x12B0900, 0x12B0914), (0x1239C10, 0x1239C9E), (0x1239BE0, 0x1239C0E), (0x1239CA0, 0x1239CCE), (0x123A0D0, 0x123A162), (0x123A190, 0x123A1EE), (0x123A1F0, 0x123A255),
                                          (0x123D620, 0x123D68E), (0x116E670, 0x116E6CE), (0x48DAB0, 0x48DB0D), (0xF96420, 0xF9644A), *k.pop('code', [])],
         globals={0x1FFBCA4: 0x3000, **{a: n for n, (_, a, _) in HEARD.items()}, **{a + 4: 0 for _, a, _ in HEARD.values()}},
         stubs={0x11F1CE0: is_a('TdAIController', 'bot'), 0x11C3390: is_a('TdPawn', 'pawn'), **{cast: is_a(labels[0], *labels) for cast, *labels in casts}, 0xC14910: Stub('SingleLineCheck', 7, wall_ahead),
                0x11090D0: Stub('find a script function', 3, lambda m, this, args: args[0]), 0xB8E5D0: Stub('run a script function', 3, hears), 0x114AB80: Stub('run a script function', 3, hears),
                0xFA1FD0: Stub('UReachSpec::vf_11C', 1, lambda m, this, args: 1)}, **k)


PULL = [(f'pull.{key}+{n}', 'f') for key in ('MoveStartLocation', 'MoveIntermediateLocation', 'MoveEndLocation') for n in XYZ] + [('pull.bStopAfterMove', 'b')]
PLACES = [*axes('pawn.Location', -3000, 3000), *axes('goal.Location', -3000, 3000)]
WALL_AHEAD = [*axes('pawn.Location', -3000, 3000), *[F(f't0.normal+{n}', 'f', -1, 1, far=False) for n in XYZ], F('t0.time', 'f', 0, .9, far=False), F('t0.hit', 'b', choices=[1, 1, 1, 0])]
SEES = [('event.traces', 'i'), *out3('t0.start'), *out3('t0.end')]
ESTIMATE = {**{k: 1e-3 for k, t in PULL + SEES + [(f'{m}.{key}+{n}', 'f') for m in ('leap', 'run') for key in ('MoveStartLocation', 'MoveEndLocation') for n in XYZ] if t == 'f'},
            **{f'event.SetPreciseLocation.PreciseLocationToReach+{n}': 1e-3 for n in XYZ}, 'event.SetPreciseRotation.PreciseRotationToReach+4': 1, 'event.SetPreciseRotation.PreciseRotationTimeToUse': 1e-5}
link('Jump', 0x1243D00, 0x1244019, 'TdJumpNode', [(20, 'landing', 'TdMove_BotLanding'), (64, 'short', 'TdMove_JumpBot_Base'), (65, 'medium', 'TdMove_JumpBot_Base'), (66, 'long', 'TdMove_JumpBot_Base')],
     [*PLACES, F('spec.MustJump', 'b', choices=[1, 1, 1, 0]), *axes('pawn.Velocity', -500, 500), F('landing.bStopAfterMove', 'b'), *[F(f'{k}.bDoAnticipation', 'b') for k in ('short', 'medium', 'long')], F('node.MaxShortJump', 'f', choices=[bits(480.)]), F('node.MaxMediumJump', 'f', choices=[bits(650.)]), F('node.ForcedSpeed', 'f', choices=[bits(720.), bits(500.)])],
     [('landing.JumpLength', 'y'), ('landing.bStopAfterMove', 'b'), *[(f'{k}.{f}', t) for k in ('short', 'medium', 'long') for f, t in (('bDoAnticipation', 'b'), ('ForcedSpeed', 'f'))]],
     ('TdShortJump', 'TdMediumJump', 'TdLongJump', 'SwitchHeavyLightWeapon', 'StopSlide'), casts=[(0x11EB840, 'node'), (0x123CD50, 'landing'), (0x123CDB0, 'short', 'medium', 'long')],
     code=[(0x1239FA0, 0x1239FA8), (0x1240E00, 0x1240E07)])
OVER = [(f'over.{key}+{n}', 'f') for key in ('StartLocation', 'EndLocation', 'HandLocation') for n in XYZ] + [('over.bVaultOnto', 'b'), ('over.bHighVault', 'b'), ('over.bStopAfterMove', 'b')]
link('Vault', 0x12442A0, 0x124440C, 'TdMoveNode_Vault', [(9, 'over', 'TdMove_VaultBot')],
     [*axes('node.Location', -3000, 3000), *axes('spec.HandPlantLocation', -3000, 3000), *axes('spec.LandingLocation', -3000, 3000), F('spec.bVaultOnto', 'b'), F('spec.bHighVault', 'b'), F('over.bVaultOnto', 'b'), F('over.bHighVault', 'b'), F('over.bStopAfterMove', 'b'), F('post.CollisionHeight', 'f', 20, 100, far=False)], OVER,
     ('TdVaultOver', 'SwitchHeavyLightWeapon', 'StopSlide'), casts=[(0x1243290, 'node'), (0x123CE10, 'over')])
SPEC_ENDS = [*axes('spec.StartLocation', -3000, 3000, far=False), *axes('spec.EndLocation', -3000, 3000, far=False)]
link('GrabHeave', 0x1244460, 0x124485B, 'TdMoveNode_GrabHeave', [(10, 'pull', 'TdMove_GrabPullUpBot'), (68, 'reach', 'TdMove_StandGrabHeaveBot')],
     [*SPEC_ENDS, *axes('spec.HandPlantLocation', -3000, 3000, far=False), F('reach.WallDistance', 'f', 100, 180, far=False), F('pull.bStopAfterMove', 'b')],
     [*[(f'reach.{key}+{n}', 'f') for key in ('GrabLocation', 'StartLocation', 'EndLocation') for n in XYZ], *PULL], ('TdGrabHeave', 'SwitchHeavyLightWeapon', 'StopSlide'),
     casts=[(0x11EB960, 'node'), (0x123CE70, 'reach'), (0x123CED0, 'pull')], near={k: 5e-4 for k, t in PULL if t == 'f'})
link('JumpIntoGrab', 0x12459C0, 0x1246277, 'TdMoveNode_JumpIntoGrab', [(10, 'pull', 'TdMove_GrabPullUpBot'), (67, 'leap', 'TdMove_JumpIntoGrabBot')],
     [*WALL_AHEAD, *SPEC_ENDS, F('node.bForceSpeed', 'b'), F('node.InitialSpeed', 'f', 300, 720, far=False), F('leap.bDebugMove', 'b', choices=[0]), F('pull.bDebugMove', 'b', choices=[0]), F('pull.bStopAfterMove', 'b')],
     [*[(f'leap.{key}+{n}', 'f') for key in ('MoveStartLocation', 'MoveEndLocation') for n in XYZ], *PULL, *SEES], ('SetPreciseLocation', 'SetPreciseRotation', 'SetMove', 'StopSlide'),
     near=ESTIMATE, casts=[(0x1243350, 'node'), (0x123CF90, 'leap'), (0x123CED0, 'pull')])
link('Wallrun', 0x1244D80, 0x1245754, 'TdMoveNode_WallRun', [(10, 'pull', 'TdMove_GrabPullUpBot'), (40, 'run', 'TdMove_WallRunBot')],
     [*WALL_AHEAD, *axes('node.StartLocation', -3000, 3000, far=False), *axes('node.EndLocation', -3000, 3000, far=False), F('bot.MoveTimer', 'f', 0, 9), F('run.bDebugMove', 'b', choices=[0]), F('pull.bDebugMove', 'b', choices=[0]), F('pull.bStopAfterMove', 'b')],
     [*[(f'run.{key}+{n}', 'f') for key in ('MoveStartLocation', 'MoveEndLocation') for n in XYZ], *PULL, *SEES, ('bot.MoveTimer', 'f')], ('SetPreciseLocation', 'SetPreciseRotation', 'SetMove', 'StopSlide'),
     near=ESTIMATE, casts=[(0x12432F0, 'node'), (0x123CF30, 'run'), (0x123CED0, 'pull')])
link('Slide', 0x1244020, 0x124408E, 'TdMoveNode_Slide', [], PLACES, [], ('Slide', 'StopSlide'), casts=[(0x1243230, 'node')])

case('link_walk', 0x123D620, 0x123D68E, 'src/core/me_parkour.cpp:2543', {'spec': 'TdReachSpec', 'bot': 'TdAIController', 'pawn': 'TdBotPawn', 'node': 'NavigationPoint', 'goal': 'NavigationPoint'}, [F('bot.bSliding', 'b'), F('bot.bCheckForLedges', 'b')],
     [('bot.bCheckForLedges', 'b'), *heard('StopSlide')], title='UTdReachSpec::vf_11C, a link without a move', this='spec', args=['&bot'], host_args=[], host='guard_link', refs={'spec.Start': 'node', 'spec.End': 'goal'},
     globals={0x2055A4C: 0x7606, 0x2055A50: 0}, stubs={0x11F1CE0: is_a('TdAIController', 'bot'), 0x11090D0: Stub('find a script function', 3, lambda m, this, args: args[0]), 0xB8E5D0: Stub('run a script function', 3, hears),
                                                      0xFA1FD0: Stub('UReachSpec::vf_11C', 1, lambda m, this, args: 1)}, note='what UReachSpec::vf_11C does about something in the way, 0x00fa1fd0, is not part of it')


# The speed of a runner who comes to the end of a roof, or to a node of a move.
def to_the_edge(v, r):
    turn, far, gone = r.uniform(-math.pi, math.pi), r.uniform(150, 1500), r.uniform(0, 1.2)
    a = [r.uniform(-3000, 3000) for _ in XYZ]
    b = [a[0] + far * math.cos(turn), a[1] + far * math.sin(turn), a[2] - r.uniform(60, 700)]
    here = [x + (y - x) * gone + r.uniform(-20, 20) for x, y in zip(a, b)]
    for key, place in (('from.Location', a), ('to.Location', b), ('self.Location', here), ('node.Location', [x + r.uniform(-90, 90) for x in b])):
        v.update({f'{key}+{n}': bits(x) for n, x in zip(XYZ, place)})
    for key in ('link', 'next', 'path'):
        v[f'{key}.DropOffDistance'] = bits(r.uniform(.3, 1) * far)
    start, last = r.uniform(0, 100), r.uniform(.05, 1.5)
    v['now'] = bits(start + r.uniform(-.1, 1.2) * last if r.random() < .9 else start)
    first, goal = r.uniform(0, 600), r.uniform(200, 900)
    so_far = r.uniform(0, 1)
    v.update({f'self.InterpolationInformation+{n}': bits(x) for n, x in zip(range(0, 20, 4), (first + (goal - first) * so_far, start, start + last, first, goal))})


RUNNER = {'self': 'TdBotPawn', 'bot': 'TdAIController', 'from': 'NavigationPoint', 'to': 'NavigationPoint', 'node': 'TdJumpNode', 'link': 'TdReachSpec', 'next': 'TdReachSpec', 'path': 'TdReachSpec'}
RUNNER_REFS = {'self.myController': 'bot', 'bot.myPawn': 'self', 'bot.Pawn': 'self', 'bot.RouteCache[0]': 'node', 'bot.RouteCache[1]': 'to', 'link.Start': 'from', 'link.End': 'to', 'next.Start': 'node', 'next.End': 'to', 'path.Start': 'from', 'path.End': 'to',
           'from.PathList[0]': 'link', 'node.PathList[0]': 'next'}
RUNNER_LISTS = {'bot.RouteCache': 2, 'from.PathList': 1, 'node.PathList': 1}
RUNNER_CODE = [(0x11ECC20, 0x11ECE21), (0x11ECE30, 0x11ECF2E), (0x123B7F0, 0x123B93E), (0x1239F90, 0x1239F9C), (0x1232570, 0x123261E), (0xEAB0B0, 0xEAB0F7), (0x1239FA0, 0x1239FA8), (0x1240E00, 0x1240E07)]
RUNNER_STUBS = {0x11EB8A0: is_a('TdReachSpec', 'link', 'next', 'path'), 0x11EB900: is_a('TdMoveNode', 'node'), 0x5960A0: is_a('NavigationPoint', 'to'),
                0xB83190: Stub('time', 0, lambda m, this, args: real(m.log['values']['now']), 'f'), 0xB822D0: Stub('gravity', 0, lambda m, this, args: real(m.log['values']['gravity']), 'f')}
RUNNING = [F('now', 'f', 0, 100), F('gravity', 'f', choices=[bits(-520.), bits(-1040.)]), F('limit', 'f', choices=[bits(720.)]), F('self.ThisTick', 'f', choices=[bits(.02)]), F('self.bCanDoTakedownMoves', 'b', choices=[1, 1, 1, 1, 1, 0]), F('self.Physics', 'y', choices=[1, 1, 1, 1, 2]), F('self.MovementState', 'y', choices=[1, 1, 1, 1, 20, 42, 43]),
      *axes('self.Velocity', -700, 700, far=False), F('self.VelocityMagnitude2D', 'f', 0, 700), F('self.bIsAccelerating', 'b'), *[F(f'self.InterpolationInformation+{n}', 'f', 0, 900, far=False) for n in range(0, 20, 4)],
      F('self.Anchor', 'r:from', choices=[0, 1, 1]), F('bot.MoveTarget', 'r:to', choices=[0, 1, 1, 1]), F('bot.CurrentPath', 'r:path', choices=[0, 1, 1]), F('node.ForcedSpeed', 'f', choices=[bits(720.), bits(500.)]), F('node.Destination', 'r:to', choices=[0, 1, 1]),
      *[F(f'{k}.reachFlags', 'i', choices=[1, 9, 9]) for k in ('link', 'next')], *[F(f'{k}.DropOffDistance', 'f', 0, 900, far=False) for k in ('link', 'next', 'path')], *[x for k in ('self', 'from', 'to', 'node') for x in axes(f'{k}.Location', -3000, 3000, far=False)]]
case('runner_velocity', 0x1233C10, 0x1233F0F, 'src/core/me_path.cpp:1287',
     RUNNER,
     RUNNING,
     [*out3('self.Velocity'), ('self.bIsAccelerating', 'b'), *[(f'self.InterpolationInformation+{n}', 'f') for n in range(0, 20, 4)]], title='ATdBotPawn::vf_410, the speed of a runner at an edge', args=[bits(.02), 'limit', 0, 0, 0, 0, 0], host_args=[], shape=to_the_edge,
     refs=RUNNER_REFS, arrays=RUNNER_LISTS,
     code=RUNNER_CODE, globals={0x1FFBCA4: 0x3000},
     stubs={0x12B3050: Stub('ATdPawn::vf_410', 7, lambda m, this, args: 0), **RUNNER_STUBS},
     near={f'self.Velocity+{n}': 2e-4 for n in XYZ}, note='the velocity of every pawn, 0x012b3050, is another row')


def fixed(**k):
    """The inputs of the runner, with some of them held."""
    held = {a.replace('__', '.'): v for a, v in k.items()}
    return [F(f.key, f.kind, choices=[held[f.key]]) if f.key in held else f for f in RUNNING if not f.key.startswith(('self.Interpolation', 'self.Velocity+', 'self.ThisTick')) and f.key not in ('limit', 'now', 'self.bIsAccelerating')]


def to_a_link(v, r):
    row = {}
    to_the_edge(row, r)
    v.update({k: x for k, x in row.items() if k in v})


AT_THE_EDGE = dict(refs=RUNNER_REFS, arrays=RUNNER_LISTS, code=RUNNER_CODE, globals={0x1FFBCA4: 0x3000}, stubs=RUNNER_STUBS, shape=to_a_link)
case('should_force_speed', 0x11ECC20, 0x11ECE21, 'src/core/me_path.cpp:1073', RUNNER, fixed(), [('ret', 'b')], title='ATdAIController::ShouldForceSpeed', this='bot', args=[], host_args=[], ret='b', **AT_THE_EDGE)
case('forced_speed', 0x11ECE30, 0x11ECF2E, 'src/core/me_path.cpp:1073', RUNNER,
     fixed(self__bCanDoTakedownMoves=1, self__Physics=1, self__MovementState=1, bot__CurrentPath=0, node__Destination=1), [('ret', 'f'), *out3('place')], title='ATdAIController::GetForcedSpeed', this='bot',
     args=['&place'], host_args=[], ret='f', blocks={'place': 12}, note='asked only when ShouldForceSpeed says yes', **AT_THE_EDGE)
FALL = [F('gravity', 'f', choices=[bits(-520.), bits(-1040.)]), F('link.DropOffDistance', 'f', 0, 900, far=False), *axes('from.Location', -3000, 3000, far=False), *axes('to.Location', -3000, 3000, far=False)]
FALLS = {k: RUNNER[k] for k in ('link', 'from', 'to')}
case('link_speed', 0x123B7F0, 0x123B93E, 'src/core/me_path.cpp:1058', FALLS, FALL, [('ret', 'f'), *out3('place')], title='UTdReachSpec::vf_148, the speed for a fall', this='link', args=['&place'], host_args=[], ret='f', blocks={'place': 12},
     refs={'link.Start': 'from', 'link.End': 'to'}, globals={0x1FFBCA4: 0x3000}, stubs={0xB822D0: RUNNER_STUBS[0xB822D0]}, shape=to_a_link)
case('link_falls', 0x1239F90, 0x1239F9C, 'src/core/me_path.cpp:1053', {'link': 'TdReachSpec'}, [F('link.reachFlags', 'i', 0, 255)], [('ret', 'b')], title='UTdReachSpec::vf_144, a link that goes down', this='link', args=[0], host_args=[], ret='b')

# What the end of a landing asks: how many points are left, whether he must walk to the next one, how far the way goes on.
case('points_left', 0x11E7FB0, 0x11E7FC3, 'src/core/me_ai.cpp:td_points_left', {'self': 'TdAIController', 'goal': 'NavigationPoint'}, [F('route+548', 'i', 0, 60, far=False), F('route+1268', 'i', choices=[0, 1])], [('ret', 'i')],
     title='ATdAIController::PointsLeftInPath', this='route', ret='i', host_args=[], blocks={'route': 1280}, note='route+548 is the count of RouteCache and route+1268 is MoveGoal')


def script_corner(v, r):
    """The legs of three nodes near the limits of the rule: his way to the first, and two corners."""
    if r.random() < .1:
        return
    turn, at = r.uniform(-math.pi, math.pi), [real(v[f'pawn.Location+{n}']) for n in XYZ]
    first = turn
    for k in range(3):
        far = r.choice([r.uniform(3, 60), r.uniform(5, 700), r.choice([300., 350., 400., 450., 500.]) + r.uniform(-25, 25)])
        at = [at[0] + far * math.cos(turn), at[1] + far * math.sin(turn), at[2] + r.choice([0., r.uniform(-60, 60)])]
        for n, x in zip(XYZ, at):
            v[f'node{k}.Location+{n}'] = bits(x)
            if not k:
                v[f'bot.Destination+{n}'] = bits(x)
        turn += r.choice([0., math.acos(r.choice([.7, .5, .2, -.1, -.3, -.5])) * r.choice([1, -1]) + r.uniform(-.05, .05), r.uniform(-math.pi, math.pi)])
    heading = first + r.choice([0., r.uniform(-.4, .4), r.uniform(-math.pi, math.pi)])
    v.update({'pawn.DirectionOfMovement+0': bits(math.cos(heading)), 'pawn.DirectionOfMovement+4': bits(math.sin(heading)), 'pawn.DirectionOfMovement+8': 0})


for head, tail in (('PathNode', ''), ('TdMoveNode_GrabHeave', '_from_ledge')):
    KINDS = {'node0': head, 'node1': 'TdMoveNode_Vault', 'node2': 'TdMoveNode_Vault'}
    case('script_forced_to_walk' + tail, 0x11ED320, 0x11ED909, 'src/core/me_path.cpp:forced_to_walk', {'bot': 'TdAIController', 'pawn': 'TdBotPawn', **KINDS},
         [F('offset', 'i', choices=[0, 1, 1, 1, 2, 3]), *axes('pawn.Location', -3000, 3000, far=False), *axes('bot.Destination', -3000, 3000, far=False), *[f for k in KINDS for f in axes(f'{k}.Location', -3000, 3000, far=False)],
          *axes('pawn.DirectionOfMovement', -1, 1, far=False), F('pawn.CurrentWalkingState', 'y', choices=[0, 1, 2, 3, 4, 4]), *[F(f'{k}.bNeedsVelocityToTrigger', 'b', choices=[0, 1, 1, 1]) for k in KINDS], *[F(f'{k}.bForceWalkToStartNode', 'b', choices=[0, 0, 0, 1]) for k, c in KINDS.items() if c.startswith('TdMoveNode')]],
         [('ret', 'b')], title='ATdAIController::IsForcedToWalkToNextNode, as the script asks', this='bot', args=['offset'], ret='b', host='forced_walk_native', host_args=[], shape=script_corner,
         refs={'bot.Pawn': 'pawn', 'bot.myPawn': 'pawn', 'pawn.Controller': 'bot', 'pawn.myController': 'bot', **{f'bot.RouteCache[{k}]': f'node{k}' for k in range(3)}}, arrays={'bot.RouteCache': 3}, code=[(0x11E7C00, 0x11E7C9B)],
         stubs={0x11EB960: is_a('TdMoveNode_GrabHeave', *[k for k, c in KINDS.items() if c == 'TdMoveNode_GrabHeave']), 0x11EB900: is_a('TdMoveNode', *[k for k, c in KINDS.items() if c.startswith('TdMoveNode')])})


def placed(m, this, args):
    m.uc.mem_write(args[0] + 0xE8, bytes(m.uc.mem_read(args[1], 12)))
    return 1


def side_ray(m, this, args):
    looked(m, this, args)
    n = m.log['event.traces'] - 1
    m.uc.mem_write(args[0] + 4, struct.pack('<I', m.objects['wall'] if m.log['values'][f't{n}.hit'] else 0))
    return 0


def short_way(v, r):
    if r.random() < .06:  # nowhere to go, or exactly one unit
        step = r.choice([0., 0., 1., -1.])
        v.update({'start+0': bits(float(r.randint(-900, 900)))})
        v.update({'end+0': bits(real(v['start+0']) + step), 'end+4': v['start+4'], 'end+8': v['start+8']})


SIDES = [f for k in ('t0', 't1') for f in (F(f'{k}.hit', 'b', choices=[0, 0, 1]), F(f'{k}.time', 'f', 0, .9, far=False), *[F(f'{k}.normal+{n}', 'f', -1, 1, far=False) for n in XYZ])]
case('reachable_from', 0x11E9C00, 0x11E9C7B, 'src/core/me_navigation.cpp:me_bot_clear_way_from', {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'cylinder': 'CylinderComponent', 'wall': 'StaticMeshActor'},
     [*axes('start', -3000, 3000, far=False), *axes('end', -3000, 3000, far=False), *axes('pawn.Location', -3000, 3000, far=False), F('cylinder.CollisionRadius', 'f', 20, 60, far=False), *SIDES],
     [('ret', 'b'), ('event.traces', 'i'), *[x for k in ('t0', 't1') for e in ('start', 'end') for x in out3(f'{k}.{e}')], *out3('pawn.Location')], title='ATdAIController::PointReachableFrom', this='self',
     args=[*[f'{k}+{n}' for k in ('start', 'end') for n in XYZ]], ret='b', host_args=[], shape=short_way, near={f'{k}.{e}+{n}': 5e-4 for k in ('t0', 't1') for e in ('start', 'end') for n in XYZ}, refs={'self.Pawn': 'pawn', 'pawn.CylinderComponent': 'cylinder', 'pawn.CollisionComponent': 'cylinder'}, code=[(0x11E91F0, 0x11E9550)], globals={0x1FFBCA4: 0x3000},
     stubs={0xC15290: Stub('FarMoveActor', 5, placed), 0xC14910: Stub('SingleLineCheck', 7, side_ray)}, note='the PC puts him at the start and back again; ours asks from there')


# The landing: the look for a floor, the way out of a floor that is not there, and what the scripts hear.
def spot_found(m, this, args):
    """FindSpot: the place of the case, near the pawn or the same."""
    if not m.log['values']['spot.found']:
        return 0
    at = words(m, args[1])
    m.uc.mem_write(args[1], struct.pack('<3f', *(real(bits(a + real(m.log['values'][f'spot+{n}']))) for a, n in zip(at, XYZ))))
    for n, x in zip(XYZ, words(m, args[0])):
        m.log[f'event.box+{n}'] = bits(x)
    return 1


def thrown(m, this, args):
    n = m.log['event.draws'] = m.log.get('event.draws', 0) + 1
    return m.log['values'][f'draw{n - 1}']


def hurt(m, this, args):
    m.log['event.TakeDamage'] = m.log.get('event.TakeDamage', 0) + 1
    m.log['event.TakeDamage.Damage'] = args[0]


def heard(name, then=None):
    def run(m, this, args):
        m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
        if m.log['values']['stops'] == then:
            m.uc.mem_write(this + 0x68 if name == 'Landed' else m.objects['self'] + 0x68, bytes([m.log['values']['becomes']]))
        return m.log['values']['answer.NotifyLanded'] if name == 'NotifyLanded' else 0
    return run


def few_inches(v, r):
    if r.random() < .3:
        v.update({f'spot+{n}': 0 for n in XYZ})
    if r.random() < .3:
        size = r.choice([0., 1., 1e-5, 5e-5, 2e-4])
        v.update({f'self.Acceleration+{n}': bits(x) for n, x in zip(XYZ, (size, 0., 0.))})


case('landing', 0xEFF5A0, 0xEFFBBF, 'src/core/movement.cpp:landed', {'self': 'TdPlayerPawn', 'brain': 'TdPlayerController', 'cylinder': 'CylinderComponent', 'thing': 'StaticMeshActor'},
     [*axes('normal', -1, 1, far=False), F('left', 'f', 0, 2e-4, far=False), F('iteration', 'i', 0, 7, far=False), F('spot.found', 'b', choices=[0, 1, 1, 1]), *axes('spot', -20, 20, far=False), F('draw0', 'i', 0, 32767, far=False), F('draw1', 'i', 0, 32767, far=False),
      F('self.FailedLandingCount', 'i', choices=[0, 0, 7, 148, 149, 150, 198, 199, 249, 299, 300, 301]), F('stops', 'i', choices=[0, 0, 0, 1, 2]), F('becomes', 'y', choices=[0, 1, 4]), F('answer.NotifyLanded', 'b', choices=[0, 0, 0, 1]), F('t0.hit', 'b'), F('t0.time', 'f', 0, 1, far=False), *axes('t0.normal', -1, 1, far=False),
      F('self.Physics', 'y', choices=[2]), F('self.PhysicsVolume', 'r:thing', choices=[0]), F('self.AnimLockRefCount', 'y', choices=[0, 3]), F('self.NewFloorSmooth', 'f', 0, 1, far=False), F('self.Base', 'r:thing', choices=[0]), F('self.bIsWallWalking', 'b', choices=[0]), F('self.EnterFallingHeight', 'f', choices=[0]), F('self.Health', 'i', choices=[100, 100, 1, 0, -5 & 0xFFFFFFFF]), *axes('self.Location', -3000, 3000, far=False), *axes('self.Velocity', -900, 900, far=False), *axes('self.Acceleration', -3000, 3000, far=False),
      F('self.GroundSpeed', 'f', choices=[bits(720.), bits(400.)]), F('self.JumpZ', 'f', choices=[bits(630.), bits(.5), bits(-3.)]), F('self.bCollideWorld', 'b', choices=[1]), F('self.bCollideComplex', 'b', choices=[0]), F('self.bLockBase', 'b', choices=[1]), F('self.bDeleteMe', 'b', choices=[0]), F('self.bStatic', 'b', choices=[0]), F('brain.bNotifyPostLanded', 'b'),
      F('cylinder.CollisionRadius', 'f', 20, 40, far=False), F('cylinder.CollisionHeight', 'f', 40, 95, far=False), *axes('cylinder.Translation', -5, 5, far=False)],
     [*out3('self.Location'), *out3('self.Velocity'), *out3('self.Acceleration'), *out3('self.Floor'), ('self.Physics', 'y'), ('self.NewFloorSmooth', 'f'), ('self.AnimLockRefCount', 'y'), ('self.FailedLandingCount', 'i'), ('event.draws', 'i'), ('event.Landed', 'i'), ('event.NotifyLanded', 'i'), ('event.NotifyPostLanded', 'i'), ('event.TakeDamage', 'i'), ('event.TakeDamage.Damage', 'i'), ('event.traces', 'i'),
      *out3('event.box'), *out3('t0.start'), *out3('t0.end'), *out3('t0.extent')],
     title='APawn::vf_1F4, the landing', args=['normal+0', 'normal+4', 'normal+8', '&thing', 'left', 'iteration'], host_args=[], shape=few_inches, refs={'self.CylinderComponent': 'cylinder', 'self.CollisionComponent': 'cylinder', 'self.Controller': 'brain', 'brain.Pawn': 'self'},
     code=[(0xEF9220, 0xEF9260), (0x12B0CA0, 0x12B0D56), (0xEFA9E0, 0xEFABAA)], globals={0x1FFBCA4: 0x3000, 0x1A8B7C8: 0x131173E, 0x1FF8F98: 0x7600, 0x1FF8F9C: 0, 0x20567F4: 0x7400, 0x20567F8: 0}, same_estimate=True,
     stubs={0xC14910: Stub('SingleLineCheck', 7, looked), 0xB93830: Stub('the box of the pawn', 1, cylinder), 0xC14EA0: Stub('FindSpot', 3, spot_found), 0xC15290: Stub('FarMoveActor', 5, placed), 0x131173E: Stub('rand', 0, thrown), 0xAEA770: Stub('the class of the damage', 0, lambda m, this, args: 0),
            0xE07830: Stub('TakeDamage', 17, hurt), 0xEF9F50: Stub('NotifyLanded', 4, heard('NotifyLanded', 1)), 0xEF9960: Stub('Landed', 4, heard('Landed', 2)), 0x12B2550: Stub('SetBase', 8, lambda m, this, args: 0), 0xEF02E0: Stub('ClearTimer', 3, lambda m, this, args: 0), 0x12B0960: Stub('startNewPhysics', 2, lambda m, this, args: 0),
            0x11090D0: Stub('find the event', 3, lambda m, this, args: args[0]), 0xB8E5D0: Stub('run it', 3, told('NotifyPostLanded')), 0x114AB80: Stub('run it', 3, told('NotifyPostLanded'))},
     note='the places of the world, the random numbers and what the scripts do are answers of the case. What the pawn does with the rest of the tick is another function')


def looked_at_crate(m, this, args):
    looked(m, this, args)
    if m.log['values'][f"t{m.log['event.traces'] - 1}.hit"]:
        m.uc.mem_write(args[0] + 4, struct.pack('<I', m.objects['crate']))
    return 0


def stands_on(m, this, args):
    """APawn::SetBase: the actor and the floor. The rest of it has its own case."""
    m.log['event.BaseChange'] = m.log.get('event.BaseChange', 0) + 1
    m.uc.mem_write(this + 0x74, struct.pack('<I', args[0]))
    at = m.layout.fields('TdPlayerPawn')['Floor'][0]
    m.uc.mem_write(this + at, struct.pack('<3I', *args[1:4]))


case('find_base', 0x12B0CA0, 0x12B0D56, 'src/core/movement.cpp:pawn_find_base', {'self': 'TdPlayerPawn', 'cylinder': 'CylinderComponent', 'thing': 'StaticMeshActor', 'crate': 'StaticMeshActor'},
     [F('to', 'y', choices=[0, 1, 1, 1, 2, 2, 3, 4, 5, 7, 8, 9]), F('given', 'b', choices=[0, 0, 1]), *axes('normal', -1, 1, far=False), F('self.Physics', 'y', choices=[0, 1, 2, 2, 2, 4, 7, 12, 13]), F('self.Base', 'r:thing'), *axes('self.Floor', -1, 1, far=False),
      F('t0.hit', 'b', choices=[0, 1, 1]), F('t0.time', 'f', 0, 1, far=False), *axes('t0.normal', -1, 1, far=False), *axes('self.Location', -3000, 3000, far=False), *axes('self.Velocity', -900, 900, far=False), *axes('self.Acceleration', -3000, 3000, far=False),
      F('self.AnimLockRefCount', 'y', choices=[0, 3]), F('self.NewFloorSmooth', 'f', 0, 1, far=False), F('self.bIsWallWalking', 'b'), F('self.EnterFallingHeight', 'f', 0, 100, far=False), F('self.bLockBase', 'b', choices=[0]), F('self.bDeleteMe', 'b', choices=[0]), F('self.bStatic', 'b', choices=[0]), F('self.bMovable', 'b', choices=[1]), *[F(f'{n}.bWorldGeometry', 'b', choices=[1]) for n in ('thing', 'crate')],
      F('self.bCollideWorld', 'b', choices=[1]), F('self.bCollideComplex', 'b', choices=[0]), F('self.PhysicsVolume', 'r:thing', choices=[0]), F('cylinder.CollisionRadius', 'f', 20, 40, far=False), F('cylinder.CollisionHeight', 'f', 40, 95, far=False), *axes('cylinder.Translation', -5, 5, far=False)],
     [('self.Physics', 'y'), ('self.Base', 'r:thing'), ('event.BaseChange', 'i'), *out3('self.Floor'), *out3('self.Velocity'), *out3('self.Acceleration'), ('self.AnimLockRefCount', 'y'), ('self.NewFloorSmooth', 'f'), ('self.bIsWallWalking', 'b'), ('self.EnterFallingHeight', 'f'),
      ('event.traces', 'i'), *out3('t0.start'), *out3('t0.end'), *out3('t0.extent')], title='ATdPawn::setPhysics, AActor::setPhysics and FindBase', args=['to', ('given', 'thing'), 'normal+0', 'normal+4', 'normal+8'], host_args=[],
     refs={'self.CylinderComponent': 'cylinder', 'self.CollisionComponent': 'cylinder'}, code=[(0xEFA9E0, 0xEFABAA), (0xEFA860, 0xEFA9DD)], globals={0x1FFBCA4: 0x3000, 0x20567F4: 0x7400, 0x20567F8: 0},
     stubs={0xC14910: Stub('SingleLineCheck', 7, looked_at_crate), 0xB93830: Stub('the box of the pawn', 1, cylinder), 0x12B2550: Stub('SetBase', 8, stands_on), 0xEF02E0: Stub('ClearTimer', 3, lambda m, this, args: 0)},
     note='what SetBase does with the old and the new base has its own case')


# Which physical material a trace of the scripts names: that of the component, of the body, of the material, or the first of the mesh.
def elements(m):
    lods = m.spans_by_label['lods']
    at = m.objects['mesh'] + 0x3C
    m.uc.mem_write(at, struct.pack('<I', lods))
    m.uc.mem_write(lods, struct.pack('<I', m.spans_by_label['lod']))
    m.allow(at, 4)


# (A StaticMesh has no script class, so the host cannot make one. Any other object stands for it: the two programs read only what
# `elements` writes at 0x3C.)
def label_of(m, at):
    return next(k for k, v in m.objects.items() if v == at)


def surface_of(m, this, args):
    """GetPhysicalMaterial: its own, else that of the material that it is an instance of."""
    label, given = label_of(m, this), m.log['values']
    if given[f'{label}.PhysMaterial']:
        return m.objects[OWN[label]]
    base = PARENT.get(label)
    return m.objects[OWN[base]] if base and given[f'{base}.PhysMaterial'] else 0


OWN = {'worn': 'skin', **{f'slot{i}': f'own{i}' for i in range(3)}, **{f'base{i}': f'deep{i}' for i in range(3)}}
PARENT = {f'slot{i}': f'base{i}' for i in range(3)}
case('trace_material', 0xEF6FF0, 0xEF7056, 'src/core/natives_engine.cpp:me_trace_physical_material',
     {'comp': 'StaticMeshComponent', 'mesh': 'Texture2D', 'actor': 'StaticMeshActor', 'other': 'KActor', 'cover': 'PhysicalMaterial', 'touch': 'PhysicalMaterial', 'worn': 'MaterialInstanceConstant',
      **{k: 'MaterialInstanceConstant' if k[0] == 's' else 'Material' for k in OWN if k != 'worn'}, **{v: 'PhysicalMaterial' for v in OWN.values()}},
     [F('still', 'b', choices=[0, 1, 1, 1]), F('hit+4', 'r:actor', choices=[1]), F('hit+48', 'r:comp', choices=[1]), F('hit+44', 'r:touch', choices=[0, 0, 0, 1]), F('hit+40', 'r:worn', choices=[0, 0, 1]),
      F('comp.PhysMaterialOverride', 'r:cover', choices=[0, 0, 0, 0, 1]), F('lod+216', 'i', choices=[0, 1, 2, 3, 3]), *[F(f'comp.Materials[{i}]', 'r:slot' + str(i), choices=[0, 1, 1]) for i in range(3)],
      F('worn.PhysMaterial', 'r:skin'), *[F(f'{k}.PhysMaterial', f'r:{v}', choices=[0, 0, 1]) for k, v in OWN.items() if k != 'worn'],
      *[F(f'{k}.ReentrantFlag', 'b', choices=[0]) for k in ('worn', *PARENT)]],
     [('info+4', 'r')], title='DetermineCorrectPhysicalMaterial', this=None, blocks={'hit': 0x4C, 'info': 0x20, 'lods': 4, 'lod': 0x100}, readable=['hit', 'lods', 'lod'], args=['&hit', '&info'], host_args=[], setup=elements,
     refs={'comp.StaticMesh': 'mesh', 'actor.StaticMeshComponent': 'comp', 'other.StaticMeshComponent': 'comp', **{f'{k}.Parent': v for k, v in PARENT.items()}}, arrays={'comp.Materials': 3},
     code=[(0xEF6510, 0xEF65F5)], globals={0x1FFA334: 0x4000},
     stubs={0x42DAE0: Stub('is it a StaticMeshActor', 0, lambda m, this, args: first_word(m, this, args) if m.log['values']['still'] else 0),
            'StaticMeshComponent+0x210': Stub('GetMaterial', 1, lambda m, this, args: m.objects[f'slot{args[0]}'] if m.log['values'][f'comp.Materials[{args[0]}]'] else 0),
            'MaterialInstanceConstant+0x140': Stub('GetPhysicalMaterial', 0, surface_of), 'MaterialInstanceConstant+0x134': Stub('GetMaterial', 1, lambda m, this, args: m.objects.get(PARENT.get(label_of(m, this)), 0))})
