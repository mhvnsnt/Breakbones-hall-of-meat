"""The policemen: their moves, armour, volumes, leaps. Read at the end of cases.py."""
from cases import *
from cases import axes, logged, BenchFailure, NAME, SINES, PC_SINES, case, path_cast, vector, zero
from guard_moves import set_rotation

PAWN = {'pawn': 'TdBotPawn'}


def on_stack(m, n):
    """Word n of the arguments of a function that its caller cleans."""
    return struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4 * n + 4, 4))[0]


ARMOUR = [a + b for a in ('ArmorBullets', 'ArmorMelee') for b in ('Head', 'Body', 'Legs')]
case('armour', 0x1233530, 0x1233731, 'src/core/me_player.cpp set_difficulty', {'self': 'TdBotPawn'},
     [F('level', 'i', -1, 4), F('self.bChaseAI', 'b'), *[F(f'self.{a}Settings{t}+{4 * k}', 'f', 0, 5, far=False) for a in ARMOUR for t in ('', '_CHASE') for k in range(3)]],
     [(f'self.{a}', 'f') for a in ARMOUR], title='ATdBotPawn::SetArmorDifficultyLevel', args=['level'], host='native:SetArmorDifficultyLevel')

case('ai_volume', 0x1233460, 0x1233480, 'src/core/actor_collision.cpp td_volume_allows_trace', PAWN,
     [F('pawn.bIgnoreAIPawnBlockingVolumes', 'b'), F('pawn.MovementState', 'y', 0, 95), F('pawn.Health', 'i', choices=[100])], [('ret', 'b')],
     title='ATdBotPawn::ShouldIgnoreAIPawnBlockingVolumes', this='pawn', args=[], host_args=[], ret='b')

BUSY = {0x2056178: 0x1020, 0x205617C: 0, 0x2056180: 0x1021, 0x2056184: 0}


def slot_clip(m, this, args):
    slot = [k for k, at in m.objects.items() if at == this][0]
    clip = slot.replace('slot', 'clip')
    if m.log['values'][slot + '.CustomChildIndex'] <= 0:
        return 0
    if 'name' + clip[4:] in m.log['values']:
        for off, key in ((0, 'name'), (4, 'number')):
            m.uc.mem_write(m.objects[clip] + m.layout.fields('AnimNodeSequence')['AnimSeqName'][0] + off, struct.pack('<I', m.log['values'][key + clip[4:]]))
    return m.objects[clip]


SLOT = {0xCF3270: Stub('the clip of a slot', 0, slot_clip)}
case('busy_crouching', 0x1232FC0, 0x1232FD2, 'src/core/me_sp01.cpp busy_crouching', {**PAWN, 'brain': 'TdAIAnimationController', 'mesh': 'SkeletalMeshComponent', 'body': 'SkeletalMeshComponent',
                                                                                     **{f'slot{n}': 'TdAnimNodeSlot' for n in (1, 3)}, **{f'clip{n}': 'AnimNodeSequence' for n in (1, 3)}},
     [*[F(f'slot{n}.CustomChildIndex', 'i', choices=[0, 1, 1, 1]) for n in (1, 3)], F('pawn.Mesh1p', 'r:mesh'), *[F(f'clip{n}.bPlaying', 'b') for n in (1, 3)], *[F(f'name{n}', 'i', choices=[0x1020, 0x1021, 0x1022]) for n in (1, 3)],
      *[F(f'number{n}', 'i', choices=[0, 0, 0, 1]) for n in (1, 3)], *[F(f'clip{n}.AnimSeqName+{k}', 'i', choices=[0]) for n in (1, 3) for k in (0, 4)]],
     [('ret', 'b')], title='ATdBotPawn::IsBusyCrouching', this='pawn', args=[], host_args=[], ret='b', globals=BUSY, stubs=SLOT,
     refs={'pawn.myAnimationController': 'brain', 'brain.AiPawn': 'pawn', 'pawn.Mesh': 'mesh', 'pawn.CustomFullBodyNode1p': 'slot1', 'pawn.CustomFullBodyNode3p': 'slot3'},
     code=[(0x120D170, 0x120D1CA), (0x12B1760, 0x12B18F0)], ignored={f'clip{n}.AnimSeqName+{k}': 'the bench gives the names' for n in (1, 3) for k in (0, 4)})

case('bot_legs', 0x1233B30, 0x1233C07, 'src/core/me_sp01.cpp tick_bot_legs', {**PAWN, 'slot': 'TdAnimNodeSlot', 'clip': 'AnimNodeSequence'},
     [F('dt', 'f', .001, .1), F('slot.CustomChildIndex', 'i', choices=[0, 1, 1, 1]), F('pawn.bUseLegRotationHack2', 'b'), F('clip.bUseLegRotationHack2', 'b'), F('pawn.bUseLegRotation', 'b'), F('pawn.LegRotation', 'i', -70000, 70000), F('pawn.Rotation+4', 'i', -70000, 70000)],
     [('pawn.LegRotation', 'i'), ('clip.bUseLegRotationHack2', 'b'), *[(f'clip.AdjustForLegRotationSpaceHack+{4 * k}', 'f') for k in range(16)]], title='ATdBotPawn::TickSpecial', this='pawn', args=['dt'], host_args=[],
     refs={'pawn.CustomFullBodyNode3p': 'slot'}, stubs={0x12BED30: Stub('the parent', 1, zero), **SLOT}, code=[(0x4A0D70, 0x4A0F10)], tables={SINES: PC_SINES},
     note='the parent function is answered; with the sine table of me/sine-table')


def new_move(m, this, args):
    n = m.log['made'] = m.log.get('made', 0) + 1
    at = m.objects[f'm{n - 1}']
    m.compare(at + 0x3C, 8)
    m.log.setdefault('kinds', {})[at] = on_stack(m, 0) - 100 + 1
    return at


def moves_made(m):
    """Once it is done: which entries hold the same move, its class, and its two owners."""
    word = lambda at: struct.unpack('<I', m.uc.mem_read(at, 4))[0]
    pawn, seen = m.objects['pawn'], []
    moves = pawn + m.layout.fields('TdBotPawn')['Moves'][0]
    m.log['count'] = word(moves + 4)
    for i in range(49):
        at = word(word(moves) + 4 * i)
        seen.append(at)
        m.log[f'move.{i}'] = seen.index(at) + 1 | m.log['kinds'][at] << 8 | (word(at + 0x3C) == pawn) << 16 | (word(at + 0x40) == pawn) << 17 if at else 0
    m.uc.mem_write(moves, bytes(12))


def hold_moves(m, this, args):
    at = m.block(4 * args[0], 'the moves') if 'moves' not in m.spans_by_label else m.spans_by_label['moves']
    m.spans_by_label['moves'] = at
    m.allow(at, 4 * args[0])
    m.compare(at, 4 * args[0])
    m.uc.mem_write(this, struct.pack('<3I', at, args[0], args[0]))
    return 0


def classes_given(v, r):
    for i in range(49):
        v[f'pawn.MoveClasses[{i}]'] = (100 + i) * v[f'class.{i}']
    if not v['class.4']:  # entries 5 and 40 take the move of entry 4
        v['class.5'] = v['class.40'] = v['pawn.MoveClasses[5]'] = v['pawn.MoveClasses[40]'] = 0
    if not v['class.40']:
        v['class.4'] = v['class.5'] = v['pawn.MoveClasses[4]'] = v['pawn.MoveClasses[5]'] = 0


case('init_moves', 0x12364D0, 0x1236507, 'src/core/me_player.cpp init_moves', {**PAWN, **{f'm{i}': 'TdMove' for i in range(49)}},
     [*[F(f'class.{i}', 'i', choices=[0, 1, 1, 1]) for i in range(49)], *[F(f'pawn.MoveClasses[{i}]', 'i', choices=[0]) for i in range(49)]],
     [('count', 'i'), *[(f'move.{i}', 'i') for i in range(49)]], title='ATdBotPawn::InitMoveObjects', this='pawn', args=[], host_args=[], shape=classes_given, arrays={'pawn.MoveClasses': 49, 'pawn.Moves': 0}, after=moves_made,
     code=[(0x12BDFD0, 0x12BE0E9)], globals={0x2018708: 0, 0x20186F4: 0}, ignored={f'pawn.Moves+{k}': 'the list itself; its length and entries are' for k in (0, 4, 8)},
     stubs={0x40ADC0: Stub('resize', 3, hold_moves), 0x12B2710: Stub('a new object', 0, new_move), 0x1110DD0: Stub('the class', 0, lambda m, this, args: on_stack(m, 0))})


