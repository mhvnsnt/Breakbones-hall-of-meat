"""The walk of the pedestrians: one step of a member, and the share of two clips that follows his speed."""
import math, struct
from unicorn.x86_const import UC_X86_REG_ESP as ESP
from bench import Case, F, bits, real
from cases import OCTREE_CODE, OCTREE_STUBS, one_cell
from cases_kismet import rand
from cases_nodes import ALLOCATOR
from pcfn import BenchFailure, Stub

SRC = 'src/core/crowd.cpp'
WORLD, PHYSICS_VOLUME, MEMORY = 0x1FFBCA4, 0x1FFBE74, 0x20186E0
OTHERS, PLACES, ACTION = ['a0', 'a1', 'a2'], ['t0', 't1', 't2'], 'Engine.SeqAct_CrowdSpawner.CrowdTargetActionInfo'
axes = lambda key, lo, hi, **k: [F(f'{key}+{4 * n}', 'f', lo, hi, **k) for n in range(3)]
label = lambda m, at: next((k for k, v in m.objects.items() if v == at), at)
word = lambda m, at: struct.unpack('<I', m.uc.mem_read(at, 4))[0]
some = lambda *v: dict(choices=[bits(float(x)) for x in v])


def write(m, at, data):
    """What the answer writes counts as written by the function."""
    for k in range(len(data)):
        m.written.setdefault(at + k, m.uc.mem_read(at + k, 1)[0])
    m.uc.mem_write(at, data)


def add(m, this, args):
    """TArray::Add. The list on the stack gets a block of the case."""
    data, count = struct.unpack('<Ii', m.uc.mem_read(this, 8))
    if not data:
        m.uc.mem_write(this, struct.pack('<I', m.spans_by_label['room']))
    m.uc.mem_write(this + 4, struct.pack('<i', count + args[0]))
    return count


def blended(m, this, args):
    key = f'blend.{label(m, this)}'
    m.log[key + '.count'] = m.log.get(key + '.count', 0) + 1
    m.log[key + '.target'], m.log[key + '.seconds'] = args[0], args[1]
    return 0


def named(m, this, args):
    m.log['clipname'] = args[0]
    return 0


def played(m, this, args):
    m.log['plays'] = m.log.get('plays', 0) + 1 + 100 * (args[0] != 0 or real(args[1]) != 1 or args[2] != 0)
    return 0


def moved(m, this, args):
    actor, delta, turn = args[0], args[1], args[2]
    if label(m, actor) != 'agent' or args[3]:
        raise BenchFailure('another move')
    at = m.layout.of('CrowdAgent')[1]
    where = actor + 0xE8
    old, step = (struct.unpack('<3f', m.uc.mem_read(x, 12)) for x in (where, delta))
    write(m, where, struct.pack('<3I', *(bits(real(bits(a)) + b) for a, b in zip(old, step))))
    write(m, actor + 0xF4, bytes(m.uc.mem_read(turn, 12)))
    return 1


def turned(m, this, args):
    write(m, this + 0xF4, struct.pack('<3I', *args[:3]))
    return 0


def line(m, this, args):
    _, end, start, extent, flags, source, light = args
    v, room = m.log['values'], m.spans_by_label['hits']
    for name, at in (('ray.from', start), ('ray.to', end)):
        for k in range(3):
            m.log[f'{name}+{4 * k}'] = word(m, at + 4 * k)
    m.log['ray.flags'] = flags
    hits = [x for x, k in (('volume', 'pit'), ('floor', 'ground.hit')) if v[k]]
    for n, x in enumerate(hits):
        at = room + 64 * n
        m.uc.mem_write(at, struct.pack('<II', room + 64 * (n + 1) if n + 1 < len(hits) else 0, m.objects[x]))
        m.uc.mem_write(at + 8, struct.pack('<3I', 0, 0, v['ground.z']))
        m.uc.mem_write(at + 0x20, struct.pack('<I', v['ground.time'] if x == 'floor' else 0))
    return room if hits else 0


def after(m):
    m.log['rand'] = m.log.get('rand', m.log['values']['seed'])
    for key in ('plays', 'blend.speed.count', 'blend.action.count', 'event.SpawnActionEffect', 'event.PlayDeath'):
        m.log.setdefault(key, 0)


