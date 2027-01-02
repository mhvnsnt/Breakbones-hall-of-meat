"""The moves that only the pursuit cop has: his jumps, his slide, his runs up a wall and his step back."""
import math
import struct
import cases as links
import cases_moves as mv
from bench import Case, F, bits, real
from cases_moves import ABOVE, ABOVE_NOTE, AIR, BODY, FREE, LOCAL_TRACE, PLACE, QUIET_PHYSICS, SPEED, also, angles, asked, axes, fired, hits, off
from pcfn import Stub

CASTS = {0x11F3660: links.ROUTE_CASTS[0x11F3660], 0x11F1CE0: links.path_cast('TdAIController', 'bot')}
# His move is the one of his state, and he stands on no physics that ours runs in the same call.
STEP = F('dt', 'f', .001, .1, far=False)  # ours has no tick without time
HIS = [F('pawn.MovementState', 'y', choices=[2]), F('pawn.Physics', 'y', choices=[0])]
TICK = dict(host='bot_tick', pawn='TdBotPawn', refs={'pawn.Moves[2]': 'self'}, arrays={'pawn.Moves': 3}, stubs={**ABOVE, **CASTS}, note=ABOVE_NOTE)
SPED = [(f'pawn.{n}+{4 * k}', 'f') for n in ('Velocity', 'Acceleration') for k in range(3)]


def bot(name, pc, end, line, cls, inputs, outputs, title, **k):
    before = len(mv.CASES)
    mv.move(name, pc, end, f'src/core/me_parkour.cpp:{line}', cls, inputs, outputs, title, **k)
    CASES.extend(mv.CASES[before:])
    del mv.CASES[before:]


# Half of the inputs stand within one part in five hundred of the moment at which the rule turns.
def near_the_place(v, r):
    height = r.uniform(-50, 900)
    if r.random() < .5: height = -real(v['pawn.Velocity+8']) * real(v['self.AnticipationTime']) * r.uniform(.998, 1.002)
    v.update({'pawn.Location+8': bits(real(v['self.PreciseLocation+8']) + height)})


CASES = []
for name, pc, end, line, cls, where, flag in (('bot_jump_tick', 0x1207970, 0x12079F0, 2471, 'TdMove_BotJump', 0x11F2160, True),
                                              ('bot_leap_tick', 0x12079F0, 0x1207A6B, 2471, 'TdMove_JumpBot_Base', 0x11F2200, False)):
    bot(name, pc, end, line, cls,
        [STEP, *HIS, F('self.bAnticipating', 'b'), *([F('self.bDoAnticipation', 'b')] if flag else []), F('self.AnticipationTime', 'f', 0, 1.5), *axes('self.PreciseLocation', -5000, 5000), *PLACE, *SPEED, *QUIET_PHYSICS],
        fired('StartAnticipation'), f'U{cls}::TickMove', events=['StartAnticipation'], code=[(where, where + 0x2E)], shape=near_the_place, **TICK)

for name, pc, end, line, cls, empty in (('bot_jump_place', 0x11F7A50, 0x11F7BBE, 2363, 'TdMove_BotJump', 0), ('bot_leap_place', 0x11F7BC0, 0x11F7D59, 2363, 'TdMove_JumpBot_Base', 1)):
    bot(name, pc, end, line, cls, [*PLACE, *axes('node.Location', -5000, 5000), F('bot.MoveTarget', 'r:node', choices=[0, 1, 1, 1, 1] if empty else [1]), F('pawn.bCollideWorld', 'b'), *AIR, *hits(1)],
        [*[(f'ret+{4 * k}', 'f') for k in range(3)], ('pawn.bCollideWorld', 'b'), *asked(1)], f'U{cls}::GetPreciseLandingLocation', world=True, args=['&ret'], blocks={'ret': 12}, host='native_in_world:GetPreciseLandingLocation', pawn='TdBotPawn',
        note='' if empty else 'the PC stops with a fault when he has no MoveTarget: left out',
        **also(BODY, dict(objects={'bot': 'TdAIController', 'node': 'NavigationPoint'}, refs={'pawn.myController': 'bot'}, stubs={**CASTS}, code=[LOCAL_TRACE])))