def far_way(v, r):
    if r.random() < .8:
        v['pawn.DesiredSpeed'] = bits(1.)


case('bot_move_timer', 0x1232E50, 0x1232EA1, 'src/core/me_path.cpp move_timeout', {**PAWN, 'bot': 'TdAIController', 'lift': 'InterpActor'},
     [*axes('way', -5000, 5000), F('pawn.DesiredSpeed', 'f', 0, 1, edges=[0]), F('pawn.bIsCrouched', 'b'), F('pawn.bIsWalking', 'b'), F('pawn.bIsSlowWalking', 'b'), F('pawn.CrouchedPct', 'f', .2, 1, edges=[.5]),
      F('pawn.WalkingPct', 'f', .2, 1, edges=[.5]), F('pawn.Physics', 'y', 0, 4), *[F(f'pawn.{k}', 'f', 50, 900, far=False) for k in ('GroundSpeed', 'AirSpeed', 'WaterSpeed')], F('bot.bPreparingMove', 'b'), F('bot.PendingMover', 'r:lift')],
     [('bot.MoveTimer', 'f')], title='ATdBotPawn::setMoveTimer', this='pawn', args=['way+0', 'way+4', 'way+8'], host='move_timeout', host_args=[], shape=far_way, refs={'pawn.Controller': 'bot'}, code=[(0xF2EE30, 0xF2EF4C)])


def another(v, r):
    v['level.TimeSeconds'] = v['now'] = bits(real(v['other.EvadedTimeStamp']) + r.choice((1.5, r.uniform(0, 5), r.uniform(1.4, 1.6))))
    if r.random() < .6:
        v['pawn.VelocityMagnitude2D'] = bits(real(v['pawn.AnimationWalkSpeed']) + r.uniform(90, 400))


for _tail, _cls in (('', 'TdBotPawn'), ('_her', 'TdPlayerPawn'), ('_wall', 'StaticMeshActor')):
    bot = _cls == 'TdBotPawn'
    case('may_sidestep' + _tail, 0x1239730, 0x12397BB, 'src/core/movement.cpp may_sidestep', {**PAWN, 'other': _cls, 'bot': 'TdAIController', 'brain': 'TdAIController', 'level': 'WorldInfo'},
         [F('level.TimeSeconds', 'f', choices=[0]), F('pawn.VelocityMagnitude2D', 'f', 0, 600), F('pawn.AnimationWalkSpeed', 'f', 100, 200), F('other.EvadedTimeStamp', 'f', 0, 1000, far=False) if bot else F('other.LifeSpan', 'f'),
          *[x for c in ('bot', 'brain') for x in (F(f'{c}.bIsInMeleeState', 'b'), F(f'{c}.TimeSincePlayerLookedAtMe', 'f', 0, 1, edges=[.05]))], F('hit+0', 'i', choices=[0]), F('now', 'f', choices=[0])],
         [('ret', 'b'), ('pawn.EvadedTimeStamp', 'f')], title=f'ATdBotPawn::vf_490, may he pass round a {_cls}', this='pawn', args=['&hit'], host='may_sidestep', host_args=[], ret='b', blocks={'hit': 8}, readable=('hit',),
         shape=another if bot else None, refs={'pawn.myController': 'bot', **({'other.myController': 'brain', 'brain.myPawn': 'other'} if bot else {}), **{f'{c}.WorldInfo': 'level' for c in ('pawn', 'bot', 'brain')}, 'hit+4': 'other'},
         stubs={0x12C3790: Stub('no character', 1, zero if _cls != 'StaticMeshActor' else lambda m, this, args: 1), 0x11F3660: path_cast('policeman', *(['other'] if bot else []))},
         code=[(0x11E8110, 0x11E8133), (0x11E8140, 0x11E8188)], note='the parent function is answered')


def line(m, this, args):
    hit, source, end, start, flags, extent, light = args
    for name, at in (('end', end), ('start', start), ('extent', extent)):
        for k, x in enumerate(vector(m, at)):
            m.log[f'trace.{name}+{4 * k}'] = x
    m.log['trace.flags'] = flags | 0x400  # 00C14910 adds it
    if m.log['values']['hit']:
        m.uc.mem_write(hit + 4, struct.pack('<4I', 1, *[m.log['values'][f'contact+{4 * k}'] for k in range(3)]))
        return 0
    return 1


case('probe_step', 0x1232D60, 0x1232E2A, 'src/core/me_navigation.cpp probe_step', PAWN,
     [*[x for a in ('way', 'start', 'contact') for x in axes(a, -5000, 5000)], *axes('size', 10, 100), F('hit', 'b'), F('check+4', 'i', choices=[0])],
     [*[(f'start+{4 * k}', 'f') for k in range(3)], *[(f'trace.{n}+{4 * k}', 'f') for n in ('start', 'end', 'extent') for k in range(3)], ('trace.flags', 'i')],
     title='ATdBotPawn::vf_3AC, one move of the walking test', this='pawn', args=['&way', '&start', '&check', '&size'], host_args=[], blocks={'way': 12, 'start': 12, 'size': 12, 'check': 0x50}, readable=('check',),
     ignored={'check+4': 'the actor of the contact', **{f'check+{k}': 'its place' for k in (8, 12, 16)}}, stubs={0xC14910: Stub('a line in the world', 7, line)}, globals={0x1FFBCA4: 0})


# The turn of the body, and the leap.
def set_place(m, this, args):
    """MoveActor with no way: only the turn."""
    m.uc.mem_write(m.objects['pawn'] + m.layout.fields('TdBotPawn')['Rotation'][0], bytes(m.uc.mem_read(args[2], 12)))
    return 1


def near_turn(v, r):
    if r.random() < .7:
        for k in (0, 4, 8):
            v[f'pawn.DesiredRotation+{k}'] = (v[f'pawn.Rotation+{k}'] + r.choice((0, 0, 32768, -32768, r.randint(-900, 900), r.randint(-40000, 40000)))) & 0xFFFFFFFF


ROTATIONS = [F(f'{a}+{4 * k}', 'i', -70000, 70000) for a in ('pawn.Rotation', 'pawn.DesiredRotation', 'bot.DesiredRotation', 'bot.RotationRate') for k in range(3)]
case('bot_rotation', 0x1232AF0, 0x1232B84, 'src/core/movement.cpp rotation', {**PAWN, 'bot': 'TdAIController', 'focus': 'TdFocusHandler', 'body': 'CylinderComponent'},
     [F('dt', 'f', .001, .1), F('pawn.ThisTick', 'f', .001, .1, edges=[0]), F('focus.CurrentFocus', 'y', 0, 6), *ROTATIONS, F('bot.bForceDesiredRotation', 'b'), F('pawn.bRollToDesired', 'b', choices=[0, 0, 0, 1]), F('pawn.bCrawler', 'b', choices=[0]),
      F('pawn.Physics', 'y', 0, 13), F('pawn.OnLadder', 'r:focus', choices=[0]), F('pawn.DeltaRotation', 'i', -900, 900)],
     [*[(f'pawn.{a}+{4 * k}', 'i') for a in ('Rotation', 'DesiredRotation') for k in range(3)], ('pawn.DeltaRotation', 'i')], title='ATdBotPawn::physicsRotation', this='pawn', args=['dt', 0, 0, 0], host_args=[], shape=near_turn,
     refs={'pawn.CylinderComponent': 'body', 'pawn.CollisionComponent': 'body', 'pawn.Controller': 'bot', 'pawn.myController': 'bot', 'bot.Pawn': 'pawn', 'bot.PawnFocus': 'focus'}, code=[(0xEFB310, 0xEFB5CD), (0xFA4340, 0xFA440C), (0xEFAF60, 0xEFAFFB), (0x1239820, 0x1239838), (0xF2DFE0, 0xF2E006), (0xB5F780, 0xB5F783)],
     stubs={0xC12050: Stub('MoveActor', 5, set_place)}, globals={0x1FFBCA4: 0}, note='with the parent function 00efb310; the turn itself is always allowed')

LINK = {0x11EB8A0: None}


