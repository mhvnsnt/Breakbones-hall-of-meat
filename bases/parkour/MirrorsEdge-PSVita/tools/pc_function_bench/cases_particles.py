"""Particles that meet the world: the module of the collision, its births and the sound of a shell."""
import math
import struct
import numpy as np
from bench import Case, F, bits, our_sines, real
from cases_moves import as_a
from pcfn import Stub

# Where the PC keeps a particle, and what the module adds behind it.
OLD, SPOT, RELATIVE, BASE, SPEED, SPIN, SIZE, FLAGS, MESH, PAYLOAD = 0, 0x10, 0xC, 0x20, 0x30, 0x3C, 0x50, 0x5C, 0xA0, 0x80
DAMPING, SPIN_DAMPING, LEFT, DELAY = PAYLOAD, PAYLOAD + 0xC, PAYLOAD + 0x18, PAYLOAD + 0x1C
SPRITE, PIECE = 0x1CBE0A8, 0x1CBE130  # what kind of emitter it is


def three(at, lo, hi, **k):
    return [F(f'data+{at + 4 * n}', 'f', lo, hi, **k) for n in range(3)]


def vector(m, at):
    return struct.unpack('<3I', m.uc.mem_read(at, 12))


def looked(m, this, args):
    hit, source, end, start, flags, extent = args
    given = m.log['values']
    for name, at in (('end', end), ('start', start)):
        m.log.update({f'ray.{name}+{4 * k}': v for k, v in enumerate(vector(m, at))})
    m.log['ray.asked'] = 1
    if flags != 0x20FF or source != m.objects['owner'] or any(vector(m, extent)):
        raise RuntimeError('another ray')
    if not given['hit']:
        return 1
    actor = m.objects['owner']
    m.uc.mem_write(hit + 4, struct.pack('<8I', actor, *[0] * 3, *[given[f'normal+{4 * k}'] for k in range(3)], given['time']))
    m.uc.mem_write(hit + 0x30, struct.pack('<I', m.objects['comp'] if given['thing'] else 0))
    return 0


def heard(m, this, args):
    m.log['event.sound'] = 1
    return 0


def pushed(m, this, args):
    m.log.update({f'push+{4 * k}': v for k, v in enumerate(args[:3])})
    return 0


def turned_back(m, this, args):
    m.uc.mem_write(args[0], struct.pack('<16I', *[m.log['values'][f'back+{4 * k}'] for k in range(16)]))
    return args[0]


def frame(v, r):
    """The place of the component, its matrix and the way back; a wall that stands against the particle."""
    angle, tilt = r.uniform(-math.pi, math.pi), r.uniform(-1.5, 1.5)
    c, s, d, t = math.cos(angle), math.sin(angle), math.cos(tilt), math.sin(tilt)
    axes = [(c * d, s * d, t), (-s, c, 0.), (-c * t, -s * t, d)]
    size = [r.uniform(.3, 3) for _ in range(3)]
    origin = [r.uniform(-20000, 20000) for _ in range(3)]
    for i in range(3):
        for k in range(3):
            v[f'comp.LocalToWorld+{16 * i + 4 * k}'] = bits(axes[i][k] * size[i])
            v[f'back+{16 * k + 4 * i}'] = bits(axes[i][k] / size[i])
        v[f'comp.LocalToWorld+{16 * i + 12}'] = v[f'back+{16 * i + 12}'] = 0
        v[f'comp.LocalToWorld+{48 + 4 * i}'] = bits(origin[i])
        v[f'back+{48 + 4 * i}'] = bits(-sum(o * a for o, a in zip(origin, axes[i])) / size[i])
    v['comp.LocalToWorld+60'] = v['back+60'] = bits(1.)
    if r.random() < .9:
        for k in range(3):  # the last step of the particle
            v[f'data+{OLD + 4 * k}'] = bits(real(v[f'data+{SPOT + 4 * k}']) + r.choice([0., r.uniform(-12, 12)]))
    way = [r.gauss(0, 1) for _ in range(3)] if r.random() < .7 else r.choice([(0., 0., 1.), (0., 0., -1.), (1., 0., 0.), (0., 0., 0.)])
    long = math.sqrt(sum(x * x for x in way)) or 1.
    v.update({f'normal+{4 * k}': bits(x / long) for k, x in enumerate(way)})


