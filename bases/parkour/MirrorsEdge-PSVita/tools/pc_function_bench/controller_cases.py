"""The controllers of the policemen: TdAIController, TdAIAnimationController, and the groups of cover."""
import math, struct
from bench import F, bits, real
import unicorn.x86_const as ux
from pcfn import Stub

ESP = ux.UC_X86_REG_ESP

NODE, CHILD = 'Engine.Actor.NavReference', 'Engine.AnimNodeBlendBase.AnimBlendChild'
FACING = [(0x1172060, 0x117208E), (0x4A0D70, 0x4A0F10)]
FROM_CROUCH, TO_CROUCH = 0x1010, 0x1020


def axes(key, lo, hi, **k):
    return [F(f'{key}+{4 * n}', 'f', lo, hi, **k) for n in range(3)]


def put(m, at, data):
    """A write of a stub, undone before the next row."""
    for k, b in enumerate(m.uc.mem_read(at, len(data))):
        m.written.setdefault(at + k, b)
    m.uc.mem_write(at, data)


def word(m, at):
    return struct.unpack('<I', m.uc.mem_read(at, 4))[0]


def free_way(v, x, y, z):
    """Is the way to a place clear: any rule that both sides know, true for three places of four."""
    return int((((x ^ y ^ z ^ v['ways']) * 2654435761 & 0xFFFFFFFF) >> 13 & 3) != 0)


def set_field(label, offset):
    def run(m, this, args):
        assert this == m.objects[label]
        put(m, this + offset, struct.pack('<I', args[0]))
        return 0
    return run


