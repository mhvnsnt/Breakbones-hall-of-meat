"""What the controller of the player does around a scene and a load, and the volume that stops a trace of the policemen."""
import math
import struct
from bench import Case, F, bits
from pcfn import Stub

CASES = []
STANDALONE = Stub('a game without a network', 0, lambda m, this, args: 1)
FIND = Stub('find the event', 3, lambda m, this, args: args[0])


def case(*a, **k):
    CASES.append(Case(*a, **k))


# The search of all actions of a scene goes through the list of every object.
def first(m, this, args):
    m.uc.mem_write(this, struct.pack('<Ii', 0, 0))
    return this


def following(m, this, args):
    n, = struct.unpack('<i', m.uc.mem_read(this + 4, 4))
    m.uc.mem_write(this + 4, struct.pack('<i', n + 1))
    return 0


def allowed(m, this, args):
    m.uc.mem_write(args[1], struct.pack('<I', m.log['values']['say.allowed']))
    return 0


def sought(m, this, args):
    n = [m.objects['scene0'], m.objects['scene1']].index(this)
    m.log[f'event.to{n}'], m.log[f'event.jump{n}'] = args[0], args[1]
    return 0


def faded(m, this, args):
    if args[1] or args[2]:
        raise ValueError('a group of sounds')
    m.log['event.fade'] = args[0]
    return 0


HEARD = 0x2056160  # any global memory: who hears of a skip, with its own table
SCENES = {'self': 'TdPlayerController', 'scene0': 'SeqAct_Interp', 'scene1': 'SeqAct_Interp', 'data0': 'InterpData', 'data1': 'InterpData'}


def near_the_end(v, r):
    for n in (0, 1):
        if r.random() < .4:  # just before the last hundredth, or in it
            end, = struct.unpack('<f', struct.pack('<I', v[f'data{n}.InterpLength']))
            v[f'scene{n}.Position'], = struct.unpack('<I', struct.pack('<f', end - r.choice([0, .005, .01, .0101, .011])))


for name, pc, end, title, outputs in (
        ('cutscene_check', 0x11C3850, 0x11C390C, 'CheckCutsceneSkippable', [('ret', 'i')]),
        ('cutscene_skip', 0x11C3910, 0x11C3A8D, 'SkipCutscene', [('ret', 'i'), ('event.fade', 'f'), *[(f'event.{k}{n}', t) for n in (0, 1) for k, t in (('to', 'f'), ('jump', 'i'))]])):
    case(name, pc, end, 'src/core/matinee.cpp:Matinee::skippable_cutscenes', SCENES,
         [F('self.bCinematicMode', 'b', choices=[1, 1, 1, 0]), F('say.allowed', 'i', choices=[1, 1, 1, 0]),
          *[f for n in (0, 1) for f in (F(f'scene{n}.bIsPlaying', 'b'), F(f'scene{n}.bIsSkippable', 'b'), F(f'scene{n}.bClientSideOnly', 'b'),
                                       F(f'scene{n}.Position', 'f', 0, 30, far=False), F(f'data{n}.InterpLength', 'f', .5, 30, far=False))]],
         outputs, title='ATdPlayerController::' + title, args=[], host_args=[], ret='i', shape=near_the_end,
         refs={'scene0.InterpData': 'data0', 'scene1.InterpData': 'data1', 'all+0': 'scene0', 'all+4': 'scene1'}, blocks={'all': 8}, readable=['all'],
         pointers={0x204A344: 'all'}, globals={0x204A348: 2, 0x1FFBCA4: 0x3000, 0x2018710: HEARD, 0x2055550: 1, 0x2055554: 0},
         tables={HEARD: struct.pack('<4I', HEARD, 0, 0, 0x404330)},
         stubs={0x11090D0: FIND, 'TdPlayerController+0xf4': Stub('IsCutsceneSkippable', 3, allowed), 0xB3B560: Stub('the first action', 0, first), 0xB3AB20: Stub('the next one', 0, following),
                0xB81700: STANDALONE, 0xE4F960: Stub('USeqAct_Interp::SetPosition', 2, sought), 0x404330: Stub('tells who listens', 2, lambda m, this, args: 0),
                0xB82C40: Stub('the sounds', 0, lambda m, this, args: 1), 0xB37950: Stub('the sounds', 0, lambda m, this, args: 0), 0x11C3470: Stub('StopSounds', 3, faded)},
         note='the two loops are written again in the host program; the rule of the place is that of the game')

