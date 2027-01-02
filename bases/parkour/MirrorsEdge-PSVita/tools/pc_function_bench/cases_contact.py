"""Which actor stops which. Addresses, field names and thresholds only."""
import math
import struct
from bench import Case, F, bits, real
from pcfn import Stub
from cases import PC_SINES, SINES
from cases_anim import fmod
from cases_moves import find
from cases_walk import PLACE, listed, struck, tell, told, triple

ACTORS = {'door': 'InterpActor', 'crate': 'KAsset', 'she': 'TdPlayerPawn', 'wall': 'BlockingVolume', 'air': 'PhysicsVolume', 'mind': 'TdPlayerController',
          'shot': 'Projectile', 'fence': 'TdAIBlockingVolume', 'gate': 'TdAIPawnBlockingVolume', 'car': 'Vehicle'}
NAMES = list(ACTORS)
FLAGS = {'bWorldGeometry': [0, 0, 0, 1], 'bIgnoreEncroachers': [0, 0, 1], 'bIgnoreRigidBodyPawns': [0, 1], 'bCollideActors': [1, 1, 0], 'bCollideWorld': [1, 1, 0], 'bBlockActors': [1, 1, 1, 0]}


def choose(m):
    m.objects['chosen'] = m.objects[NAMES[m.log['values']['one']]]


CASES = [Case('blocked_by', 0xB91DB0, 0xB91E6B, 'src/core/actor_collision.cpp:749', {**ACTORS, 'part': 'CylinderComponent'},
              [F('one', 'i', choices=list(range(len(NAMES)))), F('two', 'i', choices=list(range(len(NAMES)))), F('solid', 'b', choices=[1, 1, 1, 0]), F('part.BlockActors', 'b', choices=[1, 1, 1, 1, 0]),
               F('shot.bBlockedByInstigator', 'b'), F('shot.Instigator', 'r:she'),
               *[f for n in NAMES for f in (*[F(f'{n}.{k}', 'b', choices=v) for k, v in FLAGS.items()], F(f'{n}.Physics', 'y', choices=[0, 1, 2, 7, 10, 10]))]],
              [('ret', 'b')], title='AActor::IsBlockedBy and the seven IgnoreBlockingBy', ret='i', this='chosen', setup=choose, rows=8000, edges=False,
              args=[lambda m: m.objects[NAMES[m.log['values']['two']]], ('solid', 'part')], classes={n: 0x1FFBE5C if n == 'car' else 0 for n in NAMES},
              code=[(0xB91E70, 0xB91E9E), (0xB91EA0, 0xB91EDD), (0xB91EE0, 0xB91F1F), (0xB8E730, 0xB8E747), (0xBA46E0, 0xBA4764), (0x122D290, 0x122D298), (0x122CD00, 0x122CD05), (0xB900B0, 0xB900CD),
                    (0xB5F760, 0xB5F763), (0xB5F7F0, 0xB5F7F3), (0xB96C90, 0xB96C96), (0xB99B20, 0xB99B23)])]

# A clip of a scene. The scene writes the place of the clip at each step (0x00e50e20), the node calls what lies between (0x00d04500).
NOTES = [f'note{n}' for n in range(5)]


def placed(m, this, args):
    at = struct.unpack('<8I', m.uc.mem_read(args[1], 32))
    m.log.setdefault('calls', []).append(at[5:8])


def noted(m, this, args):
    n = m.log['values'], NOTES.index(next(k for k in NOTES if m.objects[k] == this))
    m.log['event.trail'] = (m.log.get('event.trail', 0) * 7 + n[1] + 1) & 0xFFFFFFFF
    m.log['event.count'] = m.log.get('event.count', 0) + 1


def write_notes(m):
    at = m.spans_by_label['notes']
    for n, name in enumerate(NOTES):
        m.uc.mem_write(at + 16 * n, struct.pack('<II', m.log['values'][f'times+{4 * n}'], m.objects[name]))


def second_step(m):
    """The first step of the scene brought the clip to `from`. This one goes on to `to`, and only its events count."""
    flags = m.objects['node'] + 0xC8

    def play():
        for place, fire, loops in m.log.pop('calls', []):
            m.uc.mem_write(flags, struct.pack('<I', 2 * (loops & 1)))
            m.run(m.objects['node'], [place, fire], None, 0xD04500)
    play()
    m.log['event.trail'] = m.log['event.count'] = 0
    m.run(m.objects['self'], [m.log['values']['to'], m.objects['inst'], 0], None, 0xE50E20)
    play()