def before_a_wall(values, r):
    """He runs at the thing that he vaults, and his hand reaches about its top."""
    yaw, level = r.uniform(-math.pi, math.pi), r.uniform(-3000, 3000)
    start = [r.uniform(-3000, 3000), r.uniform(-3000, 3000), level]
    far, lean = r.uniform(60, 500), yaw + r.uniform(-.5, .5)
    hand = [start[0] + far * math.cos(yaw), start[1] + far * math.sin(yaw), level + r.uniform(20, 160)]
    normal = [-math.cos(lean), -math.sin(lean), r.choice([0., r.uniform(-.2, .2)])]
    for key, place in (('self.StartLocation', start), ('self.HandLocation', hand), ('trace1.normal', normal), ('pawn.Location', [x + r.uniform(-60, 60) for x in start])):
        values.update({f'{key}+{4 * k}': bits(x) for k, x in enumerate(place)})
    values.update({'pawn.Rotation+0': r.choice([0, 0, r.randrange(-9000, 9000) & 0xFFFF]), 'pawn.Rotation+4': int((yaw + r.uniform(-.4, .4)) * 32768 / math.pi) & 0xFFFF, 'pawn.Rotation+8': 0})


bot('bot_vault_place_at_a_wall', 0x11F91B0, 0x11F95C0, 2680, 'TdMove_VaultBot',
    [*PLACE, *angles('pawn.Rotation'), *axes('self.StartLocation', -3000, 3000), *axes('self.HandLocation', -3000, 3000), F('self.bVaultOnto', 'b'), F('self.bHighVault', 'b'), *AIR, *hits(1)],
    [*[(f'ret+{4 * k}', 'f') for k in range(3)], *asked(1)], 'UTdMove_VaultBot::GetPreciseLocation', world=True, args=['&ret'], blocks={'ret': 12}, host='native_in_world:GetPreciseLocation', pawn='TdBotPawn', shape=before_a_wall, edges=False,
    near={f'ret+{4 * k}': .04 for k in range(3)}, tables={mv.SINE: mv.our_sines},
    note='a heading along the wall is left out: the PC divides by nothing there. A place 260,000 units away has steps of .03',
    **also(BODY, dict(code=[(0x11F3480, 0x11F356D), (0x4250E0, 0x4251C0), (0x1172060, 0x1172090), (0x4A0D70, 0x4A0F10)])))


def on_the_way(values, r):
    """A route that goes on in his way for some nodes, and then turns."""
    v = [real(values[f'pawn.VelocityDir2D+{4 * k}']) for k in range(2)]
    size = math.hypot(*v) or 1.
    if r.random() < .85:
        v = [x / size for x in v]
        values.update({f'pawn.VelocityDir2D+{4 * k}': bits(x) for k, x in enumerate(v)})
    at, straight = [real(values[f'pawn.Location+{4 * k}']) for k in range(2)], r.randint(0, 5)
    angle = math.atan2(v[1], v[0])
    for n in range(5):
        a, far = angle + (r.uniform(-.66, .66) if n < straight else r.uniform(-3, 3)), 200. * (n + 1) + r.uniform(-90, 90)
        if r.random() < .02:
            far = r.choice([0., 1e-5, 1e-4])
        values.update({f'n{n}.Location': bits(at[0] + far * math.cos(a)), f'n{n}.Location+4': bits(at[1] + far * math.sin(a))})


for count, more in ((5, ''), (1, '_short')):
    NODES = [f'n{i}' for i in range(5)][:count]
    bot('bot_landing_stretch' + more, 0x12406F0, 0x12408EC, 2383, 'TdMove_BotLanding',
        [*PLACE, *axes('pawn.VelocityDir2D', -1, 1, far=False)[:2], F('pawn.VelocityDir2D+8', 'f', choices=[0]), *[f for n in NODES for f in (*axes(f'{n}.Location', -5000, 5000)[:2], F(f'{n}.bIsSpecialMove', 'b'))],
         *[f for i, t in enumerate([*NODES[1:], 'n0']) for f in (F(f's{i}.MustJump', 'b'), F(f's{i}.End', f'r:{t}', choices=[0, 1, 1, 1, 1]))]],
        [('ret', 'f')], 'UTdMove_BotLanding::CalculateLandingStretch' + (', no route' if more else ''), args=(), ret='f', host='native:CalculateLandingStretch', pawn='TdBotPawn', shape=None if more else on_the_way,
        objects={'bot': 'TdAIController', **{n: 'NavigationPoint' for n in NODES}, **{f's{i}': ('TdReachSpec_Jump', 'TdMoveReachSpec')[i % 2] for i in range(count)}},
        refs={'pawn.Controller': 'bot', **{f'bot.RouteCache[{i}]': n for i, n in enumerate(NODES)}, **{f'{n}.PathList[0]': f's{i}' for i, n in enumerate(NODES)}},
        arrays={'bot.RouteCache': count, **{f'{n}.PathList': 1 for n in NODES}}, code=[(0xEAB0B0, 0xEAB0F4)],
        stubs={**CASTS, 0x12404E0: links.path_cast('TdReachSpec_Jump', 's0', 's2', 's4')})