LEVEL = ['bIsVisible', 'bHasLoadRequestPending', 'bHasUnloadRequestPending', 'bShouldBeLoaded']
case('level_loading', 0x11C32E0, 0x11C3364, 'src/core/natives_engine.cpp:me_level_on_its_way', {'self': 'TdPlayerController', 'info': 'WorldInfo', 'level0': 'LevelStreaming', 'level1': 'LevelStreaming'},
     [F('say.queue', 'i', choices=[0, 0, 0, 1]), *[F(f'level{n}.{k}', 'b') for n in (0, 1) for k in LEVEL]], [('ret', 'i')], title='ATdPlayerController::IsLoadingLevel', args=[], host_args=[], ret='i',
     arrays={'info.StreamingLevels': 2}, refs={'info.StreamingLevels[0]': 'level0', 'info.StreamingLevels[1]': 'level1'}, globals={0x1FFBCA4: 0x3000, 0x1FFA2E8: 0}, scratch={0x1FFA2E8: 4},
     stubs={0xB822C0: Stub('UWorld::GetWorldInfo', 0, lambda m, this, args: m.objects['info']), 0xB2FC70: Stub('is something being read', 0, lambda m, this, args: m.log['values']['say.queue'])},
     note='in place of the queue of the PC ours asks its own loader')

for name, source in (('ai_blocking_bot', 'TdBotPawn'), ('ai_blocking_nobody', None)):
    case(name, 0x122CCB0, 0x122CCF9, 'src/core/actor_collision.cpp:td_volume_allows_trace', {'self': 'TdAIBlockingVolume', **({'source': source} if source else {})},
         [F('flags', 'i', choices=[0, 0x1020DE, 0x100000, 0x2286, 0xA2286]), F('say.inside', 'i', choices=[0, 1]), *([F(f'source.Location+{4 * k}', 'f', -4000, 4000, far=False) for k in range(3)] if source else [])],
         [('ret', 'b')], title='ATdAIBlockingVolume::ShouldTrace, ' + ('for a policeman' if source else 'for nobody'), ret='b', args=[0, '&source' if source else 0, 'flags'], host='volume_around', host_args=[],
         stubs={0xF03FE0: Stub('is the place in the volume', 3, lambda m, this, args: m.log['values']['say.inside'])}, note='the hull of the volume has its own case')


# The forearms: the roll bone against the bone above it puts a shape of the arms on. The bones are answered here. The ten
# numbers for the creases of the fingers go to a material, and no program of ours reads them.
ARM_BONES = {201: 'right', 202: 'left', 101: 'right_roll', 107: 'left_roll'}


def arm_matrix(m, name):
    from bench import real
    v = m.log['values']
    return [real(v[f'{ARM_BONES[name]}+{4 * k}']) for k in range(16)] if name in ARM_BONES else [float(k % 5 == 0) for k in range(16)]


def bone_axis(m, this, args):
    """GetBoneAxis(out, name, number, axis)."""
    row = {1: 0, 2: 1, 4: 2}[args[3] & 0xFF]
    a = arm_matrix(m, args[1])[4 * row:4 * row + 3]
    size = math.sqrt(sum(x * x for x in a))
    m.uc.mem_write(args[0], struct.pack('<3f', *(x / size for x in a)))
    return args[0]


def bone_matrix(m, this, args):
    m.uc.mem_write(args[0], struct.pack('<16f', *arm_matrix(m, args[1])))
    return args[0]