def own_state(m):
    m.allow(m.objects['self'] + 0x78, 8)
    for at in (0x60, 0xC8):  # the tag of the tick and the flags
        m.compare(m.objects['node'] + at, 4), m.allow(m.objects['node'] + at, 4)


def in_order(v, r):
    length = real(v['clip.SequenceLength'])
    times = sorted(r.choice([r.uniform(0, length), r.uniform(0, length), 0., length]) for _ in NOTES)
    v.update({f'times+{4 * n}': bits(t) for n, t in enumerate(times)})
    start = real(v['keys+0'])
    first = r.choice([0., 0., r.uniform(0, length / 2)])
    v['keys+12'], v['keys+16'] = bits(first), bits(r.choice([0., 0., r.uniform(0, length / 3)]))
    since = r.uniform(-.2, 2.5 * length)
    if r.random() < .3:  # a step that begins or ends at an event
        since = (r.choice(times) - first) / real(v['keys+20'])
    v['from'] = bits(start + since)
    v['to'] = bits(real(v['from']) + r.choice([1 / 60, 1 / 30, r.uniform(.001, .2), r.uniform(0, length)]))
    v['inst.LastUpdatePosition'] = bits(min(start, real(v['from'])) - 1)


CASES.append(Case('scene_clip', 0xE50E20, 0xE516D2, 'src/core/me_matinee.cpp:413', {'self': 'InterpTrackAnimControl', 'inst': 'InterpTrackInstAnimControl', 'group': 'InterpGroupInst', 'actor': 'SkeletalMeshActor', 'node': 'AnimNodeSequence', 'clip': 'AnimSequence',
                                                                                 **{n: 'AnimNotify' for n in NOTES}},
    [F('from', 'f', 0, 1), F('to', 'f', 0, 1), F('inst.LastUpdatePosition', 'f', 0, 1), F('keys+0', 'f', choices=[bits(a) for a in (0., 1.5, 20.25, 113.4)]), F('keys+4', 'i', choices=[5]), F('keys+8', 'i', choices=[0]), F('keys+12', 'f', 0, 1), F('keys+16', 'f', 0, 1),
     F('keys+20', 'f', choices=[bits(a) for a in (1., 1., .8, 1.25)]), F('keys+24', 'i', choices=[0, 0, 0, 1, 1, 2]), F('clip.SequenceLength', 'f', .5, 12, far=False), *[F(f'times+{4 * n}', 'f', 0, 1) for n in range(5)],
     F('node.NodeTotalWeight', 'f', choices=[bits(1.)]), F('node.NotifyWeightThreshold', 'f', choices=[0]), F('node.CurrentTime', 'f', choices=[0]), F('actor.bDeleteMe', 'b', choices=[0])],
    [('event.trail', 'i'), ('event.count', 'i')], title='UInterpTrackAnimControl::UpdateTrack and UAnimNodeSequence::SetPosition', args=['from', '&inst', 0], host_args=[], shape=in_order, edges=False, setup=write_notes, after=second_step,
    outer={'inst': 'group'}, refs={'group.GroupActor': 'actor', 'node.AnimSeq': 'clip'}, blocks={'keys': 28, 'notes': 80, 'times': 20}, lists={'self.AnimSeqs': ('keys', 1), 'clip.Notifies': ('notes', 5)}, readable=['notes'],
    code=[(0xD04500, 0xD045C4), (0xD02990, 0xD02C03)], ignored={k: 'the state of the PC between two steps' for k in ('inst.LastUpdatePosition', 'node.CurrentTime', 'node.PreviousTime')},
    globals={0x1FF9190: 0x7600, 0x1FF9194: 0}, once=own_state, stubs={0x1311738: Stub('fmod', 0, fmod, '2'), 0xE505D0: Stub('the channel', 0, lambda *a: 0), 0xE3D060: Stub('the clip of the name', 2, lambda m, t, a: m.objects['clip']), 0x11090D0: Stub('find the event', 3, lambda m, t, a: 0x7600),
                                              'SkeletalMeshActor+0xf4': Stub('SetAnimPosition', 3, placed), 'AnimNotify+0x114': Stub('Notify', 1, noted)},
    note='one key at a time; a jump of the scene and a step back call nothing'))