HOW = ['CollisionCompletionOption', 'bApplyPhysics', 'bPawnsDoNotDecrementCount', 'bOnlyVerticalNormalsDecrementCount']
INPUTS = [F('dt', 'f', .004, .1, far=False), F('self.CollisionCompletionOption', 'y', choices=range(6)), *[F('self.' + n, 'b') for n in HOW[1:]], F('self.bDropDetail', 'b', choices=[0]),
          F('self.DirScalar', 'f', .5, 8, far=False), F('self.VerticalFudgeFactor', 'f', 0, .5, far=False), F('required+92', 'i', choices=[0, 1]),
          F('comp.Scale', 'f', .3, 3, far=False), *[F(f'comp.Scale3D+{4 * k}', 'f', .3, 3, far=False) for k in range(3)], F('comp.AbsoluteScale', 'b'),
          F('owner.DrawScale', 'f', .3, 3, far=False), *[F(f'owner.DrawScale3D+{4 * k}', 'f', .3, 3, far=False) for k in range(3)],
          *[F(f'comp.LocalToWorld+{4 * k}', 'f', -1, 1, far=False) for k in range(16)], *[F(f'back+{4 * k}', 'f', -1, 1, far=False) for k in range(16)],
          *three(OLD, -20000, 20000, far=False), F(f'data+{RELATIVE}', 'f', 0, 1), *three(SPOT, -20000, 20000, far=False), *three(BASE, -600, 600), *three(SPEED, -600, 600), F(f'data+{SPIN}', 'f', -20, 20),
          *three(SIZE, .1, 40, far=False), F(f'data+{FLAGS}', 'i', choices=[0, 0, 0, 0, 1, 2, 4, 8, 0x10, 0x10, 0x14]),
          *three(DAMPING, 0, 1), *three(SPIN_DAMPING, 0, 1), F(f'data+{LEFT}', 'i', choices=[0, 1, 2, 3, 3, 5]), F(f'data+{DELAY}', 'f', 0, 1), *three(MESH, -20, 20),
          F('hit', 'b'), *[F(f'normal+{4 * k}', 'f', -1, 1, far=False) for k in range(3)], F('time', 'f', 0, 1, far=False), F('pawn', 'b'), F('thing', 'b'), F('mass', 'f', .1, 10, far=False), F('emit+196', 'i', choices=[1])]
CHANGED = [*[(f'data+{at + 4 * k}', 'f') for at in (OLD, SPOT, BASE, SPEED, MESH) for k in range(3)], (f'data+{SPIN}', 'f'), (f'data+{FLAGS}', 'i'), (f'data+{LEFT}', 'i'), ('emit+196', 'i')]
RAY = [('ray.asked', 'i'), *[(f'ray.{n}+{4 * k}', 'f') for n in ('start', 'end') for k in range(3)], ('event.sound', 'i'), *[(f'push+{4 * k}', 'f') for k in range(3)]]


def meeting(name, kind, title):
    mesh = kind == PIECE
    return Case(name, 0xF6AFC0, 0xF6C2F0, 'src/core/particle_collision.cpp:51', {'self': 'ParticleModuleCollision', 'comp': 'ParticleSystemComponent', 'owner': 'Actor'}, [*INPUTS, F('emit+320', 'i', choices=[int(mesh)])], [*CHANGED, *RAY],
                title=title, args=['&emit', PAYLOAD, 'dt'], host='particle_meets', host_args=['dt'], shape=frame, same_estimate=True,
                blocks={'emit': 0x200, 'templ': 0x80, 'required': 0x80, 'data': 0x100, 'index': 4}, readable=['emit', 'templ', 'data', 'index'],
                refs={'emit+8': 'comp', 'emit+16': 'templ', 'emit+48': 'data', 'emit+52': 'index', 'templ+72': 'required', 'comp.Owner': 'owner'},
                words={'emit': kind, 'emit+192': 0x100, 'emit+324': MESH - 0x18, 'index': 0}, scratch={'index': 4},
                globals={0x2027FD8: 1, 0x1FFE9B0: 0x3000, 0x1F7036C: 0}, code=[(0x84CD70, 0x84CD9A), (0x545E00, 0x545E37), (0x1098290, 0x1098296), (0x1098570, 0x1098576)],
                stubs={'ParticleSystemComponent+0x258': Stub('the ray', 6, looked), 'ParticleModuleCollision+0x168': Stub('the sound', 1, heard), 0x408930: Stub('is it a pawn', 1, lambda m, this, args: m.log['values']['pawn']),
                       0x44A940: Stub('the way back', 1, turned_back), 0x1169EB0: Stub('the mass', 2, lambda m, this, args: real(m.log['values']['mass']), 'f'), 0xD459E0: Stub('AddImpulse', 9, pushed)},
                note='the ray, the inverse of the matrix, the mass and the class of what it hit come from the case. bDropDetail is off')