def leap_ahead(v, r):
    """An edge ahead: the next node is lower, he is on his way to the edge, sometimes already late in the speed change."""
    v['level.TimeSeconds'] = v['now']
    if r.random() < .05:
        return
    a, length, drop = r.uniform(-math.pi, math.pi), r.uniform(150, 600), r.uniform(60, 400)
    for start, end in (('node0', 'node1'), ('node2', 'node3')):
        for k, x in enumerate((math.cos(a) * length, math.sin(a) * length, -drop)):
            v[f'{end}.Location+{4 * k}'] = bits(real(v[f'{start}.Location+{4 * k}']) + x)
    before = r.uniform(20, length)
    for k in ('link0.DropOffDistance', 'link1.DropOffDistance'):
        if k in v:
            v[k] = bits(before)
    along = r.choice((r.uniform(0, before), length + 200 - before + r.uniform(-1, 1)))
    for k, x in enumerate((math.cos(a) * along, math.sin(a) * along, 0.)):
        v[f'pawn.Location+{4 * k}'] = bits(real(v[f'node0.Location+{4 * k}']) + x)
    if r.random() < .8:
        v.update({'pawn.bCanDoTakedownMoves': 1, 'pawn.Physics': 1, 'pawn.MovementState': 1})
    now = real(v['now'])
    if r.random() < .8:
        begin = now - r.uniform(0, 1)
        v['pawn.InterpolationInformation+4'], v['pawn.InterpolationInformation+8'] = bits(begin), bits(begin + r.uniform(.05, 1.5))


def leap_case(tail, kind0, kind_link, routes):
    nodes = {'node0': kind0, 'node1': 'PathNode', 'node2': kind0, 'node3': 'PathNode'}
    links = {'link0': kind_link, 'link1': 'TdReachSpec'}
    casts = [k for k in links if links[k] != 'ReachSpec']
    vaults = [k for k, c in nodes.items() if c.startswith('TdMoveNode')]
    speeds = [F(f'{k}.ForcedSpeed', 'f', 100, 600, far=False) for k in vaults if nodes[k] == 'TdMoveNode_Vault']
    case('bot_leap' + tail, 0x1233C10, 0x1233F0F, 'src/core/me_path.cpp me_force_bot_speed', {**PAWN, 'bot': 'TdAIController', 'level': 'WorldInfo', **nodes, **links},
         [F('now', 'f', 0, 1000, far=False), F('level.TimeSeconds', 'f', choices=[0]), F('level.WorldGravityZ', 'f', -2000, -500, far=False), F('pawn.ThisTick', 'f', .005, .1, far=False), F('pawn.bCanDoTakedownMoves', 'b'), F('pawn.Physics', 'y', 0, 4),
          F('pawn.MovementState', 'y', choices=[1, 1, 20, 42, 43]), F('pawn.VelocityMagnitude2D', 'f', 0, 600, far=False), *[x for a in ('pawn', 'node0', 'node1', 'node2', 'node3') for x in axes(f'{a}.Location', -5000, 5000, far=False)],
          *axes('pawn.Velocity', -600, 600), F('pawn.bIsAccelerating', 'b'), *[F(f'pawn.InterpolationInformation+{k}', 'f', 0, 600, far=False) for k in (0, 4, 8, 12, 16)],
          *[F(f'{n}.reachFlags', 'i', choices=[1, 8, 9, 9]) for n in links], *[F(f'{n}.DropOffDistance', 'f', 0, 400, far=False) for n in casts], F('pawn.Anchor', 'r:node0'), F('bot.MoveTarget', 'r:node1'), F('bot.CurrentPath', 'r:link0'), *speeds,
          *[F(f'{k}.Destination', 'r:node3') for k in vaults if k == 'node2']],
         [*[(f'pawn.Velocity+{4 * k}', 'f') for k in range(3)], ('pawn.bIsAccelerating', 'b'), *[(f'pawn.InterpolationInformation+{k}', 'f') for k in (0, 4, 8, 12, 16)]],
         title='ATdBotPawn::CalcVelocity, the speed before a leap', this='pawn', args=['pawn.ThisTick', 'pawn.ThisTick', 'pawn.ThisTick', 0, 0, 0, 0][:7], host='bot_leap', host_args=[], shape=leap_ahead,
         refs={'pawn.myController': 'bot', 'pawn.Controller': 'bot', 'bot.Pawn': 'pawn', 'bot.myPawn': 'pawn', 'link0.Start': 'node0', 'link0.End': 'node1', 'link1.Start': 'node2', 'link1.End': 'node3',
               'node0.PathList[0]': 'link0', 'node2.PathList[0]': 'link1', **{f'bot.RouteCache[{n}]': k for n, k in enumerate(routes)}},
         arrays={'node0.PathList': 1, 'node2.PathList': 1, 'node1.PathList': 0, 'node3.PathList': 0, 'bot.RouteCache': len(routes)},
         stubs={0x12B3050: Stub('the parent', 7, zero), 0x11EB8A0: path_cast('link of the policemen', *casts), 0x5960A0: path_cast('node', *nodes), 0x11EB900: path_cast('move node', *vaults),
                0xB83190: Stub('time', 0, lambda m, this, args: real(m.log['values']['now']), 'f'), 0xB822D0: Stub('gravity', 0, lambda m, this, args: real(m.log['values']['level.WorldGravityZ']), 'f')},
         code=[(0x11ECC20, 0x11ECE21), (0x11ECE30, 0x11ECF2E), (0x1239F90, 0x1239F9C), (0x123DB80, 0x123DB85), (0x123B7F0, 0x123B940), (0xEAB0B0, 0xEAB0F7), (0x1232570, 0x123261E), (0x1240D10, 0x1240D15), (0x1240D20, 0x1240D23),
               (0x1241110, 0x1241118), (0x1241120, 0x1241127), (0x1240ED0, 0x1240ED5), (0x1240EE0, 0x1240EE7)], globals={0x1FFBCA4: 0},
         note=f'a route of {", ".join(nodes[k] for k in routes) or "nothing"}, the first link a {kind_link}; the parent function is answered')


leap_case('', 'PathNode', 'TdReachSpec', ['node2', 'node3'])
leap_case('_one', 'PathNode', 'TdForcedReachSpec', ['node2'])
leap_case('_jump', 'TdMoveNode_Vault', 'TdReachSpec_Jump', ['node2', 'node3'])
leap_case('_heave', 'TdMoveNode_GrabHeave', 'ReachSpec', ['node2', 'node3'])
leap_case('_none', 'PathNode', 'TdReachSpec', [])

# The search of a road: six nodes, ten links. What he sees of the map is an input: the nearest nodes, the sight of a node.
PLACES = [f'n{k}' for k in range(6)]
ROADS = {'s0': (0, 1), 's1': (0, 2), 's2': (1, 3), 's3': (2, 3), 's4': (3, 4), 's5': (4, 5), 's6': (2, 4), 's7': (1, 5), 's8': (3, 0), 's9': (5, 2)}
OUT_OF = {k: [s for s, (a, _) in ROADS.items() if a == k] for k in range(6)}


def nearest(m, this, args):
    side = 'near' if args[2] else 'far'
    m.log['event.' + side] = m.log.get('event.' + side, 0) + 1
    v = m.log['values']
    n = v[side] - (v[side] >> 31 << 32)
    if n < 0:
        return 0
    m.uc.mem_write(args[4], struct.pack('<I', v[side + '_away']))
    return m.objects[f'n{n}']


def arrived(m, this, args):
    a, b = (struct.unpack('<3f', m.uc.mem_read(at, 12)) for at in args[:2])
    return int(math.dist(a, b) < 1)


def place_index(m, at):
    return next((k for k in range(6) if m.objects[f'n{k}'] == at), -2)


def road_kept(m, this, args):
    end = args[0]
    word = lambda at: struct.unpack('<I', m.uc.mem_read(at, 4))[0]
    fields = m.layout.fields('PathNode')
    m.log['found'], through, at, n = 1, 0, end, 0
    m.log['long'] = bits(struct.unpack('<i', m.uc.mem_read(end + fields['visitedWeight'][0], 4))[0] + real(args[2]))
    while at and n < 8:
        through |= place_index(m, at) + 1 << 4 * n
        at, n = word(at + fields['previousPath'][0]), n + 1
    m.log['through'] = through
    return 0


def one_node(m, this, args):
    m.log['found'] = 2 + place_index(m, args[0])
    return 0


def who_stands_where(m):
    """The nodes he and his goal hold, and who holds each node."""
    word = lambda key: struct.unpack('<I', m.uc.mem_read(m.objects[key.split('.')[0]] + m.layout.fields(m.kinds[key.split('.')[0]])[key.split('.')[1]][0], 4))[0]
    for name, key in (('stand', 'pawn.Anchor'), ('last', 'pawn.LastAnchor'), *([('prey_last', 'goal.LastAnchor')] if m.kinds['goal'] == 'TdPlayerPawn' else [])):
        m.log[name] = place_index(m, word(key)) + 1 & 0xFF if word(key) else 0
    m.log.setdefault('found', 0)
    m.log['held'] = sum({0: 0, m.objects['corpse']: 1, m.objects['pawn']: 2}.get(word(f'n{k}.AnchoredPawn'), 3) << 4 * k for k in range(6))