def event(name, count=True):
    def answer(m, this, args):
        m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
        return 0
    return answer


def together(values, r):
    """People and places at the distances that count, not anywhere in the world."""
    at = [r.uniform(-20000, 20000) for _ in range(3)]
    def put(key, reach):
        far = [r.gauss(0, 1) for _ in range(3)]
        size = reach * r.random() / math.sqrt(sum(x * x for x in far))
        for k in range(3):
            values[f'{key}+{4 * k}'] = bits(at[k] + far[k] * size * (.1 if k == 2 else 1))
    for k in range(3):
        values[f'agent.Location+{4 * k}'] = bits(at[k])
    for x in OTHERS:
        put(x + '.Location', 200)
    for x in PLACES:
        put(x + '.Location', 3000)
    for x in ('n0', 'n1'):
        put(x + '.Location', 900)
    if r.random() < .5:  # he already goes to one of them
        x = r.choice(PLACES)
        for k in range(3):
            values[f'agent.CurrentMoveTargetPos+{4 * k}'] = values[f'{x}.Location+{4 * k}']


SPAWNER = [F('self.AwareUpdateInterval', 'i', choices=[1, 5, 1000]), F('self.AwareRadius', 'f', **some(25)), F('self.AvoidOtherStrength', 'f', **some(300, 1500)), F('self.AvoidOtherRadius', 'f', **some(80, 100, 180)),
           F('self.MatchVelStrength', 'f', **some(.0001, .6)), F('self.ToPathStrength', 'f', **some(480, 200)), F('self.FollowPathStrength', 'f', **some(1, 30)), F('self.PathDistance', 'f', **some(55, 300)),
           F('self.ToAttractorStrength', 'f', **some(550, 50)), F('self.MaxYawRate', 'f', **some(80000, 40000)), F('self.SpeedBlendStart', 'f', **some(150)), F('self.SpeedBlendEnd', 'f', **some(180)),
           F('self.ActionBlendTime', 'f', **some(0, .1)), F('self.ReActionDelay', 'f', **some(1000000, 1, 1)), F('self.RotateToTargetSpeed', 'f', **some(1, .1)), F('self.CrowdNodeClass', 'i', choices=[0])]
AGENT = [F('agent.AwareUpdateFrameCount', 'i', 0, 6), F('agent.VelDamping', 'f', 0, .03, far=False), F('agent.AgentState', 'y', choices=[0, 0, 1]), F('agent.EndActionTime', 'f', 0, 100, far=False),
         F('agent.NextActionTime', 'f', 0, 100, far=False), F('agent.bHadNearbyTarget', 'b'), F('agent.bRotateToTargetRot', 'b'), F('agent.bTargetZPosInitialized', 'b'), F('agent.ConformTraceFrameCount', 'i', 0, 3),
         F('agent.InterpZTranslation', 'f', -10, 10), F('agent.LifeSpan', 'f', **some(0)), *axes('agent.CurrentMoveTargetPos', -20000, 20000), *axes('agent.Velocity', -300, 300, far=False),
         *[F(f'agent.{x}+{4 * k}', 'i', -m, m, far=False) for x in ('Rotation', 'ToTargetRot') for k, m in enumerate((16384, 40000, 16384))],
         *axes('agent.Location', -20000, 20000), F('agent.NearestPath', 'r:path'), F('agent.SpeedBlendNode', 'r:speed', choices=[1, 1, 0]), F('agent.ActionBlendNode', 'r:action', choices=[1, 1, 0]),
         F('agent.ActionSeqNode', 'r:clip', choices=[1, 1, 0]), F('agent.SkeletalMeshComponent', 'r:mesh', choices=[1]), F('mesh.SkeletalMesh', 'i', choices=[0])]  # ours measures his box; the walk does not need it