CASES = [meeting('particle_meets', SPRITE, 'UParticleModuleCollision::Update'), meeting('particle_piece_meets', PIECE, 'UParticleModuleCollision::Update, a piece of a mesh')]

# The sound of a shell or of a piece of glass: what it met and two parents, then the material that the module names.
CUES = ['LightShell', 'HeavyShell', 'ShotgunShell', 'SmallGlasShatter', 'MediumGlasShatter', 'LargeGlasShatter']
MATERIALS = ['met', 'above', 'top', 'named']


def played(m, this, args):
    cue, place = args[0], struct.unpack('<3I', m.uc.mem_read(args[4], 12))
    if this != m.objects['world'] or tuple(args[1:4]) != (1, 1, 0) or tuple(args[5:7]) != (0, 1):
        raise RuntimeError('another way to play it')
    m.log['cue'] = 1 + next(i for i in range(12) if m.objects[f'cue{i}'] == cue)
    m.log.update({f'place+{4 * k}': v for k, v in enumerate(place)})
    return 0


CASES.append(Case('particle_sound', 0x12CA640, 0x12CA74B, 'src/core/particle_collision.cpp:129',
    {'self': 'TdParticleModuleCollision', 'world': 'WorldInfo', 'actor': 'Actor', **{k: 'PhysicalMaterial' for k in MATERIALS}, **{f'kind{i}': 'TdPhysicalMaterialProperty' for i in range(3)}, 'other': 'PhysicalMaterialPropertyBase',
     'sounds': 'TdPhysicalMaterialImpactSounds', 'sounds2': 'TdPhysicalMaterialImpactSounds', **{f'cue{i}': 'SoundCue' for i in range(12)}},
    [F('self.bPlaySoundOnCollision', 'b', choices=[0, 1, 1, 1]), F('self.ParticleType', 'y', choices=[0, 1, 2, 3, 4, 5, 5, 6]), F('self.DefaultImpactMaterial', 'r:named', choices=[0, 1, 1]), F('acts', 'i', choices=[0, 1, 1, 1]), F('meets', 'i', choices=[0, 1, 1, 1]),
     F('met.Parent', 'r:above'), F('above.Parent', 'r:top'), F('top.Parent', 'r:named', choices=[0]), *[F(f'{k}.PhysicalMaterialProperty', f'r:{p}') for k, p in zip(MATERIALS, ('kind0', 'kind1', 'other', 'kind2'))],
     F('kind0.TdPhysicalMaterialImpactSounds', 'r:sounds'), F('kind1.TdPhysicalMaterialImpactSounds', 'r:sounds2'), F('kind2.TdPhysicalMaterialImpactSounds', 'r:sounds'),
     *[F(f'{s}.{c}', f'r:cue{6 * j + i}') for j, s in enumerate(('sounds', 'sounds2')) for i, c in enumerate(CUES)], *[F(f'hit+{8 + 4 * k}', 'f', -9000, 9000) for k in range(3)]],
    [('cue', 'i'), *[(f'place+{4 * k}', 'f') for k in range(3)]], title='UTdParticleModuleCollision, the sound', args=['&hit'], host='particle_sound', blocks={'hit': 0x40}, readable=['hit'],
    setup=lambda m: m.uc.mem_write(m.spans_by_label['hit'] + 4, struct.pack('<I', m.objects['actor'] if m.log['values']['acts'] else 0)) or m.uc.mem_write(m.spans_by_label['hit'] + 0x28, struct.pack('<2I', 0, m.objects['met'] if m.log['values']['meets'] else 0)),
    code=[(0x12CB6D0, 0x12CB710), (0x12CA750, 0x12CA791)], globals={0x1FFBCA4: 0x3000}, tables={0x12CA794: struct.pack('<6I', 0x12CA768, 0x12CA76E, 0x12CA774, 0x12CA77A, 0x12CA780, 0x12CA786)},
    stubs={0x11F9620: Stub('is it a material of the game', 0, as_a('kind0', 'kind1', 'kind2')), 0xB822C0: Stub('the WorldInfo', 0, lambda m, this, args: m.objects['world']), 0xEF81A0: Stub('PlaySound', 7, played)},
    note='a hit that gives a mesh and no physical material (0x140 of its material) is left to its own cases'))


