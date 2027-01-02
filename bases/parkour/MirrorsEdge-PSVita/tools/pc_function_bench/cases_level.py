"""Natives that a level or a thing in it asks for. Addresses and field names only."""
import struct
from bench import Case, F, bits, real
from cases_anim import cast
from cases_moves import SINES, axes
from pcfn import Stub
from unicorn.x86_const import UC_X86_REG_ESP as ESP

CASES = []
FLAG, PARENT, OWN = 'ReentrantFlag', 'Parent', 'PhysMaterial'

# Two instances and a material. The parents may turn in a circle: the PC then asks the default material of the engine,
# which has none here, as the one of the game.
MATS = {'self': 'MaterialInstanceConstant', 'up': 'MaterialInstanceConstant', 'root': 'Material', 'usual': 'Material',
        **{f'phys{n}': 'PhysicalMaterial' for n in range(3)}}


def engine(m):
    """GEngine and its DefaultMaterial (+0xe8)."""
    m.uc.mem_write(m.spans_by_label['engine'] + 0xE8, struct.pack('<I', m.objects['usual']))


for name, last, title in (('physical_material', 'root', ''), ('physical_material_circle', 'self', ', the parents turn in a circle')):
    CASES.append(Case(name, 0xE969E0, 0xE96A8E, 'src/core/natives_engine.cpp:5585', MATS,
        [F('self.PhysMaterial', 'r:phys0'), F('up.PhysMaterial', 'r:phys1'), F('root.PhysMaterial', 'r:phys2'), F('self.ReentrantFlag', 'b', choices=[0, 0, 0, 1]),
         F('up.ReentrantFlag', 'b', choices=[0, 0, 0, 1]), F('self.Parent', 'r:up', choices=[0, 1, 1, 1]), F('up.Parent', f'r:{last}', choices=[0, 1, 1, 1]),
         F('usual.PhysMaterial', 'r:phys0', choices=[0])],
        [('ret', 'b'), *[(f'ret=phys{n}', 'b') for n in range(3)], ('self.ReentrantFlag', 'b'), ('up.ReentrantFlag', 'b')], title='UMaterialInstance::GetPhysicalMaterial' + title, ret='b', host_args=[],
        host='native:GetPhysicalMaterial', blocks={'engine': 0x100}, pointers={0x1FF8B20: 'engine'}, globals={0x1F78AA0: 0}, readable=['engine'], setup=engine, code=[(0xE79DB0, 0xE79DB4)], scratch={0: 4},
        note='the default material of the engine has no PhysMaterial'))


def box(m, this, args):
    """AActor::GetComponentsBoundingBox (0x00b938b0): the cylinders that collide. The actor has two."""
    v, low, high = m.log['values'], None, None
    for n in ('own', 'other'):
        if v[f'{n}.CollideActors']:
            r, h = real(v[f'{n}.CollisionRadius']), real(v[f'{n}.CollisionHeight'])
            at = [real(v[f'{n}.Translation+{4 * k}']) for k in range(3)]
            a, b = [at[0] - r, at[1] - r, at[2] - h], [at[0] + r, at[1] + r, at[2] + h]
            low, high = (a, b) if low is None else ([min(x, y) for x, y in zip(low, a)], [max(x, y) for x, y in zip(high, b)])
    m.uc.mem_write(args[0], struct.pack('<6f', *low, *high))
    return args[0]


for name, pc, end, kind, title in (('size_of_a_node', 0xEAA0E0, 0xEAA115, 'NavigationPoint', 'ANavigationPoint::GetBoundingCylinder'),
                                   ('size_of_a_pawn', 0xF36D80, 0xF36DD8, 'TdBotPawn', 'APawn::GetBoundingCylinder'),
                                   ('size_of_an_actor', 0xB965E0, 0xB96655, 'KActor', 'AActor::GetBoundingCylinder')):
    CASES.append(Case(name, pc, end, 'src/core/me_training.cpp:46', {'self': kind, 'own': 'CylinderComponent', 'other': 'CylinderComponent'},
        [*[F(f'{n}.{k}', 'f', 1, 200, far=False) for n in ('own', 'other') for k in ('CollisionRadius', 'CollisionHeight')],
         *[F(f'{n}.Translation+{4 * k}', 'f', choices=[0, 0, bits(20.), bits(-35.)]) for n in ('own', 'other') for k in range(3)], F('own.CollideActors', 'b'), F('other.CollideActors', 'b', choices=[1]),
         *([F('self.CylinderComponent', 'r:own', choices=[0, 1, 1])] if kind != 'KActor' else []),
         *([F('self.CollisionComponent', 'r:own')] if kind == 'TdBotPawn' else [])],
        [('radius', 'f'), ('height', 'f')], title=title, blocks={'radius': 4, 'height': 4}, args=['&radius', '&height'], host_args=['radius', 'height'], host='native:GetBoundingCylinder',
        words={'self.ObjectFlags': 0, 'self.Outer': 0} if kind == 'TdBotPawn' else {}, arrays={'self.Components': 2}, refs={'self.Components[0]': 'own', 'self.Components[1]': 'other'}, code=[(0xB965E0, 0xB96655)], stubs={0xB938B0: Stub('the box of what collides', 2, box)}))


