"""The cover of the policemen: the natives of TdCover, CoverLink and of the state Cover of TdAIController."""
import json, math, pathlib, random, struct
from bench import Case, F, WORK, bits, real
from pcfn import BenchFailure, Stub

SLOT, IGNORED, NODE = 'Engine.CoverLink.CoverSlot', 'TdGame.TdCover.IgnoreStruct', 'Engine.Actor.NavReference'
PARTS = 8  # of the case of the Plaza, to run them side by side
HERE, LEFT = 5, 9  # Plaza: the link where he is, and the one that he left
GAME, LOOPS = 0x2027FD8, 0x1FFD9C0  # "this is the game, not the editor"; a counter of the test for overlaps
MATRIX, FACING = (0x4A0D70, 0x4A0F10), (0x1172060, 0x117208E)
LOCATION, ROTATION = (0xEAD020, 0xEAD198), (0xEB09F0, 0xEB0ACC)
CLAIM = [(0xEAE330, 0xEAE370), (0xEBCEF0, 0xEBD063), (0xEADEB0, 0xEADEEC), (0xB5F780, 0xB5F783)]
RANGE = [(0x11E7E60, 0x11E7E6B), (0x12362E0, 0x123633D)]
LIMITS, GROUP = (0x122EC40, 0x122ECF0), [(0x122E400, 0x122E4A0), (0xEB9920, 0xEB995C)]
RESTRAINTS, MINIMUM, DIRECTION_VALID, DIRECTION = (0x12D8520, 0x12D8603), (0x12D8A30, 0x12D8A87), (0x12D8610, 0x12D8A2F), (0x12D8A90, 0x12D8BCB)
IGNORE, VALID, QUALITY, FRIENDS, ROTATION_OF = (0x12D8C30, 0x12D8CBF), (0x12D8CC0, 0x12D9089), (0x12D9090, 0x12D93ED), (0x12466E0, 0x12468CC), (0x116E670, 0x116E6CE)


def axes(key, lo, hi, **k):
    return [F(f'{key}+{4 * n}', 'f', lo, hi, **k) for n in range(3)]


def turns(key, **k):
    return [F(f'{key}+{4 * n}', 'i', -m, m, far=False, **k) for n, m in enumerate((16384, 40000, 16384))]


def take_out(m, this, args):
    """TArray::Remove(index, count, size of an element, alignment)."""
    at, n, step = args[0], args[1], args[2]
    data, count = struct.unpack('<Ii', m.uc.mem_read(this, 8))
    tail = bytes(m.uc.mem_read(data + (at + n) * step, (count - at - n) * step))
    for k, b in enumerate(tail):
        where = data + at * step + k
        m.written.setdefault(where, m.uc.mem_read(where, 1)[0])
    m.uc.mem_write(data + at * step, tail)
    for k, b in enumerate(m.uc.mem_read(this + 4, 4)):
        m.written.setdefault(this + 4 + k, b)
    m.uc.mem_write(this + 4, struct.pack('<i', count - n))
    return 0