# Where a particle is born in a cylinder, and its speed.
def as_given(name):
    """A distribution that gives the three numbers of the case."""
    def give(m, this, args):
        m.uc.mem_write(args[0], struct.pack('<3I', *[m.log['values'][f'{name}+{4 * k}'] for k in range(3)]))
        return args[0]
    return give


def number(m, this, args):
    fields = m.layout.fields('ParticleModuleLocationPrimitiveCylinder')
    return real(m.log['values'][next(k for k in ('VelocityScale', 'StartRadius', 'StartHeight') if m.objects['self'] + fields[k][0] == this)])


def directed(m, this, args):
    m.uc.mem_write(args[1], struct.pack('<3I', *[m.log['values'][f'unit+{4 * k}'] for k in range(3)]))
    return 0


def in_place(v, r):
    unit = [r.choice([0., 1., -1., r.uniform(-1, 1)]) for _ in range(3)]
    v.update({f'unit+{4 * k}': bits(x) for k, x in enumerate(unit)})
    space = dict(v)
    frame(space, r)
    v.update({k: space[k] for k in space if k.startswith('comp.LocalToWorld')})


CASES.append(Case('particle_cylinder', 0xD72370, 0xD72C41, 'src/core/particle_cylinder.h:18', {'self': 'ParticleModuleLocationPrimitiveCylinder', 'comp': 'ParticleSystemComponent'},
    [F('self.HeightAxis', 'y', 0, 2), *[F(f'self.{k}', 'b') for k in ('SurfaceOnly', 'Velocity', 'RadialVelocity')], F('VelocityScale', 'f', -5, 5), F('StartRadius', 'f', 0, 200), F('StartHeight', 'f', 0, 200),
     *[F(f'centre+{4 * k}', 'f', -100, 100) for k in range(3)], *[F(f'unit+{4 * k}', 'f', -1, 1, far=False) for k in range(3)], F('required+92', 'i', choices=[0, 1]),
     *[F(f'comp.LocalToWorld+{4 * k}', 'f', -1, 1, far=False) for k in range(16)], *three(SPOT, -20000, 20000), *three(BASE, -600, 600), *three(SPEED, -600, 600)],
    [(f'data+{at + 4 * k}', 'f') for at in (SPOT, BASE, SPEED) for k in range(3)], title='UParticleModuleLocationPrimitiveCylinder::Spawn', args=['&emit', PAYLOAD, 0], host='particle_cylinder', shape=in_place, same_estimate=True,
    blocks={'emit': 0x200, 'templ': 0x80, 'required': 0x80, 'data': 0x100, 'index': 4}, readable=['emit', 'templ', 'data', 'index'],
    refs={'emit+8': 'comp', 'emit+16': 'templ', 'emit+48': 'data', 'emit+52': 'index', 'templ+72': 'required'}, words={'emit+192': 0x100, 'emit+196': 0, 'emit+212': 0, 'index': 0},
    globals={0x2027FD8: 1}, code=[(0x4250E0, 0x42519E), (0x52D720, 0x52D7D2)],
    stubs={0x116A380: Stub('StartLocation', 4, as_given('centre')), 0x1169EB0: Stub('a number', 2, number, 'f'), 'ParticleModuleLocationPrimitiveCylinder+0x168': Stub('DetermineUnitDirection', 2, directed)},
    note='the direction and the numbers of the distributions come from the case'))