def on_the_road(v, r):
    for k in range(6):
        for a in range(2):
            v[f'n{k}.Location+{4 * a}'] = bits(k * 700. + r.uniform(-250, 250) if a == 0 else r.uniform(-900, 900))
        v[f'n{k}.Location+8'] = bits(0.)
    start = r.randrange(6) if r.random() < .3 else r.choice((0, 0, 1))
    v['near'] = start if r.random() < .95 else 0xFFFFFFFF
    v['far'] = r.choice((start, 5, 5, 4, 3, 0xFFFFFFFF))
    v['pawn.Location+8'] = bits(0.)
    if r.random() < .3:  # on the node: arrived
        for a in range(3):
            v[f'pawn.Location+{4 * a}'] = v[f'n{start}.Location+{4 * a}']
    else:
        v['pawn.Location+0'], v['pawn.Location+4'] = bits(real(v[f'n{start}.Location+0']) + r.choice((-1, 1)) * r.uniform(300, 500)), bits(real(v[f'n{start}.Location+4']) + r.uniform(-200, 200))
    now = real(v['level.TimeSeconds'])
    v['pawn.FindAnchorFailedTime'] = bits(r.choice((now, now - .1, 0., 0., 0., 0., 0., 0.)))
    who = ('goal.', 'pawn.')
    if 'goal.LastValidAnchorTime' in v:
        v['goal.LastValidAnchorTime'] = bits(now - r.choice((0., .1, .24, .26, .9, 1.1, 5.)))
        for a in range(3):
            v[f'goal.Location+{4 * a}'] = v[f'point+{4 * a}']
    if v['free'] == 2:
        for a in range(3):
            v[f'point+{4 * a}'] = v[f'n5.Location+{4 * a}']


def road_stub(at, name, words=0, answer=zero, kind='i'):
    return {at: Stub(name, words, answer, kind)}


TIME = {0xB83190: Stub('time', 0, lambda m, this, args: real(m.log['values']['level.TimeSeconds']), 'f')}
for name, free, what in (('bot_path', 0, 'to a pawn'), ('bot_path_node', 2, 'to a node'), ('bot_path_place', 1, 'to a place')):
    prey = free == 0
    case(name, 0x12359C0, 0x1236220, 'src/core/me_path.cpp find_path', {**PAWN, 'bot': 'TdAIController', 'goal': 'TdPlayerPawn', 'player': 'TdPlayerController', 'flesh': 'CylinderComponent', 'frame': 'Actor', 'corpse': 'TdBotPawn', 'manager': 'TdAIManager', 'body': 'CylinderComponent', 'level': 'WorldInfo', **{n: 'PathNode' for n in PLACES}, **{s: 'TdReachSpec' for s in ROADS}},
         [F('level.TimeSeconds', 'f', 5, 900, far=False), F('free', 'i', choices=[free]), F('near', 'i', choices=[0]), F('far', 'i', choices=[5]), F('near_away', 'f', 0, 300, far=False), F('far_away', 'f', 0, 300, far=False), F('seen', 'i', choices=[0, 1, 1]),
          F('limit', 'i', choices=[0, 0, 0, 1500, 4000]), F('partial', 'i', choices=[0, 1]), *axes('point', -500, 4500, far=False), *axes('pawn.Location', -500, 4500, far=False),
          F('pawn.FindAnchorFailedTime', 'f', choices=[0]), F('pawn.LastValidAnchorTime', 'f', choices=[0]), F('pawn.Anchor', 'r:n0'), F('pawn.LastAnchor', 'r:n0'), F('pawn.bForceKeepAnchor', 'b'), F('pawn.VelocityMagnitude', 'f', 0, 700, edges=[350]), F('pawn.NextPathRadius', 'f', 0, 90),
          *[F('pawn.' + k, 'b', choices=c) for k, c in (('bCanCrouch', [0, 0, 1]), ('bCanFly', [0, 0, 0, 1]), ('bCanWalk', [1]), ('bCanDoTakedownMoves', [1]), ('bCanJump', [1]), ('bModifyReachSpecCost', [0]), ('bCanSwim', [0]))],
          *[F('pawn.' + k, 'f', choices=[bits(c)]) for k, c in (('MaxFallSpeed', 1200.), ('AIMaxFallSpeedFactor', 1.), ('AnimationWalkSpeed', 150.), ('VelocityMagnitude2D', 0.), ('CrouchRadius', 20.), ('CrouchHeight', 40.))], *[F(f'{c}.Collision{k}', 'f', choices=[bits(x)]) for c in ('body', 'flesh') for k, x in (('Radius', 30.), ('Height', 90.))], *[F(f'pawn.Velocity+{k}', 'f', choices=[0]) for k in (0, 4)], F('pawn.Physics', 'y', choices=[1]),
          *[F('bot.' + k, 'b', choices=[0]) for k in ('bUseSaferPaths', 'bAvoidPopulatedPaths')], F('bot.EnemyDistance', 'f', choices=[0]), F('bot.PathLimits', 'r:bot', choices=[0]), F('bot.Enemy', 'r:goal', choices=[0]), F('bot.PathNetworkMask', 'i', choices=[3]), F('manager.PlayerNavigationPoint', 'r:n0', choices=[0]), *[F(f'manager.LastSeenLocation+{k}', 'f', choices=[0]) for k in (0, 4, 8)], *[F(f'bot.PathfindingGoalPos+{k}', 'f', choices=[0]) for k in (0, 4, 8)],
          *([F('goal.Anchor', 'r:n4'), F('goal.LastAnchor', 'r:n3', choices=[0, 1, 1]), F('goal.LastValidAnchorTime', 'f'), F('goal.bForceKeepAnchor', 'b', choices=[0, 0, 1]), F('goal.bCanCrouch', 'b', choices=[0]), F('goal.Physics', 'y', choices=[1, 1, 2]), F('goal.Controller', 'r:player', choices=[0, 1, 1, 1]),
             *[F(f'player.FailedPathStart+{k}', 'f', choices=[bits(-9999.)]) for k in (0, 4, 8)], *axes('goal.Location', -500, 4500, far=False), F('goal.bDeleteMe', 'b', choices=[0])] if prey else []),
          *[F('corpse.Health', 'i', choices=[0, 100]), F('corpse.Controller', 'r:bot'), F('corpse.bDeleteMe', 'b', choices=[0]), F('pawn.Health', 'i', choices=[100]), F('pawn.bDeleteMe', 'b', choices=[0]), F('n5.nextNavigationPoint', 'r:n0', choices=[0]), F('pawn.CurrentWalkingState', 'y', choices=[0]), F('bot.OldMoveTarget', 'r:n0', choices=[0]), F('bot.OldAnchor', 'r:n0', choices=[0])],
          *[x for n in PLACES for x in (*axes(f'{n}.Location', -900, 4500, far=False), F(f'{n}.NetworkID', 'i', choices=[1] * 30 + [2, 0xFFFFFFFF]), F(f'{n}.AnchoredPawn', 'r:corpse'), F(f'{n}.previousPath', 'r:n0'), F(f'{n}.MaxPathSize+0', 'f', choices=[0]), F(f'{n}.MaxPathSize+4', 'f', choices=[0]),
                                        *[F(f'{n}.{k}', 'i', 0, 600, far=False) for k in ('ExtraCost', 'FearCost')], F(f'{n}.TransientCost', 'i', choices=[0, 0, 500]), F(f'{n}.visitedWeight', 'i', choices=[7]), F(f'{n}.Cost', 'i', choices=[9]),
                                        *[F(f'{n}.{k}', 'b', choices=c) for k, c in (('bBlocked', [0] * 12 + [1]), ('bBlockedForVehicles', [0]), ('bFlyingPreferred', [0, 0, 0, 1]), ('bEndPoint', [0, 1]), ('bTransientEndPoint', [0]), ('bAlreadyVisited', [0, 1]), ('bNeedsVelocityToTrigger', [0]), ('bSpecialMove', [0]), ('bDeleteMe', [0]))])],
          *[x for s in ROADS for x in (F(f'{s}.Distance', 'i', 400, 2000, far=False), F(f'{s}.CollisionRadius', 'i', choices=[200] * 9 + [10, 25]), F(f'{s}.CollisionHeight', 'i', choices=[300]), F(f'{s}.MaxLandingVelocity', 'i', choices=[0]), F(f'{s}.reachFlags', 'i', choices=[0]),
                                       F(f'{s}.BlockedBy', 'r:pawn', choices=[0]), *[F(f'{s}.{k}', 'i', choices=[0]) for k in ('CostFor90DegTurn', 'CostForHeightDiff', 'CostForJumpSpecs', 'CostForDirectionSwitch')])]],
         [('found', 'i'), ('long', 'f'), ('through', 'i'), ('event.near', 'i'), ('event.far', 'i'), ('pawn.FindAnchorFailedTime', 'f'), ('pawn.NextPathRadius', 'f'), ('pawn.LastValidAnchorTime', 'f'), ('pawn.LastAnchorNetworkId', 'i'), ('stand', 'i'), ('last', 'i'), ('held', 'i'),
          *([('prey_last', 'i'), ('goal.LastValidAnchorTime', 'f'), ('event.sight', 'i')] if prey else [])],
         title=f'ATdBotPawn::vf_3C0 (our name: FindPath), {what}', host='bot_path', this='pawn', args=['&n5' if free == 2 else '&goal' if prey else 0, 'point+0', 'point+4', 'point+8', 0, 0, 0, 'limit', 'partial', 0], host_args=[], shape=on_the_road,
         outer={'frame': 'level'},  # the word where the PC keeps the number of the action under way: never 503
         refs={**({'player.StateFrame': 'frame', 'goal.CylinderComponent': 'flesh', 'goal.CollisionComponent': 'flesh'} if prey else {}), 'pawn.CylinderComponent': 'body', 'pawn.CollisionComponent': 'body', 'pawn.Controller': 'bot', 'pawn.myController': 'bot', 'bot.Pawn': 'pawn', 'bot.myPawn': 'pawn', 'bot.AIManager': 'manager', 'pawn.WorldInfo': 'level', 'level.NavigationPointList': 'n0', **{f'n{k}.nextNavigationPoint': f'n{k + 1}' for k in range(5)},
               **{f'{s}.{e}': f'n{k}' for s, ends in ROADS.items() for e, k in zip(('Start', 'End'), ends)}, **{f'n{k}.PathList[{i}]': s for k, out in OUT_OF.items() for i, s in enumerate(out)}},
         arrays={'bot.OldPath': 0, 'bot.RouteCache': 0, **{f'n{k}.PathList': len(out) for k, out in OUT_OF.items()}}, globals={0x1FFBCA4: 0, 0x1F78AA0: 0, 0x2056364: 0, 0: 0}, scratch={0x2056364: 4, 0: 4},
         code=[(0xFB0B30, 0xFB0EB1), (0xEBAA80, 0xEBAB22), (0x1233200, 0x12332DA), (0x1232680, 0x12326B5), (0x1232810, 0x123282D), (0xF2E0D0, 0xF2E159), (0xF35730, 0xF3581F), (0xF35820, 0xF35892), (0xF2E490, 0xF2E4B8), (0xFAEF10, 0xFAEFEA), (0xFAF120, 0xFAF125), (0xFAF160, 0xFAF19F), (0xEAEC30, 0xEAEC99),
               (0x1232E30, 0x1232E47), (0xFB0EC0, 0xFB10C2), (0x123CFF0, 0x123D566), (0x1242770, 0x1242AB5), (0xF9F910, 0xF9FAED), (0xEAA4A0, 0xEAA4A7), (0xEB9DB0, 0xEB9DE6), (0xFAF150, 0xFAF15F), (0xB97690, 0xB976A0), (0xB996A0, 0xB996A6), (0xB5F780, 0xB5F7A3), (0xBA4980, 0xBA4983), (0xFAF130, 0xFAF135), (0xFA94D0, 0xFA9519)],
         stubs={**TIME, 0xB82C50: Stub('the first node', 0, lambda m, this, args: m.objects['n0']), 0xFB2340: Stub('the nearest node', 5, nearest), 0xF2E3C0: Stub('arrived', 3, arrived), 0xEAE440: Stub('where a node is', 2, lambda m, this, args: here(m, this, args)), 0xFA37E0: Stub('where he is', 2, lambda m, this, args: here(m, this, args)),
                0x5960A0: path_cast('NavigationPoint', *PLACES), **road_stub(0xB5F580, 'removed'), **road_stub(0xC15290, 'put him back', 5), **road_stub(0x9069D0, 'no costs', 1), **road_stub(0xFA93B0, 'empty the route'), 0xFA9410: Stub('one node', 1, one_node), 0x11EF6A0: Stub('the route', 3, road_kept), 0x11F1CE0: path_cast('TdAIController', 'bot'),
                0xFA8A90: Stub('he sees the node', 4, lambda m, this, args: logged('sight', 'seen').answer(m, this, args)), 0x11EB900: path_cast('TdMoveNode'), 0xEBB600: path_cast('CoverSlotMarker'), 0x11F3660: path_cast('TdBotPawn', 'pawn'), 0x1172060: Stub('facing', 1, lambda m, this, args: __import__('cases').facing(m, this, args))},
         after=who_stands_where, sample=4000, ignored={**{k: 'compared as the number of a node' for k in ('pawn.Anchor', 'pawn.LastAnchor', *(['goal.LastAnchor'] if prey else []))},
                                          **{f'{n}.{k}': 'the own notes of the search' for n in PLACES for k in ('AnchoredPawn', 'LastAnchoredPawnTime', 'previousPath', 'nextOrdered', 'prevOrdered', 'visitedWeight', 'Cost', 'TransientCost', 'bEndPoint')}},
         note='the nearest nodes and the sight of a node are given; the cutting of the route (011EF6A0) is another function; the goal has no move of its own under way')