def cases(case, tables):
    ret3 = lambda kind: [(f'ret+{4 * k}', kind) for k in range(3)]
    game = {GAME: 1}
    src = 'src/core/me_cover.cpp'
    markers = {'mark0': 'CoverSlotMarker', 'mark1': 'CoverSlotMarker'}
    two = {'self.Slots': (2, SLOT)}
    marked = [F(f'self.Slots[{n}].SlotMarker', f'r:mark{n}') for n in range(2)]
    slot = F('slot', 'i', choices=[0, 1, 2, 0xFFFFFFFF, 0, 1])
    case('cover_slot_location', *LOCATION, src, {'self': 'CoverLink', **markers},
         [slot, F('forced', 'b')] + marked + axes('self.Location', -30000, 30000) + turns('self.Rotation') +
         [f for n in range(2) for f in axes(f'self.Slots[{n}].LocationOffset', -200, 200) + axes(f'mark{n}.Location', -30000, 30000)],
         ret3('f'), title='ACoverLink::GetSlotLocation', args=['&ret', 'slot', 'forced'], host='native:GetSlotLocation', blocks={'ret': 12},
         arrays=two, code=[MATRIX], tables=tables, globals=game)
    case('cover_slot_rotation', *ROTATION, src, {'self': 'CoverLink', **markers},
         [slot, F('forced', 'b')] + marked + turns('self.Rotation', edges=[0, 32768]) +
         [f for n in range(2) for f in turns(f'self.Slots[{n}].RotationOffset', edges=[0, 32768]) + turns(f'mark{n}.Rotation')],
         ret3('i'), title='ACoverLink::GetSlotRotation', args=['&ret', 'slot', 'forced'], host='native:GetSlotRotation', blocks={'ret': 12},
         arrays=two, code=[MATRIX, (0x1172090, 0x11720B8), (0x116F1C0, 0x116F3DD), (0x481E10, 0x481F8F), (0x1172000, 0x1172058),
                           (0x4814E0, 0x481621), (0x116F0A0, 0x116F1BC)], tables=tables, globals=game)
    case('cover_fire_location', 0xEAD1A0, 0xEAD1E8, src, {'self': 'CoverLink'},
         [F('slot', 'i', choices=[0, 1]), F('action', 'y', 0, 6)] +
         [f for n in range(2) for k in ('FireLeftPos', 'FireRightPos') for f in axes(f'self.Slots[{n}].{k}', -30000, 30000)],
         ret3('f'), title='ACoverLink::GetSlotFireLocation', args=['&ret', 'slot', 'action'], host='native:GetSlotFireLocation',
         blocks={'ret': 12}, arrays=two)

    # A slot, who holds it, and the marker that knows it.
    held = [F('link.Slots[0].SlotOwner', 'r:self'), F('link.Slots[1].SlotOwner', 'r:other'), F('other.bDeleteMe', 'b'), F('mark0.bBlocked', 'b', choices=[0, 0, 0, 1]),
            F('mark1.bBlocked', 'b', choices=[0, 0, 0, 1]), F('link.bDisabled', 'b', choices=[0, 0, 0, 0, 1])] + \
        [F(f'link.Slots[{n}].bEnabled', 'b', choices=[1, 1, 1, 0]) for n in range(2)] + [F(f'link.Slots[{n}].SlotMarker', f'r:mark{n}', choices=[1, 1, 1, 1, 0]) for n in range(2)] + \
        [F(f'mark{n}.OwningSlot.Link', 'r:link', choices=[1] * 7 + [0]) for n in range(2)] + [F(f'mark{n}.OwningSlot.SlotIdx', 'i', choices=[n]) for n in range(2)]
    case('cover_claim', *CLAIM[0], src, {'link': 'CoverLink', 'self': 'TdAIController', 'other': 'TdAIController', 'pawn': 'TdBotPawn', **markers},
         [F('slot', 'i', choices=[0, 1]), F('self.Pawn', 'r:pawn')] + held, [('ret', 'b')], this='link', args=['&self', 'slot', 1, 1], host_args=[], ret='b',
         title='ACoverLink::IsValidClaim', arrays={'link.Slots': (2, SLOT)}, code=CLAIM[1:], globals={LOOPS: 0},
         note='without the tests of the team and of the overlap, which its caller skips')

    # What a policeman has: his cover, his own pawn, the enemy, the manager, the clock.
    world = {'self': 'TdCover', 'bot': 'TdAIController', 'pawn': 'TdBotPawn', 'enemy': 'TdPlayerPawn', 'manager': 'TdAIManager',
             'level': 'WorldInfo', 'link': 'CoverLink', 'anchor': 'NavigationPoint', **markers}
    refs = {'self.Owner': 'bot', 'bot.Pawn': 'pawn', 'bot.myPawn': 'pawn', 'bot.AIManager': 'manager', 'bot.WorldInfo': 'level'}
    clock = F('level.TimeSeconds', 'f', 0, 60, far=False)
    place = F('slot', 'i', choices=[0, 1])

    left = ['left'] + [f'left{n}' for n in range(3)]

    def ignored_left(pc):
        """How many entries stay, and which: each of them has its own time."""
        m = pc.m
        at = pc.address('self.IgnoreList')[0]
        data, count = struct.unpack('<Ii', m.uc.mem_read(at, 8))
        m.log['left'] = count
        for n in range(3):
            m.log[f'left{n}'] = struct.unpack('<I', m.uc.mem_read(data + 16 * n + 8, 4))[0] if n < count else 0

    entries = [f for n in range(3) for f in (F(f'self.IgnoreList[{n}].Link', 'r:link', choices=[1, 1, 0]), F(f'self.IgnoreList[{n}].Slot', 'i', choices=[0, 1, 2]),
                                             F(f'self.IgnoreList[{n}].IgnoreTime', 'f', 1, 30, far=False), F(f'self.IgnoreList[{n}].StartTimeStamp', 'f', 0, 60, far=False))]
    case('cover_ignore', *IGNORE, src, {k: world[k] for k in ('self', 'bot', 'level', 'link')}, [place, clock] + entries,
         [('ret', 'b')] + [(k, 'i') for k in left], args=['&link', 'slot'], host_args=[], ret='b', title='UTdCover::ShouldIgnore',
         refs={'self.Owner': 'bot', 'bot.WorldInfo': 'level'}, arrays={'self.IgnoreList': (3, IGNORED)}, stubs={0x10DE6C0: Stub('take out of an array', 4, take_out)},
         finish=ignored_left)
    case('cover_reclaim', 0x12D82F0, 0x12D833F, src, {k: world[k] for k in ('self', 'bot', 'level', 'link')},
         [F('slot', 'i', choices=[0, 1]), clock, F('self.Link', 'r:link'), F('self.PreviousCoverLink', 'r:link'), F('self.SlotIdx', 'i', choices=[0, 1]),
          F('self.PreviousSlotIdx', 'i', choices=[0, 1]), F('self.LastCoverTime', 'f', 0, 60, far=False)], [('ret', 'b')], args=['&link', 'slot'], ret='b',
         host='native:AttemptReclaimCover', refs={'self.Owner': 'bot', 'bot.WorldInfo': 'level'}, title='UTdCover::AttemptReclaimCover')

    def numbers(v, r):
        if r.random() < .8:  # most of the time the same network, as in a level
            v['mark0.NetworkID'] = v['anchor.NetworkID'] ^ (r.getrandbits(4) << 16)

    # A sphere of a radius, or one of a radius and a height: the shapes of a limit without a brush.
    around = axes('link.Location', -1500, 1500) + axes('limits.Location', -300, 300) + [F('limits.VolumeLimit', 'r:limits', choices=[0]), F('limits.LimitRadius', 'f', 0, 2500, edges=[0]), F('limits.LimitHeight', 'f', 0, 1500, edges=[0])]
    network = [F('pawn.Anchor', 'r:anchor'), F('anchor.NetworkID', 'i', 0, 1 << 20), F('mark0.NetworkID', 'i', 0, 1 << 20), F('bot.PathNetworkMask', 'i', choices=[0xFFFF, 0xF, 0, 0xFFFFFFFF])]
    case('cover_restraints', *RESTRAINTS, src, {**{k: world[k] for k in ('self', 'bot', 'pawn', 'link', 'anchor', 'mark0')}, 'limits': 'TdPathLimits', 'group': 'TdCoverGroup'},
         network + [F('bot.ActiveCoverGroup', 'r:group'), F('bot.PathLimits', 'r:limits')] + around + [F(f'link.NavGuid+{4 * n}', 'i', 0, 1 << 30) for n in range(4)] +
         [F(f'group.{k}[{n}].Nav', 'r:link', choices=[0, 0, 0, 1]) for k in ('CoverLinkRefs', 'GeneratedCoverLinkRefs') for n in range(2)], [('ret', 'b')],
         args=['&link'], ret='b', host='native:IsWithinRestraints', title='UTdCover::IsWithinRestraints', refs={'self.Owner': 'bot', 'bot.Pawn': 'pawn', 'link.Slots[0].SlotMarker': 'mark0'},
         arrays={'link.Slots': (1, SLOT), 'group.CoverLinkRefs': (2, NODE), 'group.GeneratedCoverLinkRefs': (2, NODE)}, shape=numbers, code=[LIMITS] + GROUP,
         note='path limits without a brush')
    case('cover_minimum', *MINIMUM, src, {'self': 'TdCover', 'bot': 'TdAIController', 'enemy': 'TdPlayerPawn'}, axes('enemy.Velocity', -900, 900, edges=[333.33333]),
         [('ret', 'f')], ret='f', host='native:GetMinimumEnemyCoverDistance', refs={'self.Owner': 'bot', 'bot.Enemy': 'enemy'}, title='UTdCover::GetMinimumEnemyCoverDistance')

    leans = [F(f'link.Slots[{n}].{k}', 'b') for n in range(2) for k in ('bLeanLeft', 'bLeanRight', 'bCanPopUp')] + [F(f'link.Slots[{n}].CoverType', 'y', 0, 3) for n in range(2)]
    places = [f for n in range(2) for f in axes(f'mark{n}.Location', -900, 900) + turns(f'mark{n}.Rotation')]
    marks = {'link.Slots[0].SlotMarker': 'mark0', 'link.Slots[1].SlotMarker': 'mark1'}
    slots = {'link.Slots': (2, SLOT)}
    asked = dict(args=['&link', 'slot'], arrays=slots, tables=tables, globals=game)

    def face(v, r, about=.6, target='enemy.Location', heights=True):
        """Flat facings, most of them more or less toward the enemy."""
        for n in range(2):
            if r.random() < .9:
                v[f'mark{n}.Rotation+0'] = v[f'mark{n}.Rotation+8'] = 0
            dx, dy = (real(v[f'{target}+{4 * k}']) - real(v[f'mark{n}.Location+{4 * k}']) for k in range(2))
            if r.random() < .85 and math.isfinite(dx + dy):
                v[f'mark{n}.Rotation+4'] = int((math.atan2(dy, dx) + r.uniform(-about, about)) * 32768 / math.pi) & 0xFFFFFFFF

    few = {k: world[k] for k in ('self', 'bot', 'enemy', 'link', 'mark0', 'mark1')}
    case('cover_direction_valid', *DIRECTION_VALID, src, few, [place] + leans + places + axes('enemy.Location', -2000, 2000), [('ret', 'b')], ret='b',
         host='native:HasValidCoverDirection', title='UTdCover::HasValidCoverDirection', refs={'self.Owner': 'bot', 'bot.Enemy': 'enemy', **marks},
         code=[LOCATION, ROTATION, FACING, MATRIX], shape=lambda v, r: face(v, r, 3.1), **asked)
    case('cover_direction', *DIRECTION, src, {k: world[k] for k in ('self', 'bot', 'manager', 'link', 'mark0', 'mark1')},
         [place] + leans + places + axes('manager.LastSeenHeadLocation', -2000, 2000), [('ret', 'y')], ret='y', host='native:SelectCoverDirectionInternal',
         title='UTdCover::SelectCoverDirectionInternal', refs={'self.Owner': 'bot', 'bot.AIManager': 'manager', **marks}, code=[LOCATION, ROTATION, ROTATION_OF],
         shape=lambda v, r: face(v, r, .001 if r.random() < .3 else 3.1, 'manager.LastSeenHeadLocation'), **asked)

    # The whole question, for one place.
    objects = {**world, 'other': 'TdAIController', 'friend': 'TdBotPawn', 'limits': 'TdPathLimits'}
    often = [F('link.Slots[0].SlotOwner', 'r:bot'), F('link.Slots[1].SlotOwner', 'r:other', choices=[0, 0, 0, 1]), F('other.bDeleteMe', 'b'),
             F('mark0.bBlocked', 'b', choices=[0] * 15 + [1]), F('mark1.bBlocked', 'b', choices=[0] * 15 + [1]), F('link.bDisabled', 'b', choices=[0] * 15 + [1])] + \
        [F(f'link.Slots[{n}].bEnabled', 'b', choices=[1] * 9 + [0]) for n in range(2)] + \
        [F(f'mark{n}.OwningSlot.Link', 'r:link', choices=[1] * 15 + [0]) for n in range(2)] + [F(f'mark{n}.OwningSlot.SlotIdx', 'i', choices=[n]) for n in range(2)] + \
        [F(f'link.Slots[{n}].{k}', 'b', choices=[1, 1, 1, 0]) for n in range(2) for k in ('bLeanLeft', 'bLeanRight', 'bCanPopUp')] + \
        [F(f'link.Slots[{n}].CoverType', 'y', choices=[1, 1, 2, 3, 1, 2, 0]) for n in range(2)]
    guard = [F('pawn.bUseTemporaryCombatRange', 'b', choices=[1]), F('pawn.TemporaryCombatRange', 'f', 1000, 4000, far=False), F('bot.Enemy', 'r:enemy', choices=[1] * 15 + [0]),
             F('bot.PathLimits', 'r:limits', choices=[0, 0, 0, 1]), F('limits.VolumeLimit', 'r:limits', choices=[0]), F('limits.LimitRadius', 'f', 1000, 4000, far=False), F('limits.LimitHeight', 'f', choices=[0]),
             F('bot.ActiveCoverGroup', 'r:manager', choices=[0]),
             F('self.bAlwaysValid', 'b', choices=[0] * 15 + [1])] + [F(f'manager.AIControllers[{n}]', 'r:other', choices=[0, 0, 0, 1]) for n in (2, 3, 4)] + axes('friend.Location', -900, 900) + axes('enemy.Velocity', -500, 500, far=False) + \
        axes('enemy.Location', -2500, 2500) + axes('limits.Location', -300, 300) + axes('link.Location', -900, 900)
    network = [F('pawn.Anchor', 'r:anchor'), F('anchor.NetworkID', 'i', choices=[0x30013]), F('mark0.NetworkID', 'i', choices=[0x130013] * 11 + [0x130014]),
               F('bot.PathNetworkMask', 'i', choices=[0xFFFF])]
    everything = {**refs, **marks, 'manager.AIControllers[0]': 'bot', 'manager.AIControllers[1]': 'other', 'other.Pawn': 'friend'}
    lists = {'link.Slots': (2, SLOT), 'manager.AIControllers': 5}  # the PC goes through the list by fours, then one by one
    alone = [LOCATION, ROTATION, FACING, MATRIX, LIMITS, RESTRAINTS, MINIMUM, DIRECTION_VALID, FRIENDS] + CLAIM + RANGE
    both = dict(arrays=lists, tables=tables, globals={GAME: 1, LOOPS: 0}, refs=everything)

    def friendly(v, r):
        face(v, r)
        if r.random() < .3:  # the friend stands near the place
            for k in range(3):
                v[f'friend.Location+{4 * k}'] = bits(real(v[f'mark{v["slot"] & 1}.Location+{4 * k}']) + r.uniform(-60, 60))

    case('cover_valid', *VALID, src, objects, [place, F('fire', 'b')] + axes('asked', -900, 900) + often + guard + network + places, [('ret', 'b')], ret='b',
         args=['asked+0', 'asked+4', 'asked+8', '&link', 'slot', 'fire'], host='native:IsCoverValid', title='UTdCover::IsCoverValid', code=alone, shape=friendly, rows=8000, **both)

    def in_front(v, r):
        """The policeman, then the place, then the enemy: the order in which a place is good."""
        n = v['slot'] & 1
        if r.random() < .85:
            e, s = ([real(v[f'{k}.Location+{4 * i}']) for i in range(3)] for k in ('enemy', f'mark{n}'))
            size = math.hypot(e[0] - s[0], e[1] - s[1])
            if 1 < size < 1e5:
                back, side = r.uniform(-300, 2000), r.gauss(0, 500)
                x, y = (e[0] - s[0]) / size, (e[1] - s[1]) / size
                v['pawn.Location+0'], v['pawn.Location+4'] = bits(s[0] - x * back - y * side), bits(s[1] - y * back + x * side)
                v['pawn.Location+8'] = bits(s[2] + r.uniform(-170, 170))
        friendly(v, r)

    waiting = [F('self.IgnoreList[0].Link', 'r:link', choices=[0, 0, 0, 1]), F('self.IgnoreList[0].Slot', 'i', choices=[0, 1]), F('self.IgnoreList[0].IgnoreTime', 'f', choices=[bits(100.)]),
               F('self.IgnoreList[0].StartTimeStamp', 'f', 0, 60, far=False), clock]
    whole = [IGNORE, VALID, DIRECTION, ROTATION_OF] + alone
    lists = {**lists, 'self.IgnoreList': (1, IGNORED)}
    both['arrays'] = lists
    case('cover_quality', *QUALITY, src, objects, [place, F('bot.bUseCoverDetour', 'b')] + often + guard + network + places + axes('pawn.Location', -2500, 2500) +
         axes('manager.LastSeenHeadLocation', -2500, 2500) + waiting, [('ret', 'y')], ret='y', args=['&link', 'slot'], host='native:GetCoverQuality',
         title='UTdCover::GetCoverQuality', code=whole, shape=in_front, rows=12000, **both)

    # The way there, the action, the nerves.
    case('cover_path', 0x11E9D50, 0x11E9F3E, src, {'self': 'TdAIController', **{f'node{n}': 'NavigationPoint' for n in range(4)}},
         [f for n in range(4) for f in axes(f'node{n}.Location', -3000, 3000)] + axes('self.EnemyDir2D', -1, 1, far=False) +
         [F(f'self.RouteCache[{n}]', f'r:node{n}', choices=[1] * 6 + [0]) for n in (1, 2, 3)], [('ret', 'b')], ret='b', host='native:HaveAValidCoverPath',
         refs={'self.RouteCache[0]': 'node0'}, arrays={'self.RouteCache': 4}, title='ATdAIController::HaveAValidCoverPath')
    for n in (0, 1):
        case(f'cover_path_{n}', 0x11E9D50, 0x11E9F3E, src, {'self': 'TdAIController', 'node0': 'NavigationPoint'},
             axes('node0.Location', -3000, 3000) + axes('self.EnemyDir2D', -1, 1), [('ret', 'b')], ret='b', host='native:HaveAValidCoverPath', rows=50,
             refs={'self.RouteCache[0]': 'node0'} if n else {}, arrays={'self.RouteCache': n}, title=f'ATdAIController::HaveAValidCoverPath, a way of {n} nodes')
    case('cover_suppressed', 0x11E7F90, 0x11E7FA5, src, {'self': 'TdAIController'}, [F('self.Suppression', 'f', -2, 2, edges=[0])], [('ret', 'b')], ret='b',
         host='native:WeAreSuppressed', title='ATdAIController::WeAreSuppressed')

    case('cover_paused', 0xEEDEE0, 0xEEDF04, src, {'self': 'GameInfo', 'level': 'WorldInfo'}, [F('level.TimeDilation', 'f', choices=[bits(x) for x in (1., .0001, .5, 0., -0., math.nan)]),
         F('self.PauseGameSpeed', 'f', choices=[bits(x) for x in (1., .0001, .5, 0., -0., math.nan)])], [('ret', 'b')], ret='b', host='native:IsTdPaused', refs={'self.WorldInfo': 'level'},
         title='AGameInfo::IsTdPaused', rows=1000)

    def latent(pc):
        pc.m.log['latent'] = struct.unpack('<I', pc.m.uc.mem_read(pc.memory['frame'] + 0x28, 4))[0]

    started = dict(blocks={'frame': 0x40}, readable=['frame'], finish=latent)
    case('cover_action', 0x11E7CA0, 0x11E7CBD, src, {'self': 'TdAIController', 'cover': 'TdCoverController'}, [F('action', 'y', 0, 6)],
         [('cover.PendingCoverAction', 'y'), ('latent', 'i'), ('frame+40', 'i')], args=['action'], title='ATdAIController::SetCoverAction',
         refs={'self.CoverController': 'cover', 'self.StateFrame': 'frame'}, **started)

    def perform(m, this, args):
        at = args[1]
        m.log['event.PerformCoverAction'] = m.log.get('event.PerformCoverAction', 0) + 1
        m.log['given'] = m.uc.mem_read(at, 1)[0]
        m.uc.mem_write(at + 4, struct.pack('<I', m.log['values']['answer.PerformCoverAction']))
        return 0

    case('cover_action_poll', 0x11E7CC0, 0x11E7D24, src, {'self': 'TdAIController', 'cover': 'TdCoverController'},
         [F('cover.PendingCoverAction', 'y', 0, 6), F('answer.PerformCoverAction', 'b'), F('frame+40', 'i', choices=[3055])],
         [('latent', 'i'), ('event.PerformCoverAction', 'i'), ('frame+40', 'i')], args=[0, 0], title='ATdAIController, the poll of SetCoverAction',
         refs={'self.CoverController': 'cover', 'self.StateFrame': 'frame'}, globals={0x20559DC: 0x2000, 0x20559E0: 0},
         stubs={0x11090D0: Stub('find a script function', 3, lambda m, this, args: args[0]), 0xB8E5D0: Stub('run a script function', 3, perform)}, **started)

    # All the places of the only level of the first two chapters that has some.
    data = pathlib.Path(WORK) / 'plaza.json'
    if not data.exists():
        for part in range(PARTS):
            case(f'cover_plaza_{part}', 0x12D9440, 0x12D95CB, src, {}, [], [], title='UTdCover::FindClosestUsableCover', missing=f'no {data.name} in PC_BENCH_WORK, the places of Escape_Plaza_Spt')
    else:
        plaza(case, json.loads(data.read_text()), tables, code=[LOCATION, ROTATION, FACING, MATRIX, LIMITS, RESTRAINTS, MINIMUM, DIRECTION_VALID, FRIENDS, IGNORE,
                                                              VALID, QUALITY, DIRECTION, ROTATION_OF] + CLAIM + RANGE, src=src)