# The direction in which a particle is born in a sphere or a cylinder, and the random numbers that it takes.
CHANCE = 0x2027FB0
CASES.append(Case('particle_direction', 0xD6B830, 0xD6B9BD, 'src/core/particle_cylinder.h:primitive_direction', {'self': 'ParticleModuleLocationPrimitiveSphere'},
    [F('state', 'i', 0, 2000000000, far=False), *[F(f'self.{sign}_{k}', 'b') for k in 'XYZ' for sign in ('Positive', 'Negative')]],
    [*[(f'way+{4 * k}', 'f') for k in range(3)], ('state', 'i')], title='UParticleModuleLocationPrimitiveBase::DetermineUnitDirection', args=[0, '&way'], host_args=[], blocks={'way': 12},
    globals={CHANCE: 0}, scratch={CHANCE: 4}, setup=lambda m: m.uc.mem_write(CHANCE, struct.pack('<I', m.log['values']['state'])), after=lambda m: m.log.update(state=struct.unpack('<I', m.uc.mem_read(CHANCE, 4))[0])))


# What a module makes of the speed, the size and the turn of a particle. The number of the distribution comes from the case.
SPRITE_RATE, PIECE_SPIN, PIECE_RATE, PIECE_BASE = 0x4C, 0x88, 0x94, 0xA0


def by_life(m, value):
    """The curve must be asked at the age of the particle, 0 to 1."""
    if value != real(m.log['values'][f'data+{RELATIVE}']):
        raise RuntimeError('the curve is asked at another time')


def curve(m, this, args):
    by_life(m, real(args[1]))
    return as_given('by')(m, this, args)


def factor(m, this, args):
    by_life(m, real(args[0]))
    return real(m.log['values']['by+0'])


def quarter_turns(v, r):
    """A matrix whose products are exact: our side keeps the axes and the size apart."""
    rows, size = [0, 1, 2], [r.choice([.5, 1., 2.]) for _ in range(3)]
    r.shuffle(rows)
    for i in range(3):
        for k in range(3):
            v[f'comp.LocalToWorld+{16 * i + 4 * k}'] = bits(r.choice([-1., 1.]) * size[i] if rows[i] == k else 0.)
        v[f'comp.LocalToWorld+{16 * i + 12}'] = 0
        v[f'comp.LocalToWorld+{48 + 4 * i}'] = bits(r.uniform(-20000, 20000))
    v['comp.LocalToWorld+60'] = bits(1.)


def module_case(name, cls, first, end, inputs, outputs, title, kind=SPRITE, **more):
    more = {'args': ['&emit', PAYLOAD, 'dt'], 'host': 'particle_module', 'host_args': ['dt'], 'shape': quarter_turns, **more}
    more['stubs'] = {0x116A380: Stub('the curve', 4, curve), 0x1169EB0: Stub('the curve', 2, factor, 'f'), **more.get('stubs', {})}
    return Case(name, first, end, 'src/core/particle_visual.cpp:apply_module', {'self': cls, 'comp': 'ParticleSystemComponent'},
                [F('dt', 'f', .004, .1, far=False), *[F(f'by+{4 * k}', 'f', -4, 4) for k in range(3)], F('required+92', 'i', choices=[0, 1]), F(f'data+{RELATIVE}', 'f', 0, 1, far=False),
                 *[F(f'comp.LocalToWorld+{4 * k}', 'f', -1, 1, far=False) for k in range(16)], F('mesh', 'i', choices=[int(kind == PIECE)]), F('birth', 'i', choices=[int(more.pop('birth', 0))]), *inputs],
                outputs, title=title, same_estimate=True,
                blocks={'emit': 0x200, 'templ': 0x80, 'required': 0x80, 'data': 0x100, 'index': 4}, readable=['emit', 'templ', 'data', 'index'],
                refs={'emit+8': 'comp', 'emit+16': 'templ', 'emit+48': 'data', 'emit+52': 'index', 'templ+72': 'required'},
                words={'emit': kind, 'emit+192': 0x100, 'emit+196': int(not more.pop('at_birth', 0)), 'emit+324': PIECE_SPIN, f'data+{FLAGS}': 0, 'index': 0},
                globals={0x2027FD8: 1, 0x1F7036C: 0}, code=[(0x1098290, 0x1098296), (0x1098570, 0x1098576)], **more)