def rand(m, this, args):
    seed = m.log['rand'] = (m.log.get('rand', m.log['values']['seed']) * 214013 + 2531011) & 0xFFFFFFFF
    return seed >> 16 & 32767


def told(name, *fields):
    """A call of the native `name` on the tree of the agent: counted, with its arguments."""
    def call(m, this, args):
        m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
        for n, f in enumerate(fields):
            m.log[f'event.{name}.{f}'] = args[n]
        return 0
    return call


DEATHS = {'SetAnim': ('Sequence', 'Sequence+4'), 'PlayAnim': ('bLoop', 'InRate', 'StartTime'), 'SetBlendTarget': ('BlendTarget', 'BlendTime')}
CASES.append(Case('crowd_death', 0xFBCA90, 0xFBCB55, 'src/core/me_training.cpp:play_crowd_death',
    {'self': 'CrowdAgent', 'spawner': 'SeqAct_CrowdSpawner', 'clip': 'AnimNodeSequence', 'mix': 'AnimNodeBlend'},
    [F('seed', 'i', 0, 2000000000), F('self.Spawner', 'r:spawner', choices=[1]), F('self.ActionSeqNode', 'r:clip', choices=[0, 1, 1, 1]), F('self.ActionBlendNode', 'r:mix', choices=[0, 1, 1, 1]),
     F('spawner.ActionBlendTime', 'f', 0, 2), F('self.AgentState', 'y', 0, 3), F('self.bRotateToTargetRot', 'b'), F('self.EndActionTime', 'f', 0, 100),
     *[F(f'spawner.DeathAnimNames[{n}]' + plus, 'i', choices=[k]) for n, x in enumerate((1, 2, 3)) for plus, k in (('', x), ('+4', 0))]],
    [('self.AgentState', 'y'), ('self.EndActionTime', 'f'), ('self.bRotateToTargetRot', 'b'),
     *[(f'event.{n}', 'i') for n in DEATHS], *[(f'event.{n}.{f}', 'f' if f in ('InRate', 'StartTime', 'BlendTarget', 'BlendTime') else 'i') for n, x in DEATHS.items() for f in x]],
    title='ACrowdAgent::PlayDeath', arrays={'spawner.DeathAnimNames': 3}, elements={'spawner.DeathAnimNames': 'Core.Object.Vector2D'}, host='native:PlayDeath', host_args=[], globals={0x1A8B7C8: 0x131173E},
    stubs={0x131173E: Stub('rand', 0, rand), 0xCEE1B0: Stub('UAnimNodeBlend::SetBlendTarget', 2, told('SetBlendTarget', *DEATHS['SetBlendTarget'])),
           0xD04450: Stub('UAnimNodeSequence::SetAnim', 2, told('SetAnim', *DEATHS['SetAnim'])), 0xD02C10: Stub('UAnimNodeSequence::PlayAnim', 3, told('PlayAnim', *DEATHS['PlayAnim']))}))

for name, pc, end, slots in (('Play', 0xF3E060, 0xF3E132, {0xF39950: 2}), ('Pause', 0xF3E140, 0xF3E1F2, {0xF39960: 1}), ('Stop', 0xF3E200, 0xF3E2C0, {0xF39970: 0, 0xF39920: 0})):
    CASES.append(Case('movie_' + name.lower(), pc, end, 'src/core/me_training.cpp:movie_' + name.lower(), {'self': 'TextureMovie', 'film': 'CodecMovie'},
        [F('self.Paused', 'b'), F('self.Stopped', 'b'), F('self.Looping', 'b')], [('self.Paused', 'b'), ('self.Stopped', 'b')], title='UTextureMovie::' + name, refs={'self.Decoder': 'film'},
        host='native:' + name, host_args=[], globals={0x1F78AA0: 0, 0x1FFA628: 0}, stubs={at: Stub('the decoder', n, lambda *a: 0) for at, n in slots.items()},
        note='the state only: ours has no decoder of films'))