# What goes with a thing that moves: the red help of the runner, and the smoke of a shot.
for name, pc, end, cls in (('help_of_a_crate', 0xEA0C10, 0xEA0C54, 'KActor'), ('help_of_a_person', 0xD255D0, 0xD25614, 'SkeletalMeshActor'),
                           ('help_of_a_lift', 0xE3C010, 0xE3C212, 'InterpActor')):
    CASES.append(Case(name, pc, end, 'src/core/me_runner_vision.cpp:runner_vision_follow', {'self': cls, 'help': 'TdLOIAddOnObject'},
                      [F('self.bLOIObject', 'b', choices=[1, 1, 0]), F('self.TdLOIAddOn', 'r:help', choices=[1, 1, 1, 0]), *([F('self.bMonitorMover', 'b', choices=[0])] if cls == 'InterpActor' else []), *[F(f'self.Location+{4 * k}', 'f', -30000, 30000) for k in range(3)]],
                      [(f'help.CachedLocation+{4 * k}', 'f') for k in range(3)], args=[0], host_args=[], code=[(0xB51800, 0xB51803)], title=f'A{cls}::TickSpecial',
                      ignored={'self.MaxZVelocity': 'only for someone who waits for the mover'} if cls == 'InterpActor' else {},
                      note='nobody waits for a mover: no map has a LiftCenter, and no script of the game calls WaitForMover' if cls == 'InterpActor' else ''))

SMOKES = 3


def take_out(m, this, args):
    """Takes rows out of a list."""
    data, num, _ = struct.unpack('<Iii', m.uc.mem_read(this, 12))
    at, count, size = args[:3]
    m.uc.mem_write(data + at * size, bytes(m.uc.mem_read(data + (at + count) * size, (num - at - count) * size)))
    m.uc.mem_write(this + 4, struct.pack('<i', num - count))


def full_list(m):
    m.uc.mem_write(m.objects['self'] + 0x1E8, struct.pack('<i', SMOKES))


def kept(m):
    data, num = struct.unpack('<Ii', m.uc.mem_read(m.objects['self'] + 0x1E4, 8))
    smokes, m.log['event.kept'] = [m.objects[f'smoke{k}'] for k in range(SMOKES)], 0
    for n in range(num):
        m.log['event.kept'] = 4 * m.log['event.kept'] + smokes.index(struct.unpack('<I', m.uc.mem_read(data + 32 * n, 4))[0]) + 1


CASES.append(Case('smoke_follows', 0xB542B0, 0xB544F0, 'src/core/particle_life.cpp:pool_follow_bases', {'self': 'EmitterPool', 'thing': 'InterpActor', 'man': 'TdBotPawn', **{f'smoke{n}': 'ParticleSystemComponent' for n in range(SMOKES)}},
    [f for n in range(SMOKES) for f in (F(f'self.RelativePSCs[{n}].PSC', f'r:smoke{n}', choices=[1, 1, 1, 1, 0]), F(f'self.RelativePSCs[{n}].Base', 'r:man' if n == 1 else 'r:thing', choices=[1, 1, 1, 1, 0]),
                                        *[F(f'self.RelativePSCs[{n}].RelativeLocation+{4 * k}', 'f', -300, 300) for k in range(3)], *[F(f'self.RelativePSCs[{n}].RelativeRotation+{4 * k}', 'i', -70000, 70000) for k in range(3)],
                                        *[F(f'smoke{n}.Translation+{4 * k}', 'f', -30000, 30000) for k in range(3)], *[F(f'smoke{n}.Rotation+{4 * k}', 'i', -70000, 70000) for k in range(3)])] +
    [f for n in ('thing', 'man') for f in (F(f'{n}.bDeleteMe', 'b', choices=[0, 0, 0, 1]), *[F(f'{n}.Location+{4 * k}', 'f', -30000, 30000) for k in range(3)], *[F(f'{n}.Rotation+{4 * k}', 'i', -70000, 70000) for k in range(3)])] +
    [F('self.IdealStaticMeshComponents', 'i', choices=[0]), F('self.IdealMaterialInstanceConstants', 'i', choices=[0])],
    [(f'smoke{n}.{k}+{4 * a}', t) for n in range(SMOKES) for k, t in (('Translation', 'f'), ('Rotation', 'i')) for a in range(3)] + [('event.kept', 'i')], args=[0], host_args=[], title='UEmitterPool::TickSpecial',
    arrays={'self.RelativePSCs': (SMOKES, 'Engine.EmitterPool.EmitterBaseInfo')}, setup=full_list, after=kept, stubs={0xC16A00: Stub('the component has moved', 0, lambda *a: 0), 0x10DE6C0: Stub('take rows out', 4, take_out)},
    note='the count of spare meshes and materials of the pool is not compared, ours keeps none'))