def values(at):
    return [(f'data+{at + 4 * k}', 'f') for k in range(3)]


MULTIPLY = [F(f'self.Multiply{k}', 'b') for k in 'XYZ']
SPEEDS, SIZES = three(SPEED, -600, 600), three(SIZE, .1, 40, far=False)
RATES = three(PIECE_RATE, -900, 900)
CASES += [
    module_case('particle_speed_life', 'ParticleModuleVelocityOverLifetime', 0xD6F540, 0xD6F7C5, [F('self.Absolute', 'b', choices=[0, 0, 1]), *SPEEDS], values(SPEED), 'UParticleModuleVelocityOverLifetime::Update'),
    module_case('particle_speed_birth', 'ParticleModuleVelocityOverLifetime', 0xD6F4D0, 0xD6F540, [F('self.Absolute', 'b'), *SPEEDS, *three(BASE, -600, 600)], [*values(SPEED), *values(BASE)], 'UParticleModuleVelocityOverLifetime::Spawn', birth=1, at_birth=1),
    module_case('particle_size_speed', 'ParticleModuleSizeMultiplyVelocity', 0xD6BF70, 0xD6C073, [*MULTIPLY, *SPEEDS, *SIZES], values(SIZE), 'UParticleModuleSizeMultiplyVelocity::Update'),
    module_case('particle_size_speed_birth', 'ParticleModuleSizeMultiplyVelocity', 0xD6BEA0, 0xD6BF61, [*MULTIPLY, *SPEEDS, *SIZES], values(SIZE), 'UParticleModuleSizeMultiplyVelocity::Spawn', birth=1, at_birth=1),
    module_case('particle_spin_life', 'ParticleModuleRotationRateMultiplyLife', 0xD6C590, 0xD6C601, [F(f'data+{SPRITE_RATE}', 'f', -20, 20)], [(f'data+{SPRITE_RATE}', 'f')], 'UParticleModuleRotationRateMultiplyLife::Update'),
    module_case('particle_spin_birth', 'ParticleModuleRotationRateMultiplyLife', 0xD6C550, 0xD6C589, [F(f'data+{SPRITE_RATE}', 'f', -20, 20)], [(f'data+{SPRITE_RATE}', 'f')], 'UParticleModuleRotationRateMultiplyLife::Spawn', birth=1, at_birth=1),
    *[module_case(f'particle_piece_spin{n}', 'ParticleModuleMeshRotationRateMultiplyLife', a, b, RATES, values(PIECE_RATE), f'UParticleModuleMeshRotationRateMultiplyLife::{t}', kind=k, birth=t == 'Spawn', at_birth=t == 'Spawn',
                  note='on a sprite it does nothing' if k == SPRITE else '')
      for n, a, b, t, k in (('_life', 0xD76590, 0xD7667A, 'Update', PIECE), ('_birth', 0xD764D0, 0xD76585, 'Spawn', PIECE), ('_sprite', 0xD76590, 0xD7667A, 'Update', SPRITE))],
]


def corner(m, this, args):
    fields = m.layout.fields('ParticleModuleKillBox')
    name = 'low' if this == m.objects['self'] + fields['LowerLeftCorner'][0] else 'high'
    if args[1] != m.log['values']['emit+212']:
        raise RuntimeError('the corner is asked at another time')
    return as_given(name)(m, this, args)


def killed(m, this, args):
    m.log['killed'] = 1
    return 0