def here(m, this, args):
    label = [k for k, at in m.objects.items() if at == this][0]
    off = m.layout.fields('Actor')['Location'][0]
    m.uc.mem_write(args[0], bytes(m.uc.mem_read(this + off, 12)))
    return args[0]

# The action that makes the policemen: one update, the five steps of a setup, the links it opens.
SCRIPTS = {0x1ff9268: 'SpawnedByKismet', 0x2055b54: 'OnSpawn', 0x2055ac4: 'WaitForKismetCommand', 0x2055ab4: 'UpdateAnimationBaseSpeed', 0x2055a2c: 'SetupTemplate', 0x2055954: 'Initialize', 0x2055a1c: 'SetPawnRunnerVision', 0x2055abc: 'UpdateDifficultyLevel', 0x20554b8: 'Helicopter.AddGunner'}
OUT_PINS = ('Finished', 'Aborted', 'All Dead', 'Spawned 1', 'Spawned 2')
FREE = 0x125B964
REALLOC = 0x125471E  # another hole
WCSICMP = 0x125BD58  # a hole between two functions, for the comparison of the C library


def wide(m, at):
    return bytes(m.uc.mem_read(at, 40)).decode('utf-16le').split('\0')[0]


def of_class(m, label, number):
    """The class of the object, for a test of the class written in the function itself."""
    m.uc.mem_write(m.objects[label] + 0x34, struct.pack('<I', number))
    m.allow(m.objects[label] + 0x34, 4)


def heap(m):
    """The memory of the engine: what is given back is left alone."""
    at = m.block(32, 'heap')
    m.uc.mem_write(at, struct.pack('<5I', at + 4, 0, 0, 0, FREE))
    m.allow(at, 20)
    m.heap = at


def links_of_factory(m, outs=OUT_PINS, pins=5):
    op, fields = m.objects['op'], m.layout.fields(m.kinds['op'])
    m.said = m.block(320, 'said')
    heap(m)
    if m.kinds['op'] == 'SeqAct_TdActorFactory':
        of_class(m, 'pawn', 0x7770)
        points, = struct.unpack('<I', m.uc.mem_read(op + fields['SpawnPoints'][0], 4))
        m.allow(points, 8)  # two, and empty
    for name, block, count in (('InputLinks', 'pins', pins), ('OutputLinks', 'outs', len(outs))):
        m.uc.mem_write(op + fields[name][0], struct.pack('<3I', m.spans_by_label[block] if count else 0, count, count))
        m.allow(op + fields[name][0], 12)
    for i, text in enumerate(outs):
        at = m.said + 40 + 40 * i
        m.uc.mem_write(at, text.encode('utf-16le') + bytes(2))
        m.uc.mem_write(m.spans_by_label['outs'] + 44 * i + 12, struct.pack('<3I', at, len(text) + 1, len(text) + 1))
        m.allow(m.spans_by_label['outs'] + 44 * i, 44)
        m.compare(m.spans_by_label['outs'] + 44 * i + 24, 4)  # by `pins_fired`