def cases(case, tables, known):
    path, sp01, cover = 'src/core/me_path.cpp', 'src/core/me_sp01.cpp', 'src/core/me_cover.cpp'

    # Is he between standing and crouching: the body sequence of his slot, by its name.
    def named(m, this, args):
        """The cast to a sequence. The name is written here: ours has its own numbers of names."""
        at = word(m, m.uc.reg_read(ESP) + 4)
        if at:
            v = m.log['values']
            put(m, at + 0xBC, struct.pack('<2I', (FROM_CROUCH, TO_CROUCH, 0x1030)[v['name']], v['number']))
        return at
    case('slot_crouching', 0x120D170, 0x120D1CA, sp01, {'self': 'TdAIAnimationController', 'pawn': 'TdBotPawn', 'mesh': 'TdSkeletalMeshComponent', 'slot1': 'TdAnimNodeSlot', 'slot3': 'TdAnimNodeSlot',
                                                       'sequence': 'AnimNodeSequence'},
         [F('self.AiPawn', 'r:pawn', choices=[1]), F('pawn.Mesh', 'r:mesh'), F('pawn.Mesh1p', 'r:mesh'), F('pawn.CustomFullBodyNode1p', 'r:slot1', choices=[1, 1, 0]),
          F('pawn.CustomFullBodyNode3p', 'r:slot3', choices=[1, 1, 0]), *[F(f'{s}.CustomChildIndex', 'i', choices=[0, 1, 1, 2, 2]) for s in ('slot1', 'slot3')],
          *[F(f'{s}.Children[{n}].Anim', 'r:sequence', choices=[1, 1, 0]) for s in ('slot1', 'slot3') for n in range(3)], F('sequence.bPlaying', 'b', choices=[1, 1, 0]),
          F('name', 'i', choices=[0, 1, 2]), F('number', 'i', choices=[0, 0, 0, 1])], [('ret', 'b')], title='ATdAIAnimationController::IsBusyCrouching', ret='b', host_args=[],
         arrays={f'{s}.Children': (3, CHILD) for s in ('slot1', 'slot3')}, code=[(0x12B1760, 0x12B18C9), (0xCF3270, 0xCF3293)], stubs={0xCF0580: Stub('is a sequence', 0, named)},
         globals={0x2056178: FROM_CROUCH, 0x205617C: 0, 0x2056180: TO_CROUCH, 0x2056184: 0})

    def base(m, this, args):
        m.log['event.base'] = 1
        return 1
    case('bot_ticks', 0x11E7B30, 0x11E7B5D, 'src/core/me_ai.cpp', {'self': 'TdAIController', 'pawn': 'TdBotPawn'},
         [F('dt', 'f', 0, .1), F('kind', 'i', choices=[2]), F('self.Pawn', 'r:pawn', choices=[1, 1, 1, 0]), F('pawn.Health', 'i', -50, 100)], [('ret', 'b'), ('event.base', 'i')],
         title='ATdAIController::Tick', args=['dt', 'kind'], host_args=[], ret='b', stubs={0xB518A0: Stub('AController::Tick', 2, base)}, note='the tick of the class above is answered')

    # The noises of the player.
    def ray(m, this, args):
        result, source, end, start, flags, extent, light = args
        assert source == m.objects['self'] and flags == 4 and not light
        m.log['rays'] = 1
        for k, x in enumerate(struct.unpack('<3I', m.uc.mem_read(start, 12)) + struct.unpack('<3I', m.uc.mem_read(end, 12))):
            m.log[f'ray+{4 * k}'] = x
        wall = m.log['values']['wall']
        m.uc.mem_write(result + 0x20, struct.pack('<f', .5 if wall else 1.))
        return int(not wall)

    def near_noise(v, r):
        reach = abs(real(v['pawn.HearingThreshold'])) * math.sqrt(abs(real(v['loudness'])))
        a, d = r.uniform(-math.pi, math.pi), (reach if math.isfinite(reach) else 1000.) * r.choice((.2, .49, .51, .9, 1., 1.1))
        for k, x in enumerate((d * math.cos(a), d * math.sin(a), r.uniform(-50, 50))):
            v[f'noise+{4 * k}'] = bits(real(v[f'pawn.Location+{4 * k}']) + x)
    for name, cls, at, end in (('hear_guard', 'TdAIController', 0x11E86C0, 0x11E884E), ('hear_pilot', 'TdAI_HeliController', 0xFA67E0, 0xFA6974)):
        case(name, at, end, 'src/core/me_ai.cpp', {'self': cls, 'pawn': 'TdBotPawn', 'maker': 'TdPlayerPawn', 'player': 'TdPlayerController'},
             [*axes('noise', -9000, 9000), F('loudness', 'f', 0, 3), *axes('pawn.Location', -9000, 9000), F('pawn.HearingThreshold', 'f', 200, 4000), F('pawn.Alertness', 'f', -1.5, 1), F('pawn.BaseEyeHeight', 'f', 20, 80),
              F('self.Enemy', 'r:maker', choices=[0, 0, 0, 1]), F('self.bUsePlayerHearing', 'b', choices=[0, 0, 0, 1]), F('pawn.bLOSHearing', 'b', choices=[1, 1, 0]), F('pawn.bMuffledHearing', 'b'), F('wall', 'i', choices=[0, 1])],
             [('ret', 'b')], title=('ATdAIController' if name == 'hear_guard' else 'AController') + '::CanHear', args=['&noise', 'loudness', '&maker'], host='hears', host_args=[], ret='b', blocks={'noise': 12}, readable=['noise'], shape=near_noise,
             refs={'self.Pawn': 'pawn', 'maker.Instigator': 'maker', 'maker.Controller': 'player'}, stubs={0xC14910: Stub('a wall of the level', 7, ray), 0x48DAB0: Stub('an empty hit', 2, lambda m, this, args: this)}, globals={0x1FFBCA4: 0},
             note='the caller has already asked if the one who makes the noise has a controller')

    # The search of a node has its own cases: here he takes what it finds.
    start = next(c for c in known if c.name == 'start_node')
    nodes = [k for k in start.objects if k[0] == 'n' and k[1:].isdigit()]
    case('best_anchor', 0x11E7F00, 0x11E7F5A, 'src/core/me_navigation.cpp:me_find_bot_anchor', {**start.host_objects, 'bot': 'TdAIController'},
         [f for f in start.inputs if f.key not in ('self.Anchor',)] + [F('self.Anchor', 'r:n0', choices=[0]), F('bot.Pawn', 'r:self', choices=[1, 1, 1, 1, 1, 0]), F('self.bDeleteMe', 'b', choices=[0]), *[F(f'{n}.NetworkID', 'i', 0, 9) for n in nodes]],
         [('self.Anchor', 'r:n0'), ('self.LastAnchor', 'r:n0'), ('self.LastValidAnchorTime', 'f'), ('self.LastAnchorNetworkId', 'i'), *[x for n in nodes for x in ((f'{n}.AnchoredPawn', 'r:self'),)]], title='ATdAIController::SetBestAnchor', this='bot',
         args=[], host='best_anchor', host_args=[], shape=start.shape, setup=start.setup, sample=4000, blocks=start.blocks, readable=start.readable, arrays=start.arrays, classes=start.classes, refs=start.refs, globals=start.globals,
         scratch=start.scratch, stubs={k: s for k, s in start.stubs.items() if k != 0x1232810}, tables=start.tables, code=[*start.code, (0xFB2340, 0xFB37C8), (0xF2E160, 0xF2E18F), (0x1232810, 0x123282D), (0xF2E0D0, 0xF2E159), (0xB5F780, 0xB5F783)], note='with the search of the node', ignored={f'{n}.LastAnchoredPawnTime': 'ours notes one time more on a few inputs in a thousand, and never reads it' for n in nodes})

    # A route: from node0, or a later one, to node3.
    route = [f'node{n}' for n in range(4)]
    spots = [x for n in route for x in axes(f'{n}.Location', -1500, 1500, far=False)]

    def lay(v, r, turn=.5):
        """The nodes of a route follow each other, most of them on a soft line."""
        a, at = r.uniform(-math.pi, math.pi), [r.uniform(-1000, 1000) for _ in range(3)]
        for n in ['pawn'] + route:
            for k in range(3):
                v[f'{n}.Location+{4 * k}'] = bits(at[k])
            a += r.uniform(-turn, turn) if r.random() < .8 else r.uniform(-3.1, 3.1)
            d = r.choice((0, 60, 200, 700)) if r.random() < .3 else r.uniform(50, 900)
            at = [at[0] + d * math.cos(a), at[1] + d * math.sin(a), at[2] + r.choice((0, 0, r.uniform(-200, 200)))]
        return a

    def laid(v, r):
        lay(v, r, 1.)
        if r.random() < .5:
            for k in range(3):
                v[f'self.MovePoint+{4 * k}'] = 0 if r.random() < .7 else v[f'self.MovePoint+{4 * k}']
        if 'needed' in v and r.random() < .5:
            v['needed'] = bits(r.choice((0., 100., 500.)))
    for count in range(5):
        way = [F(f'self.RouteCache[{n}]', f'r:node{n}', choices=[1]) for n in range(count)]
        for kind, at, end, native, arg in (('space', 0x11E9BD0, 0x11E9BF8, 'EnoughSpaceForStartMove', F('needed', 'f', 0, 2500)), ('remaining', 0x11E9710, 0x11E9BC2, 'CheckRemainingPathLength', F('angle', 'f', 0, 80))):
            case(f'{kind}_{count}', at, end, path, {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'goal': 'PathNode', **{n: 'TdMoveNode' for n in route}},
                 [arg, F('self.MoveGoal', 'r:goal', choices=[0, 0, 1]), *axes('self.MovePoint', -1500, 1500), *axes('pawn.Location', -1500, 1500, far=False), *axes('goal.Location', -1500, 1500, far=False), *way, *spots,
                  *[F(f'{n}.bIsSpecialMove', 'b', choices=[0, 0, 0, 0, 1]) for n in route]], [('ret', 'b' if kind == 'space' else 'f')], title='ATdAIController::' + native, args=[arg.key], ret='b' if kind == 'space' else 'f',
                 host='native:' + native, refs={'self.Pawn': 'pawn'}, arrays={'self.RouteCache': count}, shape=laid, code=[(0x11E9710, 0x11E9BC2)] if kind == 'space' else [],
                 globals={0x1F75CDC: bits(70.)} if kind == 'space' else {}, rows=1000, note=f'a route of {count} nodes')

    def on_foot(v, r):
        if r.random() < .8:
            v['pawn.VelocityMagnitude2D'] = bits(real(v['pawn.AnimationWalkSpeed']) + r.uniform(-20, 20))
    specs = [F(f'{s}.{f}', 'b', choices=[1, 1, 1, 0]) for s in ('path', 'next') for f in ('bCanCutCorners',)] + [F(f'{s}.reachFlags', 'i', choices=[0, 1, 1, 9, 8]) for s in ('path', 'next')]
    case('node_destination', 0xEAE440, 0xEAE751, path, {'self': 'PathNode', 'bot': 'TdAIController', 'pawn': 'TdBotPawn', 'cylinder': 'CylinderComponent', 'path': 'ReachSpec', 'next': 'ReachSpec', 'node0': 'PathNode', 'node1': 'PathNode'},
         [*axes('self.Location', -9000, 9000), *axes('node0.Location', -3000, 3000), *axes('node1.Location', -3000, 3000), F('bot.CurrentPath', 'r:path', choices=[1] * 7 + [0]), F('bot.NextRoutePath', 'r:next', choices=[1] * 7 + [0]),
          F('next.Start', 'r:node0', choices=[1] * 9 + [0]), F('next.End', 'r:node1', choices=[1] * 9 + [0]), *specs, F('path.CollisionRadius', 'i', 10, 300, far=False), F('cylinder.CollisionRadius', 'f', 20, 60, far=False),
          F('bot.bIsWalkingToNode', 'b', choices=[0] * 7 + [1]), F('bot.bWaitForRotation', 'b', choices=[0] * 7 + [1]), F('pawn.bIsWalking', 'b', choices=[1] * 5 + [0]), F('pawn.AnimationWalkSpeed', 'f', 60, 200, far=False),
          F('pawn.VelocityMagnitude2D', 'f', 0, 400), F('pawn.Physics', 'y', choices=[1] * 7 + [10]), F('self.bSpecialMove', 'b', choices=[0] * 9 + [1]), F('self.bIsSpecialMove', 'b', choices=[0] * 9 + [1]),
          F('node1.bIsSpecialMove', 'b', choices=[0] * 9 + [1]), F('self.bCollideActors', 'b'), F('self.bMustTouchToReach', 'b', choices=[0] * 5 + [1]), F('bot.bUsingPathLanes', 'b', choices=[0])],
         [(f'out+{4 * k}', 'f') for k in range(3)], title='ANavigationPoint::GetDestination', args=['&out', '&bot'], host_args=[], blocks={'out': 12}, shape=on_foot, refs={'bot.Pawn': 'pawn', 'bot.myPawn': 'pawn',
         'pawn.CylinderComponent': 'cylinder', 'pawn.CollisionComponent': 'cylinder'}, code=[(0x11E9F40, 0x11E9F81), (0xFA37E0, 0xFA3801)], note='no script sets bUsingPathLanes')

    # What the search leaves: the way back from its last node.
    def add(m, this, args):
        n = m.log['added'] = m.log.get('added', 0) + 1
        at = this + 0x220
        put(m, word(m, at) + 4 * (n - 1), struct.pack('<I', args[0]))
        put(m, at + 4, struct.pack('<I', n))
        return 0

    def take(m, this, args):
        first, n, step = args[:3]
        data, count = struct.unpack('<2I', m.uc.mem_read(this, 8))
        put(m, data + first * step, bytes(m.uc.mem_read(data + (first + n) * step, (count - first - n) * step)))
        put(m, this + 4, struct.pack('<I', count - n))
        return 0

    def clear(m, this, args):
        assert this == m.objects['self']
        return free_way(m.log['values'], *struct.unpack('<3I', m.uc.mem_read(args[0], 12)))

    def left(pc):
        m = pc.m
        data, count = struct.unpack('<2I', m.uc.mem_read(m.objects['self'] + 0x220, 8))
        m.log['count'] = count
        for n in range(4):
            m.log[f'way{n}'] = next((k for k in range(4) if n < count and word(m, data + 4 * n) == m.objects[route[k]]), 9)

    def running(v, r):
        a = lay(v, r)
        links = 3 if r.random() < .5 else r.randrange(4)
        for n in range(1, 4):
            v[f'node{n}.previousPath'] = int(n > 3 - links)
        first = 3 - links
        aim = f'node{min(first + r.choice((0, 1, 1, 2)), 3)}'
        d = [real(v[f'{aim}.Location+{4 * k}']) - real(v[f'pawn.Location+{4 * k}']) for k in range(2)]
        a = math.atan2(d[1], d[0]) + r.uniform(-.4, .4)
        speed = r.choice((100., 420., 600.))
        if r.random() < .7:
            v['pawn.Velocity+0'], v['pawn.Velocity+4'], v['pawn.Velocity+8'] = bits(speed * math.cos(a)), bits(speed * math.sin(a)), 0
            v['pawn.VelocityMagnitude'] = v['pawn.VelocityMagnitude2D'] = bits(speed)
            v['pawn.Rotation+0'] = 0
            v['pawn.Rotation+4'] = int(a * 32768 / math.pi) & 0xFFFF
    for old in range(5):  # the node that he goes to now: none, or one of the nodes
        target = [F('self.OldMoveTarget', f'r:node{max(old - 1, 0)}', choices=[int(old > 0)])]
        case(f'set_route_{old}', 0x11EF6A0, 0x11EF928, path, {'self': 'TdAIController', 'pawn': 'TdBotPawn', **{n: 'TdMoveNode' for n in route}, 'anchor': 'PathNode', 'before': 'ReachSpec', **{f'spec{n}': 'ReachSpec' for n in range(3)}},
             [F('ways', 'i', 0, 1 << 30, far=False), F('start_away', 'f', choices=[0, 0, bits(30.)]), F('end_away', 'f', 0, 500), F('node3.visitedWeight', 'i', 0, 9000), *axes('pawn.Location', -1500, 1500, far=False), *spots, *target,
              *[F(f'node{n}.previousPath', f'r:node{n - 1}') for n in range(1, 4)], F('node0.previousPath', 'r:node0', choices=[0]), *[F(f'{n}.bNeedsVelocityToTrigger', 'b', choices=[0, 0, 1]) for n in route],
              *[F(f'{n}.bIsSpecialMove', 'b', choices=[0, 0, 0, 1]) for n in route], *[F(f'{n}.bForceNewPath', 'b') for n in route], *[F(f'{n}.UsageCount', 'i', choices=[0]) for n in route],
              F('pawn.CurrentWalkingState', 'y', choices=[0, 1, 4]), F('pawn.VelocityMagnitude2D', 'f', 0, 700), F('pawn.VelocityMagnitude', 'f', 0, 700, edges=[400]), F('pawn.AnimationWalkSpeed', 'f', 60, 200),
              F('pawn.CurrentRotationSpeed', 'i', -9000, 9000), F('pawn.MaxRotationSpeed', 'i', 3000, 9000), *axes('pawn.Velocity', -700, 700), *[F(f'pawn.Rotation+{4 * k}', 'i', choices=[0]) for k in (0, 2)], F('pawn.Rotation+4', 'i', 0, 65535),
              F('pawn.Anchor', 'r:anchor'), F('anchor.bIsSpecialMove', 'b', choices=[0, 0, 0, 1]), F('self.OldAnchor', 'r:anchor', choices=[1, 1, 1, 0] if not old else [1]), F('self.OldPath[0]', 'r:before', choices=[1, 1, 1, 0]), F('before.Start', 'r:anchor', choices=[1, 1, 1, 0]), *axes('anchor.Location', -1500, 1500, far=False),
              *[F(f'spec{n}.CollisionRadius', 'i', 10, 300) for n in range(3)], *[F(f'node{n}.PathList[0]', f'r:spec{n}', choices=[1] * 7 + [0]) for n in range(3)], F('self.MoveTarget', 'r:anchor'), F('self.UpdatePathInFrames', 'i', choices=[0]),
              F('self.bSkipPathFind', 'b', choices=[0]), F('pawn.bForceKeepAnchor', 'b', choices=[0]), F('pawn.bRunPastNode', 'b'), F('pawn.NextPathRadius', 'f', choices=[0])],
             [('count', 'i'), *[(f'way{n}', 'i') for n in range(4)], ('self.RouteGoal', 'r:node3'), ('self.RouteDist', 'f'), ('pawn.Anchor', 'r:anchor'), ('pawn.NextPathRadius', 'f'), ('self.bSkipPathFind', 'b'), ('pawn.bForceKeepAnchor', 'b'),
              ('pawn.bRunPastNode', 'b'), ('self.MoveTarget', 'r:node0'), ('self.OldMoveTarget', 'r:node0'), ('self.UpdatePathInFrames', 'i'), *[(f'{n}.nextOrdered', 'r:node0') for n in route]],
             title='ATdAIController::SetRouteCache', args=['&node3', 'start_away', 'end_away'], host='set_route', host_args=[], finish=left, shape=running, rows=1000,
             refs={'self.Pawn': 'pawn', 'self.myPawn': 'pawn', **{f'spec{n}.End': f'node{n + 1}' for n in range(3)}}, arrays={'self.RouteCache': 4, 'self.OldPath': 1, **{f'{n}.PathList': int(n != 'node3') for n in route}},
             code=[(0x11ECF30, 0x11ED213), (0x4250E0, 0x42519E), (0x11ED220, 0x11ED31E), (0x11EF480, 0x11EF575), (0xEAB0B0, 0xEAB0F8), (0xEB53D0, 0xEB53F6), (0x11EB900, 0x11EB956)] + FACING, tables=tables, scratch={0: 4}, globals={0x1F78AA0: 0, 0x1FFBCA4: 0x2018000, 0x2018124: 0},
             classes={n: 0x205637C for n in route},
             stubs={0xFA9410: Stub('AddToRouteCache', 1, add), 0x10DE6C0: Stub('take out of an array', 4, take), 0x11E91F0: Stub('is the way clear', 1, clear), 0x1232810: Stub('SetAnchor', 1, set_field('pawn', 0x230)),
                    0xB93830: Stub('his box', 1, lambda m, this, args: args[0]), 0xEEEBB0: Stub('the links that he stands on', 3, lambda m, this, args: 0), 0x5960A0: Stub('is a node', 0, lambda m, this, args: word(m, m.uc.reg_read(ESP) + 4))},
             note='he stands on no link; the clear ways are answered' + (f'; he goes to node {old - 1}' if old else ''))

    # The start of a walk to a node: the whole native, its five values read by one false operation each.
    OPERATIONS = 0xFA8370  # the operations of the script stand on code that this case does not run

    def value(write):
        def run(m, this, args):
            write(m, args[1])
            return 0
        return run
    operations = {OPERATIONS + 8 * k: Stub(f'value {k}', 2, value(w)) for k, w in enumerate((
        lambda m, at: put(m, at, struct.pack('<I', m.objects['node0'])), lambda m, at: put(m, at, struct.pack('<I', 0)), lambda m, at: put(m, at, struct.pack('<I', m.log['values']['offset'])),
        lambda m, at: put(m, at, struct.pack('<I', 0)), lambda m, at: put(m, at, struct.pack('<I', m.log['values']['pawn.bIsWalking']))))}

    def frame(m):
        m.uc.mem_write(m.spans_by_label['frame'], struct.pack('<8I', 0, 0, m.objects['self'], m.spans_by_label['script'], 0, 0, 0, 0))
        m.uc.mem_write(m.objects['self'] + 0x18, struct.pack('<I', m.spans_by_label['state']))
        m.uc.mem_write(m.spans_by_label['script'], bytes((0, 1, 2, 3, 4, 0x16, 0, 0)))

    def near_link(v, r):
        """Most of the time he is near the link that he goes along."""
        lay(v, r)
        t, off = r.uniform(-.2, 1.2), r.choice((0., 20., 60., 100., 150.)) * r.uniform(-1, 1)
        a, b = ([real(v[f'{n}.Location+{4 * k}']) for k in range(3)] for n in ('anchor', 'node0'))
        d = [q - p for p, q in zip(a, b)]
        size = math.hypot(d[0], d[1]) or 1.
        if math.isfinite(size) and r.random() < .9:
            for k, x in enumerate((a[0] + t * d[0] - off * d[1] / size, a[1] + t * d[1] + off * d[0] / size, a[2] + t * d[2] + r.uniform(-20, 20))):
                v[f'pawn.Location+{4 * k}'] = bits(x)
        on_foot(v, r)
    for count in range(4):
        case(f'take_leg_{count}', 0xFA7B00, 0xFA8361, path, {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'cylinder': 'CylinderComponent', **{n: 'PathNode' for n in route}, 'anchor': 'PathNode', 'path': 'ReachSpec', 'next': 'ReachSpec', 'old': 'ReachSpec', 'after': 'ReachSpec'},
             [F('offset', 'f', 0, 60), F('self.StateFrame', 'i', choices=[0]), *axes('pawn.Location', -1500, 1500, far=False), *spots, *axes('anchor.Location', -1500, 1500, far=False), F('pawn.Anchor', 'r:anchor', choices=[1] * 7 + [0]), F('anchor.bBlocked', 'b', choices=[1]), F('anchor.bDeleteMe', 'b', choices=[0]), F('pawn.bForceKeepAnchor', 'b', choices=[0, 0, 1]),
              F('anchor.PathList[0]', 'r:path', choices=[1] * 7 + [0]), F('node0.PathList[0]', 'r:next', choices=[1] * 7 + [0]), *[F(f'self.RouteCache[{n}]', f'r:node{n}', choices=[1] * 9 + [0]) for n in range(count)],
              F('self.RouteGoal', 'r:node0', choices=[0, 1, 1]) if count < 2 else F('self.RouteGoal', f'r:node{count - 1}', choices=[1] * 7 + [0]), F('self.CurrentPath', 'r:old', choices=[0, 1, 1]), F('self.NextRoutePath', 'r:after', choices=[0, 1, 1]),
              *[F(f'{k}.CollisionRadius', 'i', 10, 300, far=False) for k in ('path', 'next', 'old', 'after')], *[F(f'{k}.reachFlags', 'i', choices=[0, 1, 1, 1, 8]) for k in ('path', 'next', 'old', 'after')], *[F(f'{k}.bCanCutCorners', 'b', choices=[1, 1, 1, 0]) for k in ('path', 'next', 'old', 'after')],
              F('cylinder.CollisionRadius', 'f', 20, 60, far=False), F('self.bIsWalkingToNode', 'b', choices=[0] * 7 + [1]), F('self.bWaitForRotation', 'b', choices=[0] * 7 + [1]), F('pawn.bIsWalking', 'b', choices=[1, 1, 1, 0]), F('pawn.AnimationWalkSpeed', 'f', 60, 200, far=False),
              F('pawn.VelocityMagnitude2D', 'f', 0, 400), F('pawn.Physics', 'y', choices=[1]), *[F(f'{n}.bIsSpecialMove', 'b', choices=[0] * 9 + [1]) for n in route], F('node0.bSpecialMove', 'b', choices=[0]), F('node0.bNeverUseStrafing', 'b', choices=[1]),
              *[F(f'node0.{k}', 'b', choices=[0]) for k in ('bCollideActors', 'bMustTouchToReach')], F('path.bCheckForObstructions', 'b', choices=[0]), F('self.bUsingPathLanes', 'b', choices=[0]), F('self.bPreparingMove', 'b', choices=[1]), F('pawn.bReducedSpeed', 'b'), F('self.bAdvancedTactics', 'b'), F('self.bAdjusting', 'b'), F('self.PendingMover', 'r:node0', choices=[0, 0, 1]), F('self.bIgnoreMovementFocus', 'b'),
              F('pawn.MaxDesiredSpeed', 'f', .1, 1), F('pawn.GroundSpeed', 'f', 100, 700), F('pawn.WalkingPct', 'f', .2, 1, far=False), F('pawn.CrouchedPct', 'f', .2, 1, far=False), F('pawn.bIsCrouched', 'b', choices=[0, 0, 1]), F('pawn.bIsSlowWalking', 'b', choices=[0, 0, 1])],
             [*[(f'self.Destination+{4 * k}', 'f') for k in range(3)], *[(f'self.AdjustLoc+{4 * k}', 'f') for k in range(3)], ('self.CurrentPath', 'r:path'), ('self.NextRoutePath', 'r:next'), *[(f'self.CurrentPathDir+{4 * k}', 'f') for k in range(3)], ('self.MoveTimer', 'f'),
              ('self.MoveTarget', 'r:node0'), ('self.Focus', 'r:node0'), ('pawn.DesiredSpeed', 'f'), ('pawn.DestinationOffset', 'f'), ('pawn.NextPathRadius', 'f'), ('pawn.bReducedSpeed', 'b'), ('self.bAdvancedTactics', 'b'), ('self.bAdjusting', 'b'), ('pawn.LastAnchor', 'r:anchor'), ('pawn.LastValidAnchorTime', 'f')],
             title='AController::execMoveToward', args=['&frame', 0], host='take_leg', host_args=[], blocks={'frame': 0x20, 'script': 8, 'state': 0x30}, readable=['frame', 'script', 'state'], read_after=['frame', 'state'], ignored={'self.LaneOffset': 'no script uses the lanes'}, setup=frame, shape=near_link,
             refs={'self.Pawn': 'pawn', 'self.myPawn': 'pawn', 'pawn.Controller': 'self', 'pawn.CylinderComponent': 'cylinder', 'pawn.CollisionComponent': 'cylinder', 'path.Start': 'anchor', 'path.End': 'node0', 'next.Start': 'node0', 'next.End': 'node1',
                   'old.Start': 'anchor', 'old.End': 'node2', 'after.Start': 'node2', 'after.End': 'node3'}, arrays={'self.RouteCache': count, 'anchor.PathList': 1, 'node0.PathList': 1},
             globals={0x1FFBCA4: 0, 0x201872C: 0, 0x1FF8DB8: 0x1000, 0x1FF8DBC: 0, **{0x20504E0 + 4 * k: OPERATIONS + 8 * k for k in range(5)}}, scratch={0x201872C: 4}, classes={**{n: 0x205637C for n in route}, 'anchor': 0x205637C},
             code=[(0xEAE440, 0xEAE751), (0x11E9F40, 0x11E9F7F), (0xFA37E0, 0xFA3801), (0x1233200, 0x12332DA), (0xFA0C30, 0xFA10B0), (0xEAB0B0, 0xEAB0F7), (0xFA6560, 0xFA65D2), (0x1232E50, 0x1232EA1), (0xF2EE30, 0xF2EF60), (0xFA37C0, 0xFA37D8), (0xFA1FD0, 0xFA2A78)],
             stubs={**operations, 0x11090D0: Stub('find a script function', 3, lambda m, this, args: 1), 0xB8E5D0: Stub('does he walk, asked of the script', 3, lambda m, this, args: (put(m, args[1], struct.pack('<I', m.log['values']['pawn.bIsWalking'])), 0)[1]), 0xFA4940: Stub('does he walk', 0, lambda m, this, args: m.log['values']['pawn.bIsWalking']), 0xB5F7A0: Stub('the pawn of a node', 0, lambda m, this, args: 0), 0xB83190: Stub('time', 0, lambda m, this, args: 0, 'f'),
                    0xB93830: Stub('his box', 1, lambda m, this, args: (put(m, args[0], struct.pack('<I', m.log['values']['cylinder.CollisionRadius'])), args[0])[1]), 0xF2E250: Stub('no snaking walk', 0, lambda m, this, args: 0), 0xF2FEB0: Stub('a snaking walk', 0, lambda m, this, args: 0),
                    0x5960A0: Stub('is a node', 0, lambda m, this, args: word(m, m.uc.reg_read(ESP) + 4))}, note=f'a route of {count} nodes; no move is started')

    # The groups of cover of chapters 3, 4 and 5.
    lists = ('CoverLinkRefs', 'GeneratedCoverLinkRefs')
    links = [f'link{n}' for n in range(3)]

    def told(m, this, args):
        """SetDisabled of the script of CoverLink."""
        label = next(k for k in links if m.objects[k] == this)
        flag = word(m, this + 0x32C)
        put(m, this + 0x32C, struct.pack('<I', flag & ~1 | word(m, args[1]) & 1))
        return 0

    def lists_left(pc):
        m = pc.m
        for k, offset in enumerate((0x1C0, 0x1D8)):
            data, count = struct.unpack('<2I', m.uc.mem_read(m.objects['self'] + offset, 8))
            for n in range(4):
                m.log[f'left{4 * k + n}'] = next((i for i in range(3) if n < count and word(m, data + 20 * n) == m.objects[links[i]]), 9)
    entries = [F(f'self.{k}[{n}].Nav', f'r:link{(n + shift) % 3}', choices=[1, 1, 1, 0]) for shift, k in enumerate(lists) for n in range(4)]
    for order, (name, at, base_at) in enumerate((('EnableGroup', 0x122DB30, 0xEBD230), ('DisableGroup', 0x122DBE0, 0xEBD320), ('ToggleGroup', 0x122DC90, 0xEBD410))):
        case('group_' + name[:-5].lower(), at, at + (0xA9 if order < 2 else 0xBE), cover, {'self': 'TdCoverGroup', **{k: 'CoverLink' for k in links}},
             [F('order', 'i', choices=[order]), *entries, *[F(f'{k}.bDisabled', 'b') for k in links]], [*[(f'left{n}', 'i') for n in range(8)], *[(f'{k}.bDisabled', 'b') for k in links]], title='ATdCoverGroup::' + name, args=[], host='cover_group',
             host_args=[], arrays={f'self.{k}': (4, NODE) for k in lists}, code=[(base_at, base_at + 0xF0)], classes={k: 0x1FFD9B0 for k in links}, finish=lists_left,
             globals={0x1FF91A8: 0x1000, 0x1FF91AC: 0}, stubs={0x10DE6C0: Stub('take out of an array', 4, take), 0x11090D0: Stub('find a script function', 3, lambda m, this, args: 1), 0x114AB80: Stub('SetDisabled', 3, told), 0xB8E5D0: Stub('SetDisabled', 3, told)},
             note=f'with ACoverGroup::{name} (0x{base_at:08x})')
    case('group_contains', 0x122E400, 0x122E4A0, cover, {'self': 'TdCoverGroup', **{k: 'CoverLink' for k in links}}, [*entries, *[F(f'link0.NavGuid+{4 * n}', 'i', 0, 1 << 30) for n in range(4)]], [('ret', 'b')],
         title='ATdCoverGroup::Contains', args=['&link0'], ret='b', host='native:Contains', arrays={f'self.{k}': (4, NODE) for k in lists}, code=[(0xEB9920, 0xEB995C)])