def near_a_side(v, r):
    quarter_turns(v, r)
    v['comp.LocalToWorld+48'], v['comp.LocalToWorld+52'], v['comp.LocalToWorld+56'] = [bits(float(r.randint(-40, 40) * 16)) for _ in range(3)]
    for k in range(3):
        low = r.randint(-20, 20) * 16.
        v[f'low+{4 * k}'], v[f'high+{4 * k}'] = bits(low), bits(low + r.choice([-64., 0., 64., 256., 512., 512.]))
    # Inside, on a side or out, of the box where the PC looks for it.
    world, free = not v['required+92'] & 1, v['self.bAbsolute'] & 1
    for k in range(3):
        low, high = (real(v[f'{n}+{4 * k}']) + (0. if free else real(v[f'comp.LocalToWorld+{48 + 4 * k}'])) for n in ('low', 'high'))
        at = r.choice([low, high, low + 8, high - 8, (low + high) / 2, (low + high) / 2, low - 8])
        if world:
            v[f'data+{SPOT + 4 * k}'] = bits(at)
            continue
        row = next(i for i in range(3) if real(v[f'comp.LocalToWorld+{16 * i + 4 * k}']))
        v[f'data+{SPOT + 4 * row}'] = bits(at / real(v[f'comp.LocalToWorld+{16 * row + 4 * k}']))


CASES.append(module_case('particle_kill_box', 'ParticleModuleKillBox', 0xD6FB60, 0xD6FE5B,
    [F('self.bAbsolute', 'b'), F('self.bKillInside', 'b'), F('emit+212', 'f', 0, 10, far=False), *[F(f'{n}+{4 * k}', 'f', -400, 400, far=False) for n in ('low', 'high') for k in range(3)], *three(SPOT, -9000, 9000, far=False)],
    [('killed', 'i')], 'UParticleModuleKillBox::Update', shape=near_a_side, host='particle_kill_box',
    stubs={0x116A380: Stub('a corner', 4, corner), 0x10923A0: Stub('KillParticle', 1, killed)}))


# The tick of an emitter of pieces around the common tick: when the rate starts again and when it turns the piece.
def common_tick(m, this, args):
    at = struct.unpack('<I', m.uc.mem_read(this + 48, 4))[0]
    for k in range(3):
        rate, by = real(struct.unpack('<I', m.uc.mem_read(at + PIECE_RATE + 4 * k, 4))[0]), real(m.log['values'][f'by+{4 * k}'])
        m.uc.mem_write(at + PIECE_RATE + 4 * k, struct.pack('<I', bits(float(np.float32(rate) * np.float32(by)))))
    return 0


CASES.append(Case('particle_piece_tick', 0x1096B30, 0x1096D11, 'src/core/particle_visual.cpp:simulate', {'comp': 'ParticleSystemComponent'},
    [F('dt', 'f', .004, .1, far=False), *[F(f'by+{4 * k}', 'f', -4, 4, far=False) for k in range(3)], *three(PIECE_SPIN, -900, 900, far=False), *RATES, *three(PIECE_BASE, -900, 900, far=False)],
    [*values(PIECE_SPIN), *values(PIECE_RATE)], title='FParticleMeshEmitterInstance::Tick', this='emit', args=['dt', 0], host='particle_piece_tick', host_args=['dt'], same_estimate=True,
    blocks={'emit': 0x200, 'templ': 0x80, 'required': 0x80, 'data': 0x100, 'index': 4}, readable=['emit', 'templ', 'data', 'index', 'required'],
    refs={'emit+8': 'comp', 'emit+16': 'templ', 'emit+48': 'data', 'emit+52': 'index', 'templ+72': 'required'},
    words={'emit': PIECE, 'emit+192': 0x100, 'emit+196': 1, 'emit+320': 1, 'emit+324': PIECE_SPIN, f'data+{FLAGS}': 0, 'required+88': 0, 'index': 0}, globals={0x2027FD8: 1},
    stubs={0x10949F0: Stub('the common tick', 2, common_tick)}, note='the common tick is a multiplier of the rate'))


# A sprite on an axis, and a piece that points along its speed.