def printed(m, this, args):
    text = wide(m, on_stack(m, 1)).replace('%d', str(on_stack(m, 2)))
    m.uc.mem_write(m.said, text.encode('utf-16le') + bytes(2))
    m.uc.mem_write(on_stack(m, 0), struct.pack('<3I', m.said, len(text) + 1, len(text) + 1))
    return on_stack(m, 0)


def variables_named(m, this, args):
    text = wide(m, args[1])
    cells = [m.objects['var' + text[-1]] + m.layout.fields('SeqVar_Object')['ObjValue'][0]] if text in OUT_PINS[3:] else []
    if cells:
        m.uc.mem_write(m.said + 252, struct.pack('<I', cells[0]))
        m.allow(m.said + 252, 4)
    m.uc.mem_write(args[0], struct.pack('<3I', m.said + 252 if cells else 0, len(cells), len(cells)))
    return 0


def script_found(m, this, args):
    return args[0]


def script_run(m, this, args):
    name = SCRIPTS[args[0]]
    m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
    if name == 'SetupTemplate':
        m.uc.mem_write(args[1] + (8 if this == m.objects['pawn'] else 4), struct.pack('<I', m.log['values']['answer.SetupTemplate']))
    return 0


def pins_fired(m, count=5):
    for i in range(count):
        m.log[f'fired.{i}'] = m.uc.mem_read(m.spans_by_label['outs'] + 44 * i + 24, 1)[0] & 1


def one_pin(v, r):
    pin = v['pin']
    for i in range(1, 4):
        v[f'pins+{32 * i + 12}'] = int(i == pin)


FLAGS = [f'pawn.{k}' for k in ('bHidden', 'bStasis', 'bCollideWorld', 'bInitializing', 'SpawnedFromKismet')]
COUNTS = ('SpawnedCount', 'DeferState', 'DeferIndex', 'LastSpawnIdx')
case('factory_update', 0x125B640, 0x125B961, 'src/core/kismet.cpp actor_factory_update', {'op': 'SeqAct_TdActorFactory', 'factory': 'TdActorFactoryAI', **PAWN, 'bot': 'TdAIController', 'team': 'AITeam', 'template': 'AITemplate', 'var1': 'SeqVar_Object', 'var2': 'SeqVar_Object'},
     [F('dt', 'f', .001, .1), F('pin', 'i', choices=[0, 0, 0, 1, 2, 3]), *[F(f'pins+{32 * i + 12}', 'i', choices=[0]) for i in range(1, 4)], *[F(f'outs+{44 * i + 24}', 'i', choices=[0, 0, 0, 2]) for i in range(5)], F('op.bEnabled', 'b', choices=[0, 1, 1, 1]), F('op.bIsSpawning', 'b', choices=[0, 1, 1, 1]),
      F('op.Factory', 'r:factory', choices=[0] + [1] * 9), F('op.SpawnedCount', 'i', 0, 4, far=False), F('op.SpawnCount', 'i', 1, 3, far=False), F('op.DeathCount', 'i', 0, 4, far=False), F('op.DeferState', 'i', 0, 5, far=False), F('op.DeferIndex', 'i', 0, 1, far=False), F('op.LastSpawnIdx', 'i', -1, 1, far=False),
      F('op.RemainingDelay', 'f', -1, 3), F('op.SpawnDelay', 'f', 0, 3), F('op.PointSelection', 'y', choices=[0]), F('op.bSeePlayerOnSpawn', 'b', choices=[0]), *[F('op.' + k, 'b') for k in ('SpawnIntoKismetState', 'bUseRunnerVision', 'bChaseAI')], F('answer.SetupTemplate', 'i', choices=[0, 0xFFFFFFFF, 1, 1, 7]), F('factory.bGiveDefaultInventory', 'b'),
      *[F(f'op.MainWeaponAmmo{a}_{d}', 'i', 0, 90) for a in ('Drop', 'Disarm') for d in ('Easy', 'Medium', 'Hard')], *[F(k, 'b') for k in FLAGS], F('pawn.AnimationWalkSpeed', 'f', 0, 300), F('pawn.AnimationRunSpeed', 'f', 0, 700), F('real.SetMainWeaponAmmoDrop', 'i', choices=[1]), F('pawn.bDeleteMe', 'b', choices=[0]), F('op.DeferPawn', 'r:pawn', choices=[1]), F('op.DeferTemplate', 'r:template', choices=[1])],
     [('ret', 'b'), *[('op.' + k, 'i') for k in COUNTS], ('op.RemainingDelay', 'f'), ('op.bEnabled', 'b'), ('op.DeferPawn', 'r:pawn'), ('op.DeferTemplate', 'r:template'), *[(f'fired.{i}', 'i') for i in range(5)], *[('event.' + k, 'i') for k in (*(k for k in SCRIPTS.values() if k != 'Helicopter.AddGunner'), 'AddMember')], *[(k, 'b') for k in FLAGS],
      ('var1.ObjValue', 'r:pawn'), ('var2.ObjValue', 'r:pawn'), *[(f'pawn.{k}', 'f') for k in ('SpeedMaxBaseVelocity', 'GroundSpeed', 'SpeedMinBaseVelocity')],
      *[(f'pawn.FactoryAmmo{a}_{d}', 'i') for a in ('Drop', 'Disarm') for d in ('Easy', 'Medium', 'Hard')]],
     title='USeqAct_TdActorFactory::UpdateOp', this='op', args=['dt'], host_args=[], ret='b', shape=one_pin, once=links_of_factory, after=pins_fired, refs={'op.Team': 'team', 'pawn.myController': 'bot', 'pawn.Controller': 'bot'}, arrays={'op.SpawnPoints': 2}, blocks={'pins': 160, 'outs': 220}, readable=['pins', 'outs'],
     globals={0x1F78AA0: 0, 0: 0, 0x2020740: 0, 0x205635C: 0x7770, 0x2018708: 0, 0x1A8B850: WCSICMP, **{k: k for k in SCRIPTS}, **{k + 4: 0 for k in SCRIPTS}}, scratch={0: 4},
     code=[(0x125B970, 0x125BD53), (0x12588F0, 0x1258A58), (0x1258690, 0x12588E7), (0x1232830, 0x1232886), (0x12544A0, 0x12544FA), (0x12546D0, 0x125471D), (0x1233740, 0x123377F), (0x1254790, 0x12547BE), (0x1254540, 0x1254580), (0x1254720, 0x125474E), (0xE07800, 0xE0782E)],
     stubs={0x43FC60: Stub('print', 0, printed), 0xE25E30: Stub('the variables of a name', 2, variables_named), 0x11090D0: Stub('find a script', 3, script_found), 0xB8E5D0: Stub('run a script', 3, script_run), 0x114AB80: Stub('run a script', 3, script_run), WCSICMP: Stub('compare', 0, lambda m, this, args: int(wide(m, on_stack(m, 0)).lower() != wide(m, on_stack(m, 1)).lower())),
            FREE: Stub('free', 1, zero), 0x404320: Stub('start the memory', 0, lambda m, this, args: m.set_global(0x2018708, m.heap)), 0x4F5580: Stub('free', 0, zero), 0x4036D0: Stub('free', 0, zero), 0x1255000: path_cast('TdActorFactoryAI', 'factory'), 0x122CB10: Stub('AddMember', 1, logged('AddMember').answer), 0x12BB280: Stub('his capsule', 0, zero), 0x119D6C0: Stub('a class', 0, zero), 0x119D6F0: Stub('a class', 0, zero), 0x11F3660: path_cast('TdBotPawn', 'pawn')},
     note='the points are empty: no man is made here, his setup and his arrival are')


# The team of a variable, made when it is read. The name is copied by the string of the engine.
def team_made(m):
    team, = struct.unpack('<I', m.uc.mem_read(m.objects['var'] + m.layout.fields('SeqVar_AITeam')['Team'][0], 4))
    at, = struct.unpack('<I', struct.pack('<I', m.uc.reg_read(ux.UC_X86_REG_EAX)))
    got = struct.unpack('<I', m.uc.mem_read(at, 4))[0] if at else 0
    new = got == m.objects['made']
    m.log.update(got=0 if not got else 2 if new else 1, side=m.uc.mem_read(m.objects['made'] + m.layout.fields('AITeam')['Side'][0], 1)[0] if new else 0,
                 named=int(new and m.log.get('copied', False)), kept=int(bool(got) and team == got))


def name_copied(m, this, args):
    m.log['copied'] = this == m.objects['made'] + m.layout.fields('AITeam')['TeamName'][0] and args[0] == m.objects['var'] + m.layout.fields('SeqVar_AITeam')['TeamName'][0]
    return this