# The sweep of a box against a cylinder that stands: Faith and the policemen against each other.
def across_the_cylinder(v, r):
    at = lambda k: real(v[k])
    wide, tall = at('self.CollisionRadius') + at('box+0'), at('self.CollisionHeight') + at('box+8')
    a, turn = r.uniform(0, 2 * math.pi), r.choice([0, r.uniform(-1.6, 1.6)])
    far = [r.choice([0, .5, .999, 1, 1.001, r.uniform(0, 3)]) * wide for _ in range(2)]
    high = [r.choice([0, 1, -1, r.uniform(-2, 2), r.uniform(-1, 1)]) * tall for _ in range(2)]
    if r.random() < .5:
        high[1] = high[0]
    if r.random() < .1:
        far[1], turn = far[0], 0
    v['box+4'] = v['box+0'] if r.random() < .9 else v['box+4']
    for n, name in enumerate(('from', 'to')):
        way = (far[n] * math.cos(a + n * (math.pi + turn)), far[n] * math.sin(a + n * (math.pi + turn)), high[n])
        v.update({f'{name}+{4 * k}': bits(at(f'self.LocalToWorld+{48 + 4 * k}') + way[k]) for k in range(3)})


def only_a_hit(m):
    if struct.unpack('<f', m.uc.mem_read(m.spans_by_label['hit'] + 0x20, 4))[0] == 1. and not struct.unpack('<I', m.uc.mem_read(m.spans_by_label['hit'] + 0x30, 4))[0]:
        m.uc.mem_write(m.spans_by_label['hit'], bytes(0x40))


CASES.append(Case('cylinder_sweep', 0xD33630, 0xD33DEC, 'src/core/actor_collision.cpp:4413', {'self': 'CylinderComponent', 'her': 'TdPlayerPawn'},
    [F('self.CollisionRadius', 'f', choices=[bits(a) for a in (30., 34., 40., 48., 60.)]), F('self.CollisionHeight', 'f', choices=[bits(a) for a in (45., 78., 88., 90.)]), *[F(f'self.LocalToWorld+{48 + 4 * k}', 'f', -20000, 20000, far=False) for k in range(3)],
     F('box+0', 'f', choices=[bits(a) for a in (0., 30., 34., 40.)]), F('box+4', 'f', choices=[bits(a) for a in (0., 34.)]), F('box+8', 'f', choices=[bits(a) for a in (0., 45., 78., 90.)]),
     *[F(f'{n}+{4 * k}', 'f', 0, 1, far=False) for n in ('from', 'to') for k in range(3)]],
    [('ret', 'b'), *[(f'hit+{k}', 'f') for k in (8, 12, 16, 20, 24, 28, 32)]], title='UCylinderComponent::LineCheck', args=['&hit', '&to', '&from', '&box', 0], host_args=[], ret='i', shape=across_the_cylinder, edges=False, refs={'self.Owner': 'her'},
    blocks={'hit': 0x40, 'from': 12, 'to': 12, 'box': 12}, setup=lambda m: m.compare(m.spans_by_label['hit'], 0x40) or m.uc.mem_write(m.spans_by_label['hit'], bytes(0x40)), after=only_a_hit,
    code=[(0x409400, 0x409426), (0x409430, 0x409456), (0x4250E0, 0x42519E)], same_estimate=True))