bot('bot_jump_into_grab', 0x120C060, 0x120C11B, 2425, 'TdMove_JumpIntoGrabBot', [STEP, *HIS, *axes('self.PreciseLocation', -5000, 5000), *PLACE, *SPEED, *QUIET_PHYSICS],
    fired('PrepareForGrab'), 'UTdMove_JumpIntoGrabBot::TickMove', events=['PrepareForGrab'],
    shape=lambda v, r: v.update({f'pawn.Location+{4 * k}': bits(real(v[f'self.PreciseLocation+{4 * k}']) + r.uniform(-90, 90)) for k in range(2)}) if r.random() < .8 else None, **TICK)

bot('bot_slide_tick', 0x1208D20, 0x1208D6D, 2448, 'TdMove_SlideBot',
    [STEP, *HIS, *axes('self.startPos', -5000, 5000), F('self.DistanceToTravel', 'f', 0, 900), *PLACE, *axes('pawn.Velocity', -90, 90), *QUIET_PHYSICS],
    fired('AbortSlide'), 'UTdMove_SlideBot::TickMove', events=['AbortSlide'], code=[(0x11F8930, 0x11F89DF)],
    shape=lambda v, r: v.update({f'pawn.Location+{4 * k}': bits(real(v[f'self.startPos+{4 * k}']) + r.uniform(-450, 450)) for k in range(3)}), **TICK)

CLIP = [STEP, *HIS, F('self.bControlPawnMovement', 'b'), F('pawn.bIsUsingRootMotion', 'b'), *axes('self.PawnLocation', -5000, 5000), *axes('self.PawnRotation', -1, 1), F('self.VerticalTranslation', 'f', -50, 400),
        F('self.HorizontalTranslation', 'f', -50, 200), F('self.StartTime', 'f', 0, 900), F('self.EndTime', 'f', 0, 900), F('info.TimeSeconds', 'f', 0, 900), *PLACE, *SPEED, *axes('pawn.Acceleration', -2000, 2000), *QUIET_PHYSICS]


def in_the_clip(values, r):
    start, size = real(values['self.StartTime']), r.uniform(.05, 2)
    values.update({'self.EndTime': bits(start + size), 'info.TimeSeconds': bits(start + size * r.uniform(0, 1.1))})


def far(m, this, args):
    m.uc.mem_write(this + 0xE8, struct.pack('<3I', *args))
    m.uc.mem_write(this + m.layout.fields('TdBotPawn')['Floor'][0], struct.pack('<3f', 0, 0, 1))  # SetBase of nothing, 0x00c1549c in FarMoveActor
    return 1


ROSE = [*[(f'pawn.Location+{4 * k}', 'f') for k in range(3)], *SPED]
HOLD = also(BODY, dict(objects={'info': 'WorldInfo'}, refs={'pawn.WorldInfo': 'info'}))
bot('bot_wall_run_tick', 0x120BC00, 0x120BD67, 2432, 'TdMove_WallRunBot', [*CLIP, *mv.SHAPE, *axes('pawn.Floor', -1, 1)], [*ROSE, *[(f'pawn.Floor+{4 * k}', 'f') for k in range(3)]], 'UTdMove_WallRunBot::TickMove', shape=in_the_clip,
    **also(also(TICK, HOLD), dict(stubs={0xEEDBF0: Stub('AActor::SetLocation', 3, far)})))
bot('bot_heave_tick', 0x120BD80, 0x120BF63, 2432, 'TdMove_StandGrabHeaveBot', [*CLIP, *mv.SHAPE], ROSE, 'UTdMove_StandGrabHeaveBot::TickMove', shape=in_the_clip,
    globals={0x1FFBCA4: 0x3000}, **also(also(TICK, HOLD), dict(stubs=FREE)))