CASES.append(Case('particle_locked_axis', 0xD8A0B0, 0xD8A292, 'src/core/particle_turn.h:locked_axes', {}, [F('dyn+56', 'i', choices=[0, 1]), F('dyn+64', 'i', choices=[1, 2, 3, 4, 5, 6]), *[F(f'proxy+{32 + 4 * k}', 'f', -2, 2) for k in range(16)]],
    [(f'{n}+{4 * k}', 'f') for n in ('left', 'down') for k in range(3)], title='FParticleSystemSceneProxy::GetAxisLockValues', this='proxy', args=['&dyn', '&left', '&down'], host_args=[],
    blocks={'dyn': 0x50, 'proxy': 0x60, 'left': 12, 'down': 12}, tables={0x1F734E0: struct.pack('<16f', *(float(k % 5 == 0) for k in range(16))),
                                                          0xD8A294: struct.pack('<6I', 0xD8A0DC, 0xD8A0FB, 0xD8A16A, 0xD8A1B1, 0xD8A1CD, 0xD8A21F)}))
ALONG = [(0x4250E0, 0x42519E), (0x116F460, 0x116F6FD), (0x116E730, 0x116E96F), (0x116F3E0, 0x116F454), (0x4814E0, 0x481621), (0x116F0A0, 0x116F1BC), (0x4A0D70, 0x4A0F10)]


def flights(v, r):
    """Any way, an axis, almost straight on or back, or no speed."""
    k = r.randint(0, 5)
    x, y, z = [real(v[f'data+{SPEED + 4 * n}']) for n in range(3)]
    if k == 1:
        x, y, z = r.choice([(300., 0., 0.), (-300., 0., 0.), (0., 300., 0.), (0., -300., 0.), (0., 0., 300.), (0., 0., -300.), (0., 0., 0.)])
    elif k == 2:
        x, y, z = r.choice([-400., 400.]), y * 1e-4, z * 1e-4
    elif k == 3:
        x, y, z = x * 1e-7, y * 1e-7, z * 1e-7
    for n, a in enumerate((x, y, z)):
        v[f'data+{SPEED + 4 * n}'] = bits(a)


def along_case(name, first, end, title, stubs, outputs, **more):
    return Case(name, first, end, 'src/core/particle_turn.h:turn_along', {'comp': 'ParticleSystemComponent'},
                [F('dt', 'f', .004, .1, far=False), *three(SPEED, -900, 900, far=False), *three(PIECE_SPIN, -360, 360, far=False)], outputs, title=title, this='emit', host_args=['dt'],
                blocks={'emit': 0x200, 'templ': 0x80, 'required': 0x80, 'data': 0x100, 'index': 4}, readable=['emit', 'templ', 'data', 'index', 'required'],
                refs={'emit+8': 'comp', 'emit+16': 'templ', 'emit+48': 'data', 'emit+52': 'index', 'templ+72': 'required'},
                words={'emit': PIECE, 'emit+192': 0x100, 'emit+196': 1, 'emit+320': 1, 'emit+324': PIECE_SPIN, f'data+{FLAGS}': 0, 'required+88': 2, 'index': 0, **{f'data+{at + 4 * k}': 0 for at in (PIECE_RATE, PIECE_BASE) for k in range(3)}},
                globals={0x2027FD8: 1, 0x1F73520: 0, 0x1F73524: 0, 0x1F73528: 0, 0x1F7352C: bits(1.)}, code=ALONG, tables={0x2028088: our_sines}, shape=flights, same_estimate=True,
                stubs={0x13118EA: Stub('asin', 0, lambda m, this, args: math.asin(m.x87(0)), '1'), **stubs}, **more)


CASES += [
    along_case('particle_piece_along', 0x1096B30, 0x1096D11, 'FParticleMeshEmitterInstance::Tick, along the speed', {0x10949F0: Stub('the common tick', 2, lambda *a: 0)}, [*values(PIECE_SPIN), *values(PIECE_RATE)], args=['dt', 0], host='particle_piece_along'),
    along_case('particle_piece_along_birth', 0x1093B10, 0x1093BFE, 'FParticleMeshEmitterInstance::PostSpawn', {0x1093280: Stub('the common birth', 3, lambda *a: 0)}, values(PIECE_SPIN), args=['&data', 0, 0], host='particle_piece_along_birth'),
]