def matrix_inverse(m, this, args):
    import numpy as np
    a = np.array(struct.unpack('<16f', m.uc.mem_read(this, 64))).reshape(4, 4)
    m.uc.mem_write(args[0], struct.pack('<16f', *np.linalg.inv(a).ravel()))
    return args[0]


def arm_shape(v, r):
    from cases_anim import any_turn, product, rows_of
    for above, roll in (('right', 'right_roll'), ('left', 'left_roll')):
        world = rows_of(any_turn(r), [r.uniform(-3000, 3000) for _ in range(3)])
        half = r.choice([0., math.pi / 4, -math.pi / 4, r.uniform(-math.pi / 2, math.pi / 2)])  # around the bone, and a little lean
        lean = [r.gauss(0, .05) for _ in range(2)]
        q = [math.sin(half), *lean, math.cos(half)]
        size = math.sqrt(sum(a * a for a in q))
        turned = product(rows_of([a / size for a in q], [r.uniform(5, 15), 0, 0]), world)
        for name, a in ((above, world), (roll, turned)):
            v.update({f'{name}+{4 * k}': bits(x) for k, x in enumerate(a)})


NODES = {f'node{n}': 'MorphNodeWeight' for n in range(4)}
case('forearms', 0x12B48C0, 0x12B4F0A, 'src/core/morph.cpp', {'self': 'TdPlayerPawn', 'mesh': 'TdSkeletalMeshComponent', 'skin': 'MaterialInstanceConstant', **NODES},
     [F('constant', 'i', choices=[1, 1, 1, 0]), F('self.bHasMorphNodes', 'b', choices=[1, 1, 1, 0])] + [F(f'{n}+{4 * k}', 'f', choices=[0]) for n in ARM_BONES.values() for k in range(16)] +
     [F(f'names+{8 * n + k}', 'i', choices=[0 if k else 100 + n]) for n in range(12) for k in (0, 4)] + [F(f'creases+{4 * k}', 'i', choices=[0]) for k in range(20)] + [F(f'node{n}.NodeWeight', 'f', 0, 1, far=False) for n in range(4)],
     [(f'node{n}.NodeWeight', 'f') for n in range(4)], args=[0], host_args=[], refs={'self.Mesh': 'mesh', **{f'self.MorphNodeWeight1p[{n}]': f'node{n}' for n in range(4)}}, arrays={'self.MorphNodeWeight1p': 4},
     blocks={**{n: 64 for n in ARM_BONES.values()}, 'names': 96, 'creases': 80}, lists={'self.BoneNames1p': ('names', 12), 'self.HandNormalMapNames1p': ('creases', 10)}, shape=arm_shape,
     code=[(0xD0D430, 0xD0D43E)], globals={0x2056794: 201, 0x2056798: 0, 0x205679C: 202, 0x20567A0: 0},
     stubs={'TdSkeletalMeshComponent+0x210': Stub('the first material', 1, lambda m, this, args: m.objects['skin']), 0x51E2C0: Stub('is it a constant instance', 0, lambda m, this, args: m.objects['skin'] if m.log['values']['constant'] else 0),
            'MaterialInstanceConstant+0x16c': Stub('a number of the material', 3, lambda *a: 0), 0xD1AA60: Stub('an axis of a bone', 4, bone_axis), 0xD19D90: Stub('the bone of a name', 2, lambda m, this, args: args[0]),
            0xD19C70: Stub('the matrix of a bone', 2, bone_matrix), 0x44A940: Stub('inverse of a matrix', 1, matrix_inverse), 0x13118EA: Stub('asin', 0, lambda m, this, args: math.asin(max(-1., min(1., m.x87(0)))), '1')},
     near={f'node{n}.NodeWeight': 2e-3 for n in range(4)}, note='the PC goes through the inverse of a matrix; near a quarter turn the angle multiplies the last bits', title='ATdPlayerPawn::Update1pArms with UMorphNodeWeight::SetNodeWeight')