AROUND = [*[f for n, x in enumerate(OTHERS) for f in (F(f'agent.NearbyAgents[{n}]', f'r:{x}'), *axes(x + '.Location', -20000, 20000), *axes(x + '.Velocity', -300, 300, far=False))],
          *[f for n, x in enumerate(PLACES) for f in (F(f'self.AssignedMoveTargets[{n}]', f'r:{x}'), *axes(x + '.Location', -20000, 20000), F(x + '.Attraction', 'f', **some(1, 1, -1, 2, .5)), F(x + '.bAttractorEnabled', 'b', choices=[1, 1, 0]),
            F(x + '.bAttractionFalloff', 'b'), F(x + '.bActionAtThisAttractor', 'b', choices=[0, 0, 1]), F(x + '.bKillWhenReached', 'b'), F(x + '.ActionRadiusScale', 'f', **some(1, 4)), F(x + '.KillDist', 'f', **some(256, 1000)),
            F(x + '.ActionTarget', 'r:goal', choices=[0, 1]), F(f'c{n}.CollisionRadius', 'f', 100, 4000, far=False))], *axes('goal.Location', -20000, 20000),
          F('path.Start', 'r:n0', choices=[1, 1, 1, 0]), *axes('n0.Location', -20000, 20000), *axes('n1.Location', -20000, 20000)]
CLIPS = [f for n in range(3) for f in (F(f'd{n}.bCanBeBaked', 'b', choices=[0]), F(f'd{n}.bIsDirty', 'b', choices=[0]))] + [F('d0.Constant', 'f', 0, 3), F('d1.Constant', 'f', 0, 9), F('d2.Constant', 'f', 0, 9)] + \
    [f for n in range(2) for f in (F(f'self.TargetActions[{n}].AnimName+0', 'i', 1, 9, far=False), F(f'self.TargetActions[{n}].AnimName+4', 'i', choices=[0]), F(f'self.TargetActions[{n}].bFireEffects', 'b'))]
ALIVE = [F(x + '.bDeleteMe', 'b', choices=[0]) for x in [*OTHERS, *PLACES, 'n0', 'n1']]  # the PC empties the reference, ours reads the flag
GROUND = [F('self.ConformTraceDist', 'f', **some(40, 75)), F('self.ConformTraceInterval', 'i', choices=[1, 2]), F('ground.hit', 'b'), F('ground.time', 'f', 0, .99, far=False), F('ground.z', 'f', -20000, 20000), F('pit', 'b', choices=[0, 0, 0, 1]),
          F('volume.bPainCausing', 'b'), F('volume.bCrowdAgentsPlayDeathAnim', 'b')]
OUT = [*[(f'clip.RootBoneOption[{n}]', 'y') for n in range(3)], *[(f'agent.{x}+{4 * k}', kind) for x, kind in (('Location', 'f'), ('Velocity', 'f'), ('Rotation', 'i'), ('CurrentMoveTargetPos', 'f'), ('ToTargetRot', 'i')) for k in range(3)], ('agent.AwareUpdateFrameCount', 'i'),
       ('agent.ConformTraceFrameCount', 'i'), ('agent.AgentState', 'y'), ('agent.EndActionTime', 'f'), ('agent.NextActionTime', 'f'), ('agent.bHadNearbyTarget', 'b'), ('agent.bRotateToTargetRot', 'b'), ('agent.bTargetZPosInitialized', 'b'),
       ('agent.InterpZTranslation', 'f'), ('agent.LifeSpan', 'f'), ('agent.NearestPath', 'r'), ('mesh.RootMotionMode', 'y'), ('rand', 'i'), ('plays', 'i'), ('event.SpawnActionEffect', 'i'), ('event.PlayDeath', 'i'),
       *[(f'blend.{x}.{k}', 'i' if k == 'count' else 'f') for x in ('speed', 'action') for k in ('count', 'target', 'seconds')]]