# Where an actor stands in the world: its size, its turn, its place and its pivot.
CASES.append(Case('actor_place', 0xB5F1F0, 0xB5F57A, 'src/core/collision.cpp:actor_transform', {'self': 'StaticMeshActor'},
    [F('self.DrawScale', 'f', choices=[bits(a) for a in (1., 1., .5, 2.35)]), *[F(f'self.DrawScale3D+{4 * k}', 'f', choices=[bits(a) for a in (1., 1., 1., -1., .75, 3.2)]) for k in range(3)], *[F(f'self.Rotation+{4 * k}', 'i', -70000, 70000) for k in range(3)],
     *[F(f'self.Location+{4 * k}', 'f', -30000, 30000, far=False) for k in range(3)], *[F(f'self.PrePivot+{4 * k}', 'f', choices=[0, 0, bits(12.5), bits(-160.)]) for k in range(3)]],
    [(f'place+{4 * k}', 'f') for k in range(16)], title='AActor::LocalToWorld', args=['&place'], host_args=[], blocks={'place': 64}, tables={SINES: PC_SINES}, edges=False,
    near={f'place+{4 * k}': 4e-3 if k in (12, 13, 14) else 1e-6 for k in range(16)}, note='ours keeps the size apart from the turn: the products are rounded in another order'))

# The pull of the world, kept after the first question.
CASES.append(Case('world_gravity', 0xEF9070, 0xEF90BD, 'src/core/natives_engine.cpp:actor_gravity_z', {'level': 'WorldInfo', 'who': 'TdPlayerPawn'},
    [F('level.WorldGravityZ', 'f', choices=[0, 0, bits(-1100.), bits(-520.)]), F('level.GlobalGravityZ', 'f', choices=[0, 0, bits(-300.), bits(250.)]), F('level.DefaultGravityZ', 'f', -2000, 100), F('who.Physics', 'y', choices=[1])],
    [('ret', 'f'), ('level.WorldGravityZ', 'f')], this='level', title='AWorldInfo::GetGravityZ', ret='f', host_args=[]))

# A rider that is tied to his base, or let go: he leaves it and comes back, and nobody hears of it.
for name, pc, end, cls in (('hard_attach', 0xB8E9E0, 0xB8EB0A, 'InterpActor'), ('hard_attach_pawn', 0xB8EB10, 0xB8EC3B, 'TdBotPawn')):
    man = cls == 'TdBotPawn'
    CASES.append(Case(name, pc, end, 'src/core/natives_engine.cpp:n_SetHardAttach', {'self': cls, 'guard': 'InterpActor'},
        [F('tie', 'b'), F('self.bHardAttach', 'b'), F('self.Base', 'r:guard', choices=[1, 1, 1, 0]), *PLACE('self'), *PLACE('guard'), *([F(f'self.Floor+{4 * k}', 'f', -1, 1) for k in range(3)] if man else []), *[F(f'self.RelativeLocation+{4 * k}', 'f', -900, 900) for k in range(3)],
         *[F(f'{n}.{f}', t, choices=[v]) for n, f, t, v in (('self', 'bDeleteMe', 'b', 0), ('guard', 'bDeleteMe', 'b', 0), ('guard', 'Base', 'r:self', 0), ('self', 'Role', 'y', 3), ('self', 'bStatic', 'b', 0), ('self', 'bMovable', 'b', 1), ('guard', 'bStatic', 'b', 0), ('guard', 'bMovable', 'b', 1),
                                                            ('self', 'BaseSkelComponent', 'i', 0), ('self', 'BaseBoneName+0', 'i', 0), ('self', 'BaseBoneName+4', 'i', 0))], F('guard.bWorldGeometry', 'b', choices=[0, 0, 1])],
        [('self.bHardAttach', 'b'), ('self.Base', 'r:guard'), ('self.BaseSkelComponent', 'i'), ('self.BaseBoneName+0', 'i'), ('self.BaseBoneName+4', 'i'), *triple('self.RelativeLocation'), *triple('self.RelativeRotation', 'i'), *(triple('self.Floor') if man else []), *[(f'event.{e}', 'i') for e in ('Attach', 'Detach', 'BaseChange')]],
        title=f"A{'Pawn' if man else 'Actor'}::SetHardAttach with SetBase", args=['tie'], host_args=[], code=[(0xB94730, 0xB94780), (0xB94230, 0xB94729), (0xB91D10, 0xB91DAA), (0x4A0D70, 0x4A0F10), (0x4FCE80, 0x4FD007), (0x583920, 0x583B92), (0x4465B0, 0x446800), (0x116F0A0, 0x116F1BC), (0xB8E500, 0xB8E56D)],
        tables={SINES: PC_SINES}, globals={0x1FF8BD0: 0x1FF8BD0, 0x1FF8BD4: 0}, arrays={'guard.Attached': 2}, empty=['self.StateFrame'],
        stubs={0x5EE270: Stub('strike off the list', 1, struck), 0x40ADC0: Stub('add to the list', 3, listed), 0xB8F460: Stub('Detach', 1, told('Detach', 'guard')), 0xB8F4B0: Stub('Attach', 1, told('Attach', 'guard')),
               0x11090D0: Stub('find a script function', 3, find), 0xB8E5D0: Stub('run a script function', 3, tell('BaseChange'))}, note='without a skeleton below'))