case('team_var', 0x125BD60, 0x125BE38, 'src/core/kismet.cpp ai_team_of', {'var': 'SeqVar_AITeam', 'team': 'AITeam', 'made': 'AITeam'},
     [F('var.Side', 'y', 0, 5), F('var.Team', 'r:team', choices=[0, 1]), F('var.ObjValue', 'r:team', choices=[0]), F('team.bDeleteMe', 'b', choices=[0])], [('got', 'i'), ('side', 'i'), ('named', 'i'), ('kept', 'i')],
     title='USeqVar_AITeam::vf_16C, the object of the variable', this='var', args=[0], host_args=[], after=team_made, globals={0x1FFBCA4: 0x3000},
     stubs={0xB83130: Stub('the game has begun', 0, lambda m, this, args: 1), 0x119D060: Stub('the class', 0, zero), 0x10FC960: Stub('its default object', 1, zero), 0xC156A0: Stub('make it', 11, lambda m, this, args: m.objects['made']),
            0x1254FA0: path_cast('AITeam', 'made'), 0x40A540: Stub('copy the name', 1, name_copied)},
     ignored={'var.Team': 'compared as `got` and `kept`', 'made.Side': 'compared as `side`'})


# The template that the factory of the policemen takes. The making of the man after it is another function (00EE55E0).
def templates_placed(m, this, args):
    for label, cls, field, key in (('op', 'SeqAct_TdActorFactory', 'BotTemplate', 'of_action'), ('factory', 'TdActorFactoryAI', 'Template', 'of_factory')):
        n = m.log['values'][key]
        m.uc.mem_write(m.objects[label] + m.layout.fields(cls)[field][0], struct.pack('<I', 0x7000 + n if n else 0))
    return m.objects['op']


def template_taken(m, this, args):
    m.log['chosen'] = this - 0x7000
    return m.objects['template']


case('factory_template', 0x124B2B0, 0x124B3B0, 'src/core/kismet.cpp td_factory_template', {'op': 'SeqAct_TdActorFactory', 'factory': 'TdActorFactoryAI', 'template': 'AITemplate', 'pawn': 'TdBotPawn'},
     [F('of_action', 'i', 0, 3, far=False), F('of_factory', 'i', choices=[0, 0, 1, 2, 3]), F('op.BotTemplate', 'r:template', choices=[0]), F('factory.Template', 'r:template', choices=[0]), F('controller', 'i', 0, 1, far=False), F('body', 'i', 0, 1, far=False)], [('chosen', 'i')],
     title='UTdActorFactoryAI::CreateActor, the choice of the template', this='factory', args=[0, 0, '&op'], host_args=[], globals={0x2056414: 0x7001, 0x2056418: 0x7002}, after=lambda m: m.log.setdefault('chosen', 0),
     stubs={0x11A70D0: Stub('is it the action', 0, templates_placed), 0x10FC960: Stub('its default object', 1, template_taken), 0x124B250: path_cast('AITemplate', 'template'),
            0x124B700: Stub('a class by its name', 1, lambda m, this, args: 0x7100 * m.log['values']['controller' if args[0] == this + 0x3C else 'body']), 0xEE55E0: Stub('make the man', 3, lambda m, this, args: m.objects['pawn']), 0x11F3660: path_cast('TdBotPawn', 'pawn')},
     ignored={f'factory.{k}': 'read by the making of the man, another function' for k in ('ControllerClass', 'PawnClass', 'LastTemplate')})


# A helicopter is made (its base function 00E26F30 runs for real), and the gate of PhysX.
def crew_named(m, this, args):
    text = wide(m, args[1])
    if text == 'Spawned 1':  # the first question of a row: the list is empty again
        m.uc.mem_write(m.objects['op'] + m.layout.fields('SeqAct_TdHelicopterFactory')['SpawnedChoppers'][0], bytes(12))
    labels = {'Spawned 1': ['var1'], 'Crew': ['crew1', 'crew2']}.get(text, [])
    at = m.said + 260 + 8 * (text == 'Crew')
    cells = [m.objects[k] + m.layout.fields('SeqVar_Object')['ObjValue'][0] for k in labels]
    m.uc.mem_write(at, struct.pack(f'<{len(cells)}I', *cells))
    m.allow(at, 8)
    m.uc.mem_write(args[0], struct.pack('<3I', at if cells else 0, len(cells), len(cells)))
    return 0


def chopper_listed(m):
    pins_fired(m, 3)
    at, count = struct.unpack('<Ii', m.uc.mem_read(m.objects['op'] + m.layout.fields('SeqAct_TdHelicopterFactory')['SpawnedChoppers'][0], 8))
    m.log['listed'] = int(count == 1 and struct.unpack('<I', m.uc.mem_read(at, 4))[0] == m.objects['pawn'])
    m.log['event.SpawnedByKismet'] = 1  # called by ours here, by the PC just before


def chopper_ready(m):
    links_of_factory(m, ('Finished', 'Aborted', 'Spawned 1'), 0)
    m.compare(m.objects['op'] + m.layout.fields('SeqAct_TdHelicopterFactory')['SpawnedChoppers'][0], 12)
    m.uc.mem_write(m.heap + 12, struct.pack('<I', REALLOC))
    for label in ('gunner', 'gunner2'):
        of_class(m, label, 0x7770)


def room(m, this, args):
    m.allow(m.said + 280, 4)
    m.compare(m.said + 280, 4)
    return m.said + 280


case('chopper_made', 0x1258FB0, 0x125916D, 'src/core/kismet.cpp actor_factory_publish', {'op': 'SeqAct_TdHelicopterFactory', 'factory': 'TdActorFactoryHelicopter', 'pawn': 'TdVehicle_Helicopter', 'gunner': 'TdBotPawn', 'gunner2': 'TdBotPawn', 'var1': 'SeqVar_Object', 'crew1': 'SeqVar_Object', 'crew2': 'SeqVar_Object'},
     [*[F(f'outs+{44 * i + 24}', 'i', choices=[0, 0, 2]) for i in range(3)], F('op.SpawnedCount', 'i', 1, 2, far=False), F('op.SpawnCount', 'i', 1, 2, far=False), F('crew1.ObjValue', 'r:gunner', choices=[0, 1, 1]), F('crew2.ObjValue', 'r:gunner2', choices=[0, 1, 1]), F('gunner.bDeleteMe', 'b', choices=[0]), F('gunner2.bDeleteMe', 'b', choices=[0]), F('var1.ObjValue', 'r:pawn', choices=[0, 1]), F('op.LastSpawnIdx', 'i', choices=[0])],
     [*[(f'fired.{i}', 'i') for i in range(3)], ('var1.ObjValue', 'r:pawn'), ('listed', 'i'), ('event.Helicopter.AddGunner', 'i'), ('event.SpawnedByKismet', 'i')],
     title='USeqAct_TdHelicopterFactory::vf_188, a helicopter is made', this='op', args=['&pawn'], host_args=[], once=chopper_ready, after=chopper_listed, blocks={'outs': 132, 'pins': 4}, readable=['pins', 'outs'], arrays={'op.SpawnedChoppers': 0},
     globals={0x1F78AA0: 0, 0: 0, 0x2020740: 0, 0x205635C: 0x7770, 0x2018708: 0, 0x1A8B850: WCSICMP, 0x20554B8: 0x20554B8, 0x20554BC: 0}, scratch={0: 4}, code=[(0xE26F30, 0xE270E0)],
     stubs={0x43FC60: Stub('print', 0, printed), 0xE25E30: Stub('the variables of a name', 2, crew_named), 0x11090D0: Stub('find a script', 3, script_found), 0xB8E5D0: Stub('run a script', 3, script_run), 0x114AB80: Stub('run a script', 3, script_run), WCSICMP: Stub('compare', 0, lambda m, this, args: int(wide(m, on_stack(m, 0)).lower() != wide(m, on_stack(m, 1)).lower())),
            FREE: Stub('free', 1, zero), REALLOC: Stub('make room', 3, room), 0x10DC290: Stub('how much room', 1, lambda m, this, args: 4), 0x404320: Stub('start the memory', 0, lambda m, this, args: m.set_global(0x2018708, m.heap)), 0x1232210: path_cast('TdVehicle_Helicopter', 'pawn')},
     ignored={'op.SpawnedChoppers': 'compared as `listed`', 'op.LastSpawnIdx': 'written by the caller on the PC'})