def crowd(name, title, conform, targets, note=''):
    CASES.append(Case(name, 0xFBEFD0, 0xFC016F, SRC, {'self': 'SeqAct_CrowdSpawner', 'agent': 'CrowdAgent', **{x: 'CrowdAgent' for x in OTHERS}, **{x: 'CrowdAttractor' for x in PLACES}, **{f'c{n}': 'CylinderComponent' for n in range(3)},
        'goal': 'NavigationPoint', 'n0': 'TdCrowdPathNode', 'n1': 'TdCrowdPathNode', 'path': 'TdCrowdReachSpec', 'speed': 'AnimNodeBlend', 'action': 'AnimNodeBlend', 'clip': 'AnimNodeSequence', 'mesh': 'SkeletalMeshComponent',
        **{f'd{n}': 'DistributionFloatConstant' for n in range(3)}, 'floor': 'StaticMeshActor', 'volume': 'PhysicsVolume', 'info': 'WorldInfo', 'level': 'WorldInfo'},
        [F('dt', 'f', .004, .06, far=False), F('level.TimeSeconds', 'f', 0, 100, far=False), F('seed', 'i', 0, 2000000000), F('found', 'b'), *SPAWNER, F('self.bConformToBSP', 'b', choices=conform), F('self.bConformToWorld', 'b', choices=conform),
         *AGENT, *AROUND, *(CLIPS if targets else CLIPS[:9]), *GROUND, *ALIVE], OUT + ([(f'ray.{x}+{4 * k}', 'f') for x in ('from', 'to') for k in range(3)] + [('ray.flags', 'i')] if conform == [1] else []),
        title=title, args=['&agent', 'dt'], host='crowd_step', host_args=[], shape=together, same_estimate=True, note=note, after=after,
        arrays={'self.AssignedMoveTargets': 3, 'agent.NearbyAgents': 3, 'self.TargetActions': (2 if targets else 0, ACTION), 'self.ActionAnimNames': 0},
        refs={**{f't{n}.CylinderComponent': f'c{n}' for n in range(3)}, 'agent.Spawner': 'self', 'path.End+0': 'n1', 'self.ActionDuration.Distribution': 'd0', 'self.ActionInterval.Distribution': 'd1', 'self.TargetActionInterval.Distribution': 'd2',
              'world+284': 'hash', 'hash+0': 'table'}, words={'table+36': 0x102D620}, blocks={'room': 64, 'hits': 192, 'world': 512, 'hash': 16, 'table': 64}, readable=['room', 'hits'], pointers={WORLD: 'world'},
        classes={'volume': PHYSICS_VOLUME, 'floor': 0}, scratch={0: 4, 'room': 64, MEMORY: 4},
        ignored={**{f'agent.NearbyAgents+{k}': 'the list itself: what is found has no case' for k in (0, 4, 8)}, **{f'clip.RootBoneOption+{k}': 'three bytes, 0 on both sides' for k in ()}},
        globals={MEMORY: 0, MEMORY + 12: 0, 0x1F78AA0: 0, 0: 0, 0x2020740: 0, 0x2027FD8: 0, 0x1F734D0: 0, **ALLOCATOR['globals'], 0x1A8B7C8: 0x131173E},
        code=[(0xFBCBE0, 0xFBCC4E), (0xFBC500, 0xFBC603), (0xFBC610, 0xFBC872), (0xFBC880, 0xFBCA85), (0x4250E0, 0x4251A8), (0x1169EB0, 0x1169F28), (0xDDF520, 0xDDF526), (0x116E670, 0x116E6CE), (0xB5F7D0, 0xB5F7D3), (0xB96DA0, 0xB96DA3)],
        stubs={0x102D620: Stub('who is near: nobody', 4, lambda m, *a: 0), 0xFBD450: Stub('the nearest path', 0, lambda m, *a: m.objects['path'] if m.log['values']['found'] else 0), 0x40ADC0: Stub('TArray::Add', 3, add),
               0x131173E: Stub('rand', 0, rand), 0xB83190: Stub('time', 0, lambda m, *a: real(m.log['values']['level.TimeSeconds']), 'f'), 0xCEE1B0: Stub('SetBlendTarget', 2, blended), 'AnimNodeSequence+0x154': Stub('SetAnim', 2, named),
               'AnimNodeSequence+0x114': Stub('PlayAnim', 3, played), 0xFBBF60: Stub('the event SpawnActionEffect', 3, event('SpawnActionEffect')), 0xEEF970: Stub('SetRotation', 3, turned), 0xC12050: Stub('MoveActor', 5, moved),
               0xC10F70: Stub('MultiLineCheck', 7, line), 'CrowdAgent+0x318': Stub('PlayDeath', 0, event('PlayDeath')), 0x404320: Stub('give memory back', 1, lambda *a: 0)},
        tables=ALLOCATOR['tables']))