# A noise: the last two of a person are kept, and one that is no news is not told.
def close_noise(v, r):
    """The old noises near the new one, in place, in time and in strength."""
    v['level.TimeSeconds'] = v['now']
    who, now, loud = 'maker' if 'maker.Location+0' in v else 'she', real(v['now']), real(v['loudness'])
    for n in (1, 2):
        if r.random() < .7:
            for k in range(3):
                v[f'she.noise{n}spot+{4 * k}'] = bits(real(v[f'{who}.Location+{4 * k}']) + r.uniform(-34, 34))
        v[f'she.noise{n}time'] = bits(now - r.choice([0, .05, .179, .18, .181, .199, .2, .201, .5, 3.]))
        v[f'she.noise{n}loudness'] = bits(loud * r.choice([.3, .89, .9, .91, 1., 1.2]))


for name, who in (('noise', 'maker'), ('noise_of_her', 'she')):
    CASES.append(Case(name, 0xF2EB70, 0xF2EE2A, 'src/core/natives_engine.cpp:record_pawn_noise', {'she': 'TdPlayerPawn', 'mind': 'TdPlayerController', 'level': 'WorldInfo', **({'maker': 'InterpActor'} if who == 'maker' else {})},
        [F('now', 'f', 1, 4000, far=False), F('loudness', 'f', 0, 2, far=False), F('level.TimeSeconds', 'f', choices=[0]), F('level.bPlayersOnly', 'b', choices=[0, 0, 0, 1]), F('level.NetMode', 'y', choices=[0]), F('she.SoundDampening', 'f', choices=[bits(1.), bits(.5)]), *[F(f'{who}.Location+{4 * k}', 'f', -20000, 20000, far=False) for k in range(3)],
         *([F('maker.Owner', 'r:she')] if who == 'maker' else []), *[F(f'she.noise{n}{f}', 'f', 0, 1) for n in (1, 2) for f in ('time', 'loudness', 'spot+0', 'spot+4', 'spot+8')]],
        [(f'she.noise{n}{f}', 'f') for n in (1, 2) for f in ('time', 'loudness', 'spot+0', 'spot+4', 'spot+8')], title='APawn::vf_370, the noise is kept, and vf_374', this='she', args=['&' + who, 'loudness', 0, 0], host_args=[], shape=close_noise, edges=False,
        refs={f'{who}.Instigator': 'she', 'she.Instigator': 'she', 'she.Controller': 'mind', 'she.WorldInfo': 'level'}, globals={0x1FFBCA4: 0x3000}, code=[(0xF2E1F0, 0xF2E225)], stubs={0xB82C60: Stub('the first controller', 0, lambda m, this, args: 0)},
        words=None, note='who hears it has its own case (0x00fa67e0)'))