bot('bot_get_distance', 0x11F8AC0, 0x11F8B90, 2455, 'TdMove_BotPursuitGetDistance',
    [STEP, *HIS, F('self.MoveActiveTime', 'f', 0, .6), *[F(f'self.{n}', 'i', -32768, 32768) for n in ('InitialPawnRotationYaw', 'DeltaPawnRotationYaw', 'InitialLegRotationYaw', 'DeltaLegRotationYaw')], *angles('pawn.Rotation'), F('pawn.LegRotation', 'i', -32768, 32768),
     F('info.TimeDilation', 'f', choices=[bits(1.), bits(1.), bits(.3), 0]), F('game.PauseGameSpeed', 'f', choices=[0, 0, bits(.3)])],
    [*[(f'pawn.Rotation+{4 * k}', 'i') for k in range(3)], ('pawn.LegRotation', 'i')], 'UTdMove_BotPursuitGetDistance::TickMove', globals={0x1FFBCA4: 0x3000},
    **also(TICK, dict(objects={'info': 'WorldInfo', 'game': 'TdGameInfo'}, refs={'pawn.WorldInfo': 'info', 'info.Game': 'game', 'game.WorldInfo': 'info'}, code=[(0xEEDEE0, 0xEEDF04), (0xEEF970, 0xEEFA11)],
                      stubs={**FREE, 0xB822C0: Stub('the world info', 0, lambda m, this, args: m.objects['info'])})))


# Where a pursuit cop may stand to fire his taser, and the node he takes when there is none.
SPOTS = {'near': 'PathNode', 'far': 'NavigationPoint', 'jump': 'TdMoveNode', 'start': 'TdPlaceableCheckpoint'}
IN_ROW = [*SPOTS, None]
SEARCH = [*[f for n in SPOTS for f in (*axes(f'{n}.Location', -4000, 4000), F(f'{n}.NetworkID', 'i', 0, 7, choices=[0, 1, 1, 1, 5]), F(f'{n}.AnchoredPawn', 'r:guard', choices=[0, 0, 0, 1]),
                             F(f'{n}.bBlocked', 'b', choices=[0, 0, 0, 1]), F(f'{n}.bFlyingPreferred', 'b', choices=[0, 0, 1]))],
          *axes('from', -4000, 4000, far=False), F('network', 'i', choices=[1, 1, 0, 5]), F('bot.PathNetworkMask', 'i', choices=[0xFFFFFFFF, 0xFFFFFFFF, 0, 1, 4]), F('pawn.bCanFly', 'b'), F('jump.bIsSkippable', 'b'),
          F('bot.PathLimits', 'r:guard', choices=[0]), F('start.nextNavigationPoint', 'r:near', choices=[0])]


def around_him(v, r):
    for n in SPOTS:
        for k in range(3):
            v[f'{n}.Location+{4 * k}'] = bits(real(v[f'from+{4 * k}']) + (r.uniform(-1500, 1500) if k < 2 else r.choice((0, 99, 101, 250, 399, 401, 499, 501, -300, -450))))
        if 'other.Location+0' in v and r.random() < .2:
            v['other.Location+0'], v['other.Location+4'] = (bits(real(v[f'{n}.Location+{4 * k}']) + r.uniform(-45, 45)) for k in range(2))


def lately(v, r):
    around_him(v, r)
    for n in SPOTS:
        v[f'{n}.IgnoreAsTaserSpotTimeStamp'] = bits(real(v['level.TimeSeconds']) - r.choice((0., 1., 2.99, 3., 3.01, 60.)))


ON_THE_LIST = dict(refs={'bot.Pawn': 'pawn', 'bot.myPawn': 'pawn', 'bot.AIManager': 'manager', 'level.NavigationPointList': 'near',
                         **{f'{a}.nextNavigationPoint': b for a, b in zip(IN_ROW, IN_ROW[1:]) if b}},
                   code=[(0x11E9150, 0x11E91F0), (0xEAEC30, 0xEAEC99), (0x1239F60, 0x1239F6F), (0x11BDB30, 0x11BDB40)], globals={0x1FFBE5C: 1, 0x1FFD9B8: 1, 0x1FFBCA4: 0}, shape=around_him,
                   note='no node is the marker of a cover, no list of limits, no class filter')