CASES = []
crowd('crowd_step', 'USeqAct_CrowdSpawner::UpdateAgent', [0], True, 'without the line to the ground, as all the spawners of the game')
crowd('crowd_step_ground', 'USeqAct_CrowdSpawner::UpdateAgent, on the ground', [1], True)
crowd('crowd_step_plain', 'USeqAct_CrowdSpawner::UpdateAgent, without clips for the places', [0], False)


# Who is near. The octree of all actors with one cell: three members, and the one who asks.
MEMBERS = {'a0': 'm0', 'a1': 'm1', 'a2': 'm2', 'agent': 'm3'}
MARKS = [c + '.Tag' for c in MEMBERS.values()] + [a + '.OverlapTag' for a in MEMBERS]

# The PC reads the box in the world. Ours makes it from the box of the mesh: here with no scale, shift or turn of its own.
SIZES = [f for x in OTHERS for scale in (f'm{x[1]}.Scale', x + '.DrawScale') for f in (F(scale, 'f', **some(1)), *axes(scale + '3D', 1, 1, **some(1)))] + \
    [F(f'{key}+{4 * k}', 'i', choices=[0]) for x in OTHERS for key in (f'm{x[1]}.Translation', f'm{x[1]}.Rotation', x + '.PrePivot', x + '.Location', x + '.Rotation') for k in range(3)]


def cell_of_actors(m):
    at, held = m.spans_by_label['hash'], m.spans_by_label['cell']
    m.uc.mem_write(at + 4, struct.pack('<I', held))
    m.uc.mem_write(held, struct.pack('<4I', held + 0x20, len(MEMBERS), len(MEMBERS), 0))
    m.uc.mem_write(held + 0x20, struct.pack('<4I', *(m.objects[x] for x in MEMBERS.values())))


def result_room(m, this, args):
    n = m.log['entries'] = m.log.get('entries', 0) + 1
    return m.spans_by_label['results'] + 0x4C * (n - 1)


def found_members(m):
    for x in MEMBERS:
        m.log['found.' + x] = 0
    at = word(m, m.spans_by_label['hash'] + 0xC)
    while at:
        m.log['found.' + label(m, word(m, at + 4))] += 1
        at = word(m, at)


def around_him(v, r):
    reach = real(v['radius'])
    for x in OTHERS:
        for k in range(3):
            half = real(v[f'm{x[1]}.Bounds.BoxExtent+{4 * k}'])
            v[f'm{x[1]}.Bounds.Origin+{4 * k}'] = bits(real(v[f'at+{4 * k}']) + r.choice((-1, 1)) * (half + r.uniform(-1, 1.2) * reach * r.choice((.6, 1))))


CASES.append(Case('crowd_near', 0x102D620, 0x102D729, SRC + ':crowd_touches', {**{a: 'CrowdAgent' for a in MEMBERS}, **{c: 'SkeletalMeshComponent' for c in MEMBERS.values()}, **{f'k{n}': 'SkeletalMesh' for n in range(3)}},
    [*axes('at', -20000, 20000, far=False), F('radius', 'f', **some(25, 25, 80, 400)), *[f for x in OTHERS for f in (F(x + '.bCollideActors', 'b', choices=[1, 1, 1, 0]), F(f'm{x[1]}.CollideActors', 'b', choices=[1]),
     *axes(f'm{x[1]}.Bounds.Origin', -20000, 20000, far=False), *axes(f'm{x[1]}.Bounds.BoxExtent', 0, 200, far=False))], *[F(x, 'i', choices=[0]) for x in MARKS], *SIZES], [('found.' + x, 'i') for x in OTHERS],
    title='FPrimitiveOctree::ActorRadiusCheck (our name)', this='hash', args=['&results', '&agent', '&at', 'radius'], host_args=[], shape=around_him, setup=cell_of_actors, after=found_members,
    refs={**{f'{c}.Owner': a for a, c in MEMBERS.items()}, **{f'{x}.SkeletalMeshComponent': f'm{x[1]}' for x in OTHERS}, **{f'm{n}.SkeletalMesh': f'k{n}' for n in range(3)}},
    blocks={'at': 12, 'hash': 0x90, 'cell': 0x40, 'results': 0x140}, readable=['at', 'cell', 'hash', 'results'], scratch={'hash': 0x90, 'results': 0x140, 0x1F65EA0: 4}, globals={0x1F65EA0: 100}, code=[(0x102C540, 0x102C7AE)],
    ignored={x: 'the mark of a search' for x in MARKS},
    stubs={0x8069E0: Stub('room for a result', 0, result_room), 0x843280: Stub('an empty result', 0, lambda m, this, args: this)},
    note='one cell of the octree. The order of the answers is the one of our lists, not of the octree'))