CASES.append(Case('root_axis_option', 0xCF32A0, 0xCF32E4, 'src/core/natives_anim.cpp:n_SetRootBoneAxisOption', {'self': 'TdAnimNodeSlot', **{f'clip{n}': 'AnimNodeSequence' for n in range(3)}},
    [F('self.CustomChildIndex', 'i', choices=[0xFFFFFFFF, 0, 1, 1, 2, 2]), *[F(f'self.Children[{n}].Anim', f'r:clip{n}', choices=[0, 1, 1, 1]) for n in range(3)], *[F(a, 'i', 0, 2) for a in 'xyz'],
     *[F(f'clip{n}.RootBoneOption[{k}]', 'y', 0, 2) for n in range(3) for k in range(3)]],
    [(f'clip{n}.RootBoneOption[{k}]', 'y') for n in range(3) for k in range(3)], title='UAnimNodeSlot::SetRootBoneAxisOption', args=['x', 'y', 'z'],
    host='native:SetRootBoneAxisOption', arrays={'self.Children': 3}, elements={'self.Children': 'Engine.AnimNodeBlendBase.AnimBlendChild'}, stubs={0xCF0580: cast()}))


# What a controller sees. The rays are answered by the case.
def sees(source):
    def ray(m, this, args):
        hit, asks, end, start, flags, extent, light = args
        n = m.log['rays'] = m.log.get('rays', 0) + 1
        for k, x in enumerate((*struct.unpack('<3I', m.uc.mem_read(start, 12)), *struct.unpack('<3I', m.uc.mem_read(end, 12)))):
            m.log[f'ray{n - 1}+{4 * k}'] = x
        m.log.update(flags=flags, by_pawn=int(asks == m.objects.get('pawn')))
        assert asks == m.objects[source] and not light and not any(m.uc.mem_read(extent, 12))
        wall = m.log['values'][f'wall{n - 1}']
        m.uc.mem_write(hit + 4, struct.pack('<I', m.objects['wall'] if wall else 0))
        return int(not wall)
    return Stub('SingleLineCheck', 7, ray)


def in_sight(v, r):
    d = r.choice((1, 20, 60, 300, 1500, 2100, 6000, 9000))
    for k in range(3):
        at = real(v[f'other.Location+{4 * k}'])
        for eye in ('from', 'pawn.Location', 'target.Location', 'self.Location'):
            v[f'{eye}+{4 * k}'] = bits(at + r.uniform(-d, d) / 1.6)


def one_cylinder(m, this, args):
    r, h = (real(m.log['values'][f'cylinder.Collision{n}']) for n in ('Radius', 'Height'))
    m.uc.mem_write(args[0], struct.pack('<6f', -r, -r, -h, r, r, h))
    return args[0]


NO_RAY = lambda m: m.log.update(rays=0, by_pawn=0)
RAYS = [('rays', 'i'), *[(f'ray{n}+{4 * k}', 'f') for n in range(5) for k in range(6)]]
for name, me, other in (('line_of_sight_pilot', 'TdAI_HeliController', 'TdPlayerPawn'), ('line_of_sight_player', 'TdPlayerController', 'TdBotPawn'), ('line_of_sight_thing', 'TdPlayerController', 'KActor')):
    human, body = me == 'TdPlayerController', other != 'KActor'
    CASES.append(Case(name, 0xFA8A90, 0xFA9199, 'src/core/me_ai.cpp:me_line_of_sight',
        {'self': me, 'other': other, 'pawn': 'TdPlayerPawn' if human else 'TdBotPawn', 'target': 'Actor', 'cylinder': 'CylinderComponent', 'wall': 'Actor'},
        [*[x for a in ('from', 'other.Location', 'pawn.Location', 'target.Location', 'self.Location') for x in axes(a, -5000, 5000, far=False)], F('given', 'b'), F('pawn.BaseEyeHeight', 'f', 0, 80, far=False),
         *([F('other.BaseEyeHeight', 'f', 0, 80, far=False), F('self.Enemy', 'r:other')] if body else [F('self.Enemy', 'r:pawn', choices=[0])]), F('cylinder.CollisionHeight', 'f', 1, 200, far=False), F('cylinder.CollisionRadius', 'f', 1, 200, far=False), F('cylinder.CollideActors', 'b', choices=[1]), *axes('cylinder.Translation', 0, 0, choices=[0]),
         F('self.bIsPlayer', 'b', choices=[int(human)]), F('self.Pawn', 'r:pawn', choices=[0, 1, 1, 1]), F('other.CollisionComponent', 'r:cylinder', choices=[1] if body else [0, 1, 1]),
         *([F('target.bDeleteMe', 'b', choices=[0]), F('pawn.bDeleteMe', 'b', choices=[0]), F('self.ViewTarget', 'r:pawn' if body else 'r:target', choices=[1]), F('self.PlayerCamera', 'r:pawn', choices=[0]), F('self.RealViewTarget', 'r:pawn', choices=[0])] if human else []), *[F(f'wall{n}', 'i', choices=[0, 1, 1, 1, 1, 1]) for n in range(5)]],
        [('ret', 'b'), *RAYS, ('flags', 'i')], title='AController::LineOfSightTo', args=['&other', 0, lambda m: m.spans_by_label['from'] if m.log['values']['given'] else 0, 0], ret='b', host='line_of_sight', host_args=[], shape=in_sight,
        blocks={'from': 12}, readable=['from'], code=[(0xB8EC40, 0xB8EC61), (0xB99640, 0xB99643), (0xF36D80, 0xF36DD8), (0xB965E0, 0xB96655), (0xFA3C20, 0xFA3C2F), (0xFA6680, 0xFA67E0), (0xB5F7B0, 0xB5F7B3)],
        globals={0x1FFBCA4: 0}, setup=NO_RAY, arrays={'other.Components': 1}, refs={'other.Components[0]': 'cylinder', **({'other.CylinderComponent': 'cylinder'} if body else {})},
        stubs={0xC14910: sees('self'), 0xB976C0: Stub('nothing', 1, lambda *a: 0), 0xB938B0: Stub('the box of his components', 2, one_cylinder), 0xB92990: Stub('a cylinder', 0, lambda m, this, args: struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ESP) + 4, 4))[0])}, note='the walls are inputs: which one a ray hits is not compared'))