LISTED = {0xB822C0: Stub('the level', 0, lambda m, this, args: m.objects['level']), 0x408930: Stub('a vehicle or a marker', 1, lambda m, this, args: 0)}
CASES.append(Case('taser_fallback_node', 0x11ECA20, 0x11ECBEE, 'src/core/me_ai.cpp:110',
    {'bot': 'TdAIController', 'pawn': 'TdBotPawn', 'guard': 'TdBotPawn', 'other': 'TdBotPawn', 'colleague': 'TdAIController', 'manager': 'TdAIManager', 'level': 'WorldInfo', **SPOTS},
    [*SEARCH, *axes('other.Location', -4000, 4000, far=False), F('range', 'f', choices=[bits(3000.), bits(1200.), bits(1e6)]), F('least', 'f', choices=[bits(100.), bits(500.)]), F('high', 'f', choices=[bits(500.), bits(1e6)]),
     F('low', 'f', choices=[0, bits(100.)]), F('colleague.MoveGoal', 'r:far', choices=[0, 0, 0, 1]), F('colleague.Pawn', 'r:other', choices=[1])],
    [('ret', 'b'), *[(f'ret={n}', 'b') for n in SPOTS]], title='ATdAIController::GetNavpointClosestToPoint', this='bot', ret='b', args=['from+0', 'from+4', 'from+8', 'network', 'range', 'least', 'high', 'low', 0],
    host='native:bot.GetNavpointClosestToPoint', host_args=['from+0', 'from+4', 'from+8', 'network', 'range', 'least', 'high', 'low'], arrays={'manager.AIControllers': 2},
    **also(ON_THE_LIST, dict(refs={'manager.AIControllers[0]': 'bot', 'manager.AIControllers[1]': 'colleague'}, code=[(0x12476F0, 0x1247798)], stubs=LISTED))))


def his_sight(m, this, args):
    """SingleLineCheck: the ray, its flags, and what it meets."""
    m.log['rays'] = m.log.get('rays', 0) + 1
    m.log['flags'] = args[4]
    for n, at in ((0, args[3]), (3, args[2])):
        for k, x in enumerate(struct.unpack('<3I', m.uc.mem_read(at, 12))):
            m.log[f'ray0+{4 * (n + k)}'] = x
    met = m.log['values']['met']
    if met:
        m.uc.mem_write(args[0] + 4, struct.pack('<I', m.objects['wall' if met == 1 else 'player']))
    return int(not met)


def found(m):
    at, = struct.unpack('<I', m.uc.mem_read(m.spans_by_label['spot'], 4))
    for n in SPOTS:
        m.log[f'found_{n}'] = int(at == m.objects[n])


CASES.append(Case('taser_spot', 0x1247500, 0x12476E8, 'src/core/me_ai.cpp:147',
    {'manager': 'TdAIManager', 'bot': 'TdAIController', 'pawn': 'TdBotPawn', 'guard': 'TdBotPawn', 'player': 'TdPlayerPawn', 'wall': 'Actor', 'level': 'WorldInfo', **SPOTS},
    [*SEARCH, F('range', 'f', choices=[bits(3000.), bits(1200.), bits(1e6)]), F('high', 'f', choices=[bits(400.), bits(1e6)]), F('level.TimeSeconds', 'f', 0, 900, far=False),
     *[F(f'{n}.IgnoreAsTaserSpotTimeStamp', 'f', -10, 900) for n in SPOTS], F('manager.TaserSpotSearchesThisFrame', 'i', choices=[0, 0, 0, 0, 1]), F('bot.Player', 'r:player', choices=[1, 1, 1, 0]),
     *axes('manager.PlayerViewpointLocation', -4000, 4000), F('bot.PlayerLookAtOffsetZ', 'f', -30, 60), F('met', 'i', choices=[0, 1, 2])],
    [('ret', 'b'), *[(f'found_{n}', 'b') for n in SPOTS], *[(f'{n}.IgnoreAsTaserSpotTimeStamp', 'f') for n in SPOTS], ('manager.TaserSpotSearchesThisFrame', 'i'), ('rays', 'i'), ('flags', 'i'), *[(f'ray0+{4 * k}', 'f') for k in range(6)]],
    title='ATdAIManager::FindBestTaserSpot, and ATdAIController::CanSeePlayerFromPoint', this='manager', ret='b', args=['&bot', '&spot', 'from+0', 'from+4', 'from+8', 'network', 'range', 'high'],
    blocks={'spot': 4}, readable=['spot'], scratch={'spot': 4}, after=found, setup=lambda m: m.log.update(rays=0), host='taser_spot', host_args=[],
    **also(ON_THE_LIST, dict(refs={'manager.WorldInfo': 'level'}, code=[(0x11EB1D0, 0x11EB319)], shape=lately, stubs={**LISTED, 0xC14910: Stub('his sight', 7, his_sight)}))))