# The link of the crowd that is nearest to him.
WAY_NODES = ['n0', 'n1', 'n2', 'n3', 'n4']
WAY_LINKS = {'s0': ('n0', 'n1'), 's1': ('n1', 'n2'), 's2': ('n2', 'n3'), 's3': ('n3', 'n4')}
WAY_HELD = ['n0', 's0', 'n1', 's1', 'n2', 's2', 'n3', 's3', 'n4']


def crowd_cell(m):
    one_cell(m, WAY_HELD, WAY_NODES, WAY_LINKS)


def ways(v, r):
    for n in WAY_NODES:
        for k in range(3):
            v[f'{n}.Location+{4 * k}'] = bits(real(v[f'at+{4 * k}']) + r.uniform(-900, 900) * (.1 if k == 2 else 1))


CASES.append(Case('crowd_path', 0xFBD450, 0xFBD5EC, 'src/core/me_navigation.cpp:me_crowd_path', {'level': 'WorldInfo', **{n: 'PathNode' if n == 'n3' else 'TdCrowdPathNode' for n in WAY_NODES}, **{'c' + n: 'CylinderComponent' for n in WAY_NODES}, **{s: 'ReachSpec' for s in WAY_LINKS}},
    [*axes('at', -9000, 9000, far=False), F('distance', 'f', **some(55, 300, 300)), F('n4.nextNavigationPoint', 'r:n0', choices=[0]),
     *[f for n in WAY_NODES for f in (*axes(n + '.Location', -9000, 9000, far=False), F(n + '.bDeleteMe', 'b', choices=[0]), F(f'c{n}.CollisionRadius', 'f', **some(50)), F(f'c{n}.CollisionHeight', 'f', **some(50)))],
     *[f for s in WAY_LINKS for f in (F(s + '.CollisionRadius', 'i', choices=[40, 40, 100]), F(s + '.CollisionHeight', 'i', choices=[100]), F(s + '.bAddToNavigationOctree', 'b', choices=[1]))]],
    [('ret=' + s, 'i') for s in WAY_LINKS], title='the nearest link of the crowd (our name)', eax='at', args=['distance', lambda m: word(m, m.objects['n0'] + 0x34)], ret='r', host_args=[], shape=ways, setup=crowd_cell,
    blocks={'at': 12, 'octree': 0x140, 'gworld': 0x130, **{'held_' + h: 0x40 for h in WAY_HELD}}, readable=['at', 'octree', 'gworld', *['held_' + h for h in WAY_HELD]], arrays={n + '.PathList': 0 if n == 'n4' else 1 for n in WAY_NODES},
    classes={**{n: 0x1FFD9B8 for n in WAY_NODES if n != 'n3'}, 'n3': 0}, refs={'level.NavigationPointList': 'n0', **{f'n{k}.nextNavigationPoint': f'n{k + 1}' for k in range(4)}, **{f'{n}.{c}': 'c' + n for n in WAY_NODES for c in ('CylinderComponent', 'CollisionComponent')},
        **{f'{s}.{k}': e for s, ends in WAY_LINKS.items() for k, e in zip(('Start', 'End'), ends)}, **{f'n{k}.PathList[0]': f's{k}' for k in range(4)}},
    globals={WORLD: 'gworld', 0x2000D20: 1, 0x2000D14: 0, 0x2000D18: 0, 0x2000D1C: 0, 0x2018708: 0, 0x1F78AA0: 0}, scratch={0: 4, 0x2000D14: 12}, code=[*OCTREE_CODE, (0xFBC500, 0xFBC603)], stubs=OCTREE_STUBS,
    note='five nodes and four links, one of them from a node of another kind'))