# How long the helicopter gives itself for a way. It flies without physics, so the speed is the one on the ground.
CASES.append(Case('helicopter_time', 0x1024020, 0x10240D7, 'src/core/me_helicopter_route.cpp:me_helicopter_move_time', {'self': 'TdVehicle_Helicopter', 'bot': 'TdAI_HeliController'},
    [*[F(f'way+{4 * k}', 'f', -9000, 9000) for k in range(3)], F('self.DesiredSpeed', 'f', 0, 1, edges=[0], far=False), F('self.GroundSpeed', 'f', 100, 3000, far=False), F('self.TurnTime', 'f', 0, 5, far=False),
     F('self.Rotation', 'i', -16384, 16384), F('self.Rotation+4', 'i', -70000, 70000), F('self.Rotation+8', 'i', choices=[0]), F('self.Physics', 'y', choices=[0]), F('bot.MoveTimer', 'f', -1, 9, far=False),
     *[F(k, 'b', choices=[0]) for k in ('self.bIsCrouched', 'self.bIsWalking', 'bot.bPreparingMove')]],
    [('bot.MoveTimer', 'f')], refs={'self.Controller': 'bot'}, args=['way+0', 'way+4', 'way+8'], host_args=[], title='AVehicle::setMoveTimer', code=[(0xF2EE30, 0xF2EF4C), (0x1172060, 0x117208E), (0x4A0D70, 0x4A0F10)],
    tables={SINES: PC_SINES}))

# A contact with a static mesh. Its LineCheck finds the surface, then steps back before it: one unit at most in front of the
# simple shape, four in front of the triangles. Both searches for the surface are answered.
def simple_surface(m, this, args):
    m.uc.mem_write(args[0] + 0x20, struct.pack('<I', m.log['values']['raw']))
    return 0  # a contact


def triangles(ray):
    def make(m, this, args):
        m.uc.mem_write(this, struct.pack('<I', args[-2]))  # who gives the matrix
        m.uc.mem_write(this + 0x50, struct.pack('<3f', 0., 0., 1.))
        m.log['result'] = args[-1]
        return this
    return Stub('look among the triangles', 5 if ray else 6, make)


def triangle_found(m, this, args):
    m.uc.mem_write(m.log['result'] + 0x20, struct.pack('<I', m.log['values']['raw']))
    return 1


def no_turn(m, this, args):
    m.uc.mem_write(args[0], struct.pack('<16f', *[float(k % 5 == 0) for k in range(16)]))
    return args[0]


def a_way(v, r):
    v['mesh+196'], v['mesh+200'] = r.randint(0, 1), r.randint(0, 1)
    a, up, far = r.uniform(-math.pi, math.pi), r.choice((0, 0, r.uniform(-1.5, 1.5), math.pi / 2, -math.pi / 2)), r.choice((r.uniform(.05, 6), r.uniform(6, 90), r.uniform(90, 2500)))
    way = far * math.cos(up) * math.cos(a), far * math.cos(up) * math.sin(a), far * math.sin(up)
    if abs(up) == math.pi / 2:
        way = 0., 0., far * math.copysign(1, up)
    v.update({f'to+{4 * k}': bits(real(v[f'from+{4 * k}']) + way[k]) for k in range(3)})


CASES.append(Case('mesh_contact', 0xDBAEF0, 0xDBB678, 'src/core/me_trace.h:component_contact', {'self': 'StaticMeshComponent', 'owner': 'StaticMeshActor'},
    [F('raw', 'f', 0, 1, far=False), F('flags', 'i', choices=[0x1020DE, 0x2086, 0x2086 | 0x20000, 0x2086 | 0x100]), *[F(f'from+{4 * k}', 'f', -20000, 20000, far=False) for k in range(3)], *[F(f'to+{4 * k}', 'f', 0, 1, far=False) for k in range(3)],
     *[F(f'box+{4 * k}', 'f', choices=[bits(a)] ) for k, a in ((0, 30.), (4, 30.))], F('box+8', 'f', choices=[bits(a) for a in (88., 62.)]), F('self.LocalToWorldDeterminant', 'f', choices=[bits(1.), bits(-1.)]), F('mesh+196', 'i', choices=[0, 1]), F('mesh+200', 'i', choices=[0, 1])],
    [(f'hit+{k}', 'f') for k in (8, 12, 16, 32)], title='UStaticMeshComponent::LineCheck, the step back before a surface', args=['&hit', '&to', '&from', '&box', 'flags', 0], host_args=[], shape=a_way, edges=False,
    refs={'self.Owner': 'owner', 'self.StaticMesh': 'mesh', 'mesh+60': 'lods', 'lods+0': 'lod', 'mesh+140': 'body'}, words={'mesh+120': 1},
    blocks={'hit': 0x40, 'from': 12, 'to': 12, 'box': 12, 'mesh': 0x100, 'lods': 4, 'lod': 0x40, 'body': 0x90}, readable=['mesh', 'lods', 'lod', 'body'],
    code=[(0x446CD0, 0x446D05)], same_estimate=True, ignored={**{f'hit+{k}': 'its normal' for k in (20, 24, 28)}, **{f'hit+{k}': 'who it is' for k in (4, 44, 48)}},
    stubs={0xD31F80: Stub('its matrix and its size', 2, lambda *a: 0), 0xDD3A30: Stub('look among the simple shapes', 8, simple_surface), 0xDB0B00: triangles(True), 0xDBA010: triangles(False),
           0xDB1B30: Stub('found', 1, triangle_found), 0xDBAB60: Stub('found', 1, triangle_found), 0xDAF6A0: Stub('the matrix', 1, no_turn)}))