case('physx_gate', 0x125E6A0, 0x125E6E0, 'src/core/kismet.cpp run_native_activated', {'op': 'SeqAct_TdPhysXGate'},
     [F('pins+12', 'i', 0, 1, far=False), F('outs+24', 'i', choices=[0, 0, 2]), F('op.bPhysXNotGate', 'b')], [('fired.0', 'i')],
     title='USeqAct_TdPhysXGate::Activated, without PhysX hardware', this='op', args=[], host_args=[], once=lambda m: links_of_factory(m, ('Out',), 1), after=lambda m: pins_fired(m, 1), blocks={'pins': 32, 'outs': 44}, readable=['pins', 'outs'], globals={0x1FFA8A8: 0, 0x2020740: 0},
     ignored={'op.bAutoActivateOutputLinks': 'a note of ours for the scheduler'})


# What is under the crosshair: the aim help of a gun, the focus, the Runner Vision. The trace is answered.
def looked_at(m, this, args):
    v = m.log['values']
    for name, at in (('end', args[2]), ('start', args[3])):
        m.log.update({f'trace.{name}+{4 * k}': struct.unpack('<I', m.uc.mem_read(at + 4 * k, 4))[0] for k in range(3)})
    m.log['trace.flags'] = args[4] | 0x400
    m.log.update({f'trace.extent+{4 * k}': struct.unpack('<I', m.uc.mem_read(args[5] + 4 * k, 4))[0] for k in range(3)})
    if v['seen']:
        m.uc.mem_write(args[0] + 4, struct.pack('<4I', m.objects[('level', 'man', 'thing')[v['seen'] - 1]], *(v[f'contact+{4 * k}'] for k in range(3))))
    return int(not v['seen'])


def hud_ready(m):
    game = m.block(0x40, 'game')
    m.uc.mem_write(game + 0x2C, struct.pack('<2I', 0x51, 0))
    m.allow(game, 0x40)
    m.uc.mem_write(m.objects['gri'] + 0x1C0, struct.pack('<I', game))
    m.allow(m.objects['gri'] + 0x1C0, 4)


def game_name(m, this, args):
    m.uc.mem_write(this, struct.pack('<2I', 0x51 if m.log['values']['time_trial'] else 0x52, 0))
    return this


def target_kept(m):
    at = struct.unpack('<I', m.uc.mem_read(m.objects['hud'] + 0x488, 4))[0]
    m.log.update({f'target.{k}': int(at == m.objects[k]) for k in ('man', 'thing')})


def flare_ready(m):
    m.uc.mem_write(0x1FF8B20, struct.pack('<I', m.objects['engine']))
    m.allow(0x1FF8B20, 4)
    of_class(m, 'player', 0x7770)


VIEW = [*[F(f'camera.ViewTarget+{8 + 4 * k}', 'f', -900, 900) for k in range(3)], F('camera.ViewTarget+20', 'i', -16384, 16384), F('camera.ViewTarget+24', 'i', -40000, 40000), F('camera.ViewTarget+28', 'i', choices=[0])]
case('look_ahead', 0x1267670, 0x12679CA, 'src/core/me_player.cpp me_look_ahead', {'hud': 'TdHUD', 'plain': 'TdHUD', 'player': 'TdPlayerController', 'camera': 'Camera', 'pawn': 'TdPlayerPawn', 'man': 'TdBotPawn', 'thing': 'InterpActor', 'level': 'WorldInfo', 'gri': 'GameReplicationInfo', 'bot': 'TdAIController', 'mine': 'PlayerReplicationInfo', 'his': 'PlayerReplicationInfo', 'team1': 'TeamInfo', 'team2': 'TeamInfo'},
     [*VIEW, F('plain.TargetingMaxDistance', 'f', choices=[bits(10000.)]), F('seen', 'i', choices=[0, 1, 2, 2, 2, 3]), *axes('contact', -900, 900), F('hud.TargetingMaxDistance', 'f', choices=[bits(x) for x in (5000., 10000., 20000.,)]), F('hud.bCrosshairOnEnemy', 'b'), F('hud.bAnimatedFocusDistance', 'b', choices=[0]), F('player.Pawn', 'r:pawn', choices=[0] + [1] * 9), F('player.bCanSeeLOI', 'b'), F('time_trial', 'i', choices=[0, 0, 1]), F('man.bLOIObject', 'b'), F('thing.bLOIObject', 'b'), F('level.bLOIObject', 'b', choices=[0]),
      F('man.Health', 'i', choices=[0, 1, 100, 100]), F('thing.bIsStickyWhenAimedAt', 'b'), F('team1.TeamIndex', 'i', 0, 1, far=False), F('team2.TeamIndex', 'i', 0, 1, far=False), F('his.Team', 'r:team2', choices=[0, 1, 1]), F('mine.Team', 'r:team1', choices=[0, 1, 1]), F('hud.TargetingActor', 'r:man', choices=[0]), *[F(f'hud.TargetingHitLocation+{4 * k}', 'f', choices=[0]) for k in range(3)], F('hud.TargetingHitDistance', 'f', choices=[0])],
     [('hud.TargetingHitDistance', 'f'), *[(f'hud.TargetingHitLocation+{4 * k}', 'f') for k in range(3)], ('target.man', 'i'), ('target.thing', 'i'), ('hud.bCrosshairOnEnemy', 'b'), ('event.ActivateLOI', 'i'), *[(f'trace.{n}+{4 * k}', 'f') for n in ('start', 'end') for k in range(3)], ('trace.flags', 'i')],
     title='ATdHUD::TickSpecial, what is under the crosshair', this='hud', args=[], host_args=[], setup=hud_ready, after=target_kept, ignored={'hud.TargetingActor': 'compared as target.man and target.thing'}, tables={SINES: PC_SINES}, code=[(0x1172060, 0x117208E), (0x4A0D70, 0x4A0F10), (0xF2E4C0, 0xF2E516), (0xFA45A0, 0xFA45C1)],
     refs={'hud.PlayerOwner': 'player', 'hud.WorldInfo': 'level', 'player.PlayerCamera': 'camera', 'level.GRI': 'gri', 'man.Controller': 'bot', 'pawn.Controller': 'player', 'bot.PlayerReplicationInfo': 'his', 'player.PlayerReplicationInfo': 'mine'}, globals={0x1FFBCA4: 0x3000, 0x20564DC: 1},
     stubs={0xC14910: Stub('the trace', 7, looked_at), 0x84D560: path_cast('Pawn', 'man'), 0x596890: path_cast('InterpActor', 'thing'), 0x1117920: Stub('a name', 3, game_name), 0x1261590: logged('ActivateLOI'), 0x10FC960: Stub('the default object', 1, lambda m, this, args: m.objects['plain'])},
     note='the trace is answered')

# The size of a flare. The parent function and the notice to the component are answered.
case('flare', 0x11B3270, 0x11B37A5, 'src/core/me_player.cpp me_tick_flare', {'flare': 'TdDirectionalFlareEmitter', 'camera': 'Camera', 'player': 'TdPlayerController', 'light': 'Light', 'glow': 'ParticleSystemComponent', 'local': 'LocalPlayer', 'engine': 'GameEngine'},
     [*VIEW, F('engine.GamePlayers[0]', 'r:local', choices=[1]), *[F(f'flare.Location+{4 * k}', 'f', -900, 900) for k in range(3)], F('flare.Rotation', 'i', -16384, 16384), F('flare.Rotation+4', 'i', -40000, 40000), F('flare.Rotation+8', 'i', choices=[0]), F('flare.Light', 'r:light', choices=[0, 1]), *[F(f'light.Location+{4 * k}', 'f', -900, 900) for k in range(3)], F('flare.Cone', 'f', choices=[bits(x) for x in (0., 1., 2., 3.7, 5., 8., 16., 33., -1., -3.,)]), F('flare.MaxScale', 'f', 0, 4), F('glow.Scale', 'f', 0, 2)],
     [('flare.FlareScale', 'f'), ('glow.Scale', 'f')], title='ATdDirectionalFlareEmitter::TickSpecial', this='flare', args=[0], host_args=[], tables={SINES: PC_SINES}, code=[(0x1172060, 0x117208E), (0x4A0D70, 0x4A0F10)],
     refs={'flare.ParticleSystemComponent': 'glow', 'player.PlayerCamera': 'camera', 'local.Actor': 'player'}, arrays={'engine.GamePlayers': 1}, setup=flare_ready, globals={0x1FFBE54: 0x7770},
     stubs={0xB51800: Stub('the parent', 1, zero), 0xC16A00: Stub('the component is told', 0, zero)}, note='the parent function is answered')