def plaza(case, data, tables, code, src):
    """Escape_Plaza_Spt: its links and slots as the package has them, a policeman near one of his factories, Faith on a grid."""
    links, factories = data['links'], data['factories']
    objects = {'self': 'TdCover', 'bot': 'TdAIController', 'pawn': 'TdBotPawn', 'enemy': 'TdPlayerPawn', 'manager': 'TdAIManager', 'level': 'WorldInfo',
               'anchor': 'NavigationPoint', 'other': 'TdAIController'}
    refs = {'self.Owner': 'bot', 'bot.Pawn': 'pawn', 'bot.myPawn': 'pawn', 'bot.AIManager': 'manager', 'bot.WorldInfo': 'level', 'bot.Enemy': 'enemy',
            'level.CoverList': 'link0', 'manager.AIControllers[0]': 'bot', 'pawn.Anchor': 'anchor'}
    arrays, fixed, held = {'manager.AIControllers': 1, 'self.IgnoreList': (0, IGNORED)}, [], [F('other.bDeleteMe', 'b', choices=[0] * 7 + [1])]
    for n, link in enumerate(links):
        name = f'link{n}'
        objects[name] = 'CoverLink'
        arrays[name + '.Slots'] = (len(link['slots']), SLOT)
        if n + 1 < len(links):
            refs[name + '.NextCoverLink'] = f'link{n + 1}'
        put = lambda key, kind, v: fixed.append(F(key, kind, fixed=v & 0xFFFFFFFF))
        for k in range(3):
            put(f'{name}.Location+{4 * k}', 'f', link['at'][k])
        for k in ('bDisabled', 'bInvalidCover'):
            put(f'{name}.{k}', 'b', link[k])
        put(f'{name}.IvalidUntilThisTime', 'f', link['until'])
        for i, s in enumerate(link['slots']):
            mark, row = f'mark{n}_{i}', f'{name}.Slots[{i}]'
            objects[mark] = 'CoverSlotMarker'
            refs[row + '.SlotMarker'], refs[mark + '.OwningSlot.Link'] = mark, name
            put(mark + '.OwningSlot.SlotIdx', 'i', i)
            held.append(F(row + '.SlotOwner', 'r:other', choices=[0] * 7 + [1]))
            put(mark + '.NetworkID', 'i', s['network'])
            put(mark + '.bBlocked', 'b', s['blocked'])
            put(row + '.CoverType', 'y', s['type'])
            for k in ('bLeanLeft', 'bLeanRight', 'bCanPopUp', 'bEnabled'):
                put(f'{row}.{k}', 'b', s[k])
            for k in range(3):
                put(f'{mark}.Location+{4 * k}', 'f', s['at'][k])
                put(f'{mark}.Rotation+{4 * k}', 'i', s['turn'][k])
    lo, hi = ([f([real(l['at'][k]) for l in links]) for k in range(3)] for f in (min, max))
    grid = [[bits(lo[k] - 500 + (hi[k] - lo[k] + 1000) * n / 40) for n in range(41)] for k in range(2)]
    heights = sorted({s['at'][2] for l in links for s in l['slots']})
    size = sum(len(l['slots']) for l in links)

    def put_people(own, v):
        r = own
        for f in moving:  # the parts of the case differ
            v[f.key] = f.draw(r)
        f = r.choice(factories)
        near = r.choice(links)['slots'][0]
        start = near['at'] if r.random() < .5 else f  # at his factory, or already in the fight
        spread = 0 if start is f and r.random() < .3 else 900
        for k in range(3):
            v[f'pawn.Location+{4 * k}'] = bits(real(start[k]) + (r.uniform(-spread, spread) if k < 2 else 0))
        for k in range(3):
            v[f'manager.LastSeenHeadLocation+{4 * k}'] = bits(real(v[f'enemy.Location+{4 * k}']) + (60 if k == 2 else r.uniform(-50, 50)))

    def found(pc):
        m = pc.m
        link, slot = (struct.unpack('<I', m.uc.mem_read(pc.memory[k], 4))[0] for k in ('out', 'out4'))
        m.log['link'] = next((n for n in range(len(links)) if m.objects[f'link{n}'] == link), 0xFFFFFFFF)
        m.log['slot'] = slot

    network = sorted({s['network'] for l in links for s in l['slots']})
    people = [F(f'enemy.Location+{4 * k}', 'f', choices=grid[k]) for k in range(2)] + [F('enemy.Location+8', 'f', choices=heights)] + \
        axes('enemy.Velocity', -500, 500, far=False) + axes('pawn.Location', -1e5, 1e5, far=False) + axes('manager.LastSeenHeadLocation', -1e5, 1e5, far=False) + \
        [F('pawn.bUseTemporaryCombatRange', 'b', choices=[1]), F('pawn.TemporaryCombatRange', 'f', choices=[bits(x) for x in (1500., 2500., 4000.)]), F('bot.bUseCoverDetour', 'b'),
         F('anchor.NetworkID', 'i', choices=network), F('bot.PathNetworkMask', 'i', choices=[0, 0xFFFF]), F('self.bAlwaysValid', 'b', choices=[0]),
         F('self.SlotIdx', 'i', choices=[0]), F('self.PreviousSlotIdx', 'i', choices=[0]), F('self.LastCoverTime', 'f', 0, 60, far=False),
         F('level.TimeSeconds', 'f', 20, 60, far=False)] + \
        [F(k, 'r:other', choices=[0]) for k in ('bot.ActiveCoverGroup', 'bot.PathLimits', 'other.Pawn', f'link{len(links) - 1}.NextCoverLink')] + \
        [F('self.Link', 'r:link' + str(HERE)), F('self.PreviousCoverLink', 'r:link' + str(LEFT))]
    moving = people + held
    for part in range(PARTS):
        own = random.Random(part)
        case(f'cover_plaza_{part}', 0x12D9440, 0x12D95CB, src, objects, moving + fixed, [('link', 'i'), ('slot', 'i')], args=['&out', '&out4'], host='cover_plaza', host_args=[],
             blocks={'out': 4, 'out4': 4}, title='UTdCover::FindClosestUsableCover', refs=refs, arrays=arrays, code=code, tables=tables, globals={GAME: 1, LOOPS: 0},
             shape=lambda v, r, own=own: put_people(own, v), finish=found, read_after=('out', 'out4'), rows=500, edges=False,
             note=f'part {part + 1} of {PARTS}: the {len(links)} links and {size} slots of Escape_Plaza_Spt')