# What a bullet, a look or a test of the ground may meet: every kind of actor, with the flags that the scripts and our own rays give.
# 0x20 the targets of a shot, 0x40 what blocks the source, neither the world; 2 the movers; 0x8000 the volumes of physics; 0x80000 the eyes of a policeman.
RAY_FLAGS = [0x20BF, 0x20BF, 0x220BF, 0x228BF, 0x20BD, 0x228BD, 0xA0BF, 0x20FF, 0x20DF, 0x220DF, 0x1220DF, 0x2086, 0x2886, 0x22086, 0x82086, 0xA2086, 0x82084]
BLOCKED_BY = [(0xB91DB0, 0xB91E6B), *CASES[0].code]
for kind, cls, at, end in (('plain', 'SkeletalMeshActor', 0xB92180, 0xB921FA), ('trigger', 'TdTrigger', 0xB92180, 0xB921FA), ('still', 'StaticMeshActor', 0xB92180, 0xB921FA), ('moving', 'DynamicSMActor', 0xB92180, 0xB921FA),
                           ('mover', 'InterpActor', 0xB92200, 0xB9225F), ('kactor', 'KActor', 0xEA0CB0, 0xEA0D0F), ('kasset', 'KAsset', 0xBD5030, 0xBD508F), ('volume', 'TriggerVolume', 0xB92260, 0xB922D2),
                           ('physics', 'PhysicsVolume', 0xB92340, 0xB92379)):
    CASES.append(Case(f'ray_meets_{kind}', at, end, 'src/core/actor_collision.cpp:ActorLineTrace::accepts', {'self': cls, 'pawn': 'TdPlayerPawn', 'mesh': 'StaticMeshComponent'},
                      [F('flags', 'i', choices=RAY_FLAGS), F('mesh.bIsTransparentToPlayerAndAI', 'b', choices=[0, 0, 1]), F('mesh.BlockActors', 'b', choices=[1, 1, 0]), F('self.bWorldGeometry', 'b', choices=[1, 1, 0] if kind == 'still' else [0, 0, 0, 1]),
                       F('self.bIgnoreForAITraces', 'b', choices=[0, 0, 1]), *[F(f'self.{k}', 'b', choices=[1, 1, 0]) for k in ('bProjTarget', 'bBlockActors', 'bCollideActors', 'bCollideWorld')], F('self.Physics', 'y', choices=[0, 7, 10]),
                       F('pawn.bCollideWorld', 'b', choices=[1]), F('pawn.bBlockActors', 'b', choices=[1, 1, 0]), F('pawn.Physics', 'y', choices=[1]), *[F(f'{a}.{k}', 'b', choices=[0]) for a in ('self', 'pawn') for k in ('bIgnoreEncroachers', 'bIgnoreRigidBodyPawns')], *[F(f'pawn.{k}', 'b', choices=[c]) for k, c in (('bWorldGeometry', 0), ('bCollideActors', 1))]],
                      [('ret', 'b')], title=f'ShouldTrace of {cls}', args=['&mesh', '&pawn', 'flags'], host_args=[], ret='b', host='ray_meets', classes={'self': 0, 'pawn': 0}, code=BLOCKED_BY if at != 0xB92340 else [*BLOCKED_BY, (0xB92260, 0xB922D2)]))