# The kind of collision that a level or a script gives to an actor. Its components leave the scene and come back: not here.
SHAPE = [f'part.{x}' for x in ('CollideActors', 'BlockActors', 'BlockZeroExtent', 'BlockNonZeroExtent', 'BlockRigidBody')]
KIND = ['self.bCollideActors', 'self.bBlockActors', 'self.BlockRigidBody', *SHAPE]


def no_block_left(v, r):
    """The PC keeps bBlockActors of an actor without collision, ours clears it. No level turns such an actor on again."""
    if v['type'] == 1:
        v['self.bBlockActors'] = 0


CASES.append(Case('collision_type', 0xBA8E70, 0xBA8E7F, 'src/core/actor_collision.cpp:set_collision_type', {'self': 'KActor', 'part': 'StaticMeshComponent'},
    [F('type', 'y', 1, 7), F('self.bDeleteMe', 'b', choices=[0]), F('self.CollisionType', 'y', 0, 7), F('self.bWorldGeometry', 'b'), F('self.CollisionComponent', 'r:part', choices=[0, 1, 1, 1, 1, 1]), F('part.bAttached', 'b', choices=[0]), *[F(x, 'b') for x in KIND]],
    [('self.CollisionType', 'y'), *[(x, 'b') for x in KIND]], title='AActor::SetCollisionType', args=['type'], host='collision_type', host_args=[], shape=no_block_left, arrays={'self.Components': 1}, refs={'self.Components[0]': 'part'},
    code=[(0xBA6E60, 0xBA72C0), (0xBA6D80, 0xBA6E59)], stubs={0xBA4880: Stub('no actor above in the archetypes', 0, lambda *a: 0), 0xB5F1F0: Stub('where the actor is', 1, lambda m, this, args: args[0])}, globals={0x1F78AA0: 0, 0x1FFBEE8: 1}, scratch={0: 4},
    note='type 0, the class defaults, is read only'))


def before_him(v, r):
    """The place at a turn from the look, about the edge of the cone, and near the end of his sight."""
    import math
    yaw, pitch = r.uniform(-math.pi, math.pi), r.uniform(-1., 1.)
    off, far = r.choice((0, .3, .9, 1.5, 3.)) * r.choice((-1, 1)), r.choice((0., .5, 200., 1500., 4999., 5001.))
    way = (math.cos(yaw) * math.cos(pitch) * far, math.sin(yaw) * math.cos(pitch) * far, math.sin(pitch) * far)
    v['look+0'], v['look+4'] = int(pitch * 32768 / math.pi) & 0xFFFFFFFF, int((yaw + off) * 32768 / math.pi) & 0xFFFFFFFF
    for k in range(3):
        v[f'to+{4 * k}'] = bits(real(v[f'from+{4 * k}']) + way[k])


for name, host, walls, out in (('see_by_points', 'see_by_points', [0, 0, 1], [('rays', 'i'), *[(f'ray0+{4 * k}', 'f') for k in range(6)], ('flags', 'i'), ('by_pawn', 'b')]),
                               ('see_by_points_script', 'native:CanSeeByPoints', [0], [])):  # the native of the script, in a world without a wall
    CASES.append(Case(name, 0xFA52A0, 0xFA54CE, 'src/core/me_ai.cpp:me_can_see_by_points', {'self': 'TdPlayerController', 'pawn': 'TdPlayerPawn', 'wall': 'Actor'},
        [*axes('from', -5000, 5000, far=False), *axes('to', -5000, 5000, far=False), *[F(f'look+{4 * k}', 'i', -32768, 32768) for k in range(3)], F('self.Pawn', 'r:pawn', choices=[0, 1, 1, 1, 1, 1, 1, 1]),
         F('pawn.SightRadius', 'f', choices=[bits(5000.), bits(5000.), bits(1000.)]), F('pawn.PeripheralVision', 'f', choices=[bits(-.4), bits(.2), bits(.7), bits(-1.)]), F('wall0', 'i', choices=walls)],
        [('ret', 'b'), *out], title='AController::CanSeeByPoints', ret='b',
        args=[*[f'{a}+{4 * k}' for a in ('from', 'to', 'look') for k in range(3)]], host=host, host_args=[] if host == name else [f'{a}+{4 * k}' for a in ('from', 'to', 'look') for k in range(3)], shape=before_him, code=[(0x1172060, 0x1172130), (0x4A0D70, 0x4A0F10)], tables=SINES,
        globals={0x1FFBCA4: 0}, setup=NO_RAY, stubs={0xC14910: sees('pawn'), 0x843280: Stub('an empty hit', 0, lambda *a: 0)}))


# The same question with a volume between the two places. The PC tells the ray who asks and with which flags, and then its own rule of the
# volume says whether the volume stops such a ray. A volume for the walks of policemen lets a look through, one against policemen stops a living one.
def told_ray(m, this, args):
    m.log.update(rays=1, asks=args[1], flags=args[4])
    return 1


def through_the_volume(rule):
    def after(m):
        m.log['seen'] = int(m.log['rays'] and not m.run(m.objects['volume'], [0, m.log['asks'], m.log['flags']], 'i', rule))
    return after


def alive(m, this, args):
    at, = struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ESP) + 4, 4))
    return at if at == m.objects['pawn'] else 0


for name, volume, rule, end, more in (
        ('see_past_a_volume_for_walks', 'TdAIBlockingVolume', 0x122CCB0, 0x122CCF9, {}),
        ('see_past_a_volume_for_policemen', 'TdAIPawnBlockingVolume', 0x122D1B0, 0x122D268, dict(classes={'pawn': 0x205635C}, stubs={
            0x408930: Stub('is a policeman', 1, lambda m, this, args: int(this == m.objects['pawn'])), 0x11F3660: Stub('is a TdPawn', 0, alive)}))):
    policeman = [F('pawn.Health', 'i', choices=[100, 100, 1, 0]), F('pawn.MovementState', 'y', choices=[1, 2, 76, 77]), F('pawn.bIgnoreAIPawnBlockingVolumes', 'b', choices=[0, 0, 1])] if more else []
    CASES.append(Case(name, 0xFA52A0, 0xFA54CE, 'src/core/me_ai.cpp:me_can_see_by_points', {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'volume': volume},
        [*axes('from', -5000, 5000, far=False), *axes('to', -5000, 5000, far=False), *[F(f'look+{4 * k}', 'i', -32768, 32768) for k in range(3)], F('self.Pawn', 'r:pawn', choices=[0, 1, 1, 1, 1, 1, 1, 1]),
         F('pawn.SightRadius', 'f', choices=[bits(5000.)]), F('pawn.PeripheralVision', 'f', choices=[bits(-.4), bits(-1.)]), F('volume.bWorldGeometry', 'b', choices=[1]), *policeman],
        [('seen', 'b')], title='AController::CanSeeByPoints past a ' + volume, args=[f'{a}+{4 * k}' for a in ('from', 'to', 'look') for k in range(3)], host='see_past_a_volume', host_args=[],
        shape=before_him, code=[(0x1172060, 0x1172130), (0x4A0D70, 0x4A0F10), (rule, end), (0x1233460, 0x1233479)], tables=SINES, classes=more.get('classes'), globals={0x1FFBCA4: 0, **({0x20563A8: 1} if more else {})},
        setup=lambda m: m.log.update(rays=0), after=through_the_volume(rule), stubs={0xC14910: Stub('SingleLineCheck', 7, told_ray), 0x843280: Stub('an empty hit', 0, lambda *a: 0), **more.get('stubs', {})}))
