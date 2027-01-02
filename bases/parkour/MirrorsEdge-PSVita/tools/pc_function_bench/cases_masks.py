"""Which bones a mask takes, the rotations in a clip, and other functions of the animation that had only been read."""
import math
import struct
from bench import Case, F, bits, real
from pcfn import Stub
from cases_anim import SINES, floor, stack, vectors

CASES = []


def case(*a, **k):
    CASES.append(Case(*a, **k))


# A mask is made from the names of its first bones. The names are answered with bones, the skeleton is drawn at random.
BONES, FIRST = 14, 3
NEW_LIST, FREE = 0xCF59CD, 0xCF4F77  # places without code: the allocator


def a_skeleton(v, r):
    for b in range(1, BONES):
        v[f'bones+{72 * b + 56}'] = r.randrange(max(0, b - r.choice([1, 1, 2, 5])), b)
    for k in range(FIRST):
        v[f'first+{4 * k}'] = r.choice([r.randrange(BONES), r.randrange(BONES), 0xFFFFFFFF])


def mask_room(m, this, args):
    ours = this == m.objects['self'] + 0xE8
    label = 'weights' if ours else 'starts'
    at = m.spans_by_label[label]
    m.uc.mem_write(this, struct.pack('<Iii', at, args[0], args[0]))
    m.allow(at, 4 * args[0])
    return 0


def mask_name(m, this, args):
    n = m.log['names'] = m.log.get('names', -1) + 1
    return m.log['values'][f'first+{4 * n}']


def mask_zero(m, this, args):
    m.uc.mem_write(stack(m), bytes(stack(m, 2)))
    return 0


def mask_insert(m, this, args):
    data, count = struct.unpack('<Ii', m.uc.mem_read(this, 8))
    at = data + args[0]
    m.uc.mem_write(at + 1, bytes(m.uc.mem_read(at, count - args[0])))
    m.uc.mem_write(this + 4, struct.pack('<i', count + 1))
    return 0


def mask_start(m):
    s = m.objects['self']
    m.uc.mem_write(s + 0xF4, struct.pack('<Iii', 0, 0, 0))
    names = m.uc.mem_read(s + 0xDC, 4)
    m.allow(struct.unpack('<I', names)[0], 8 * FIRST)  # the names are not looked at, see mask_name
    for at, n in ((s + 0xE8, 24), (m.spans_by_label['weights'], 4 * BONES), (m.spans_by_label['edges'], 64), (m.spans_by_label['starts'], 4 * FIRST)):
        m.allow(at, n), m.compare(at, n)


def mask_edges(m):
    data, count = struct.unpack('<Ii', m.uc.mem_read(m.objects['self'] + 0xF4, 8))
    listed = bytes(m.uc.mem_read(data, count)) if count else b''
    assert len(set(listed)) == len(listed)
    m.log['edge'] = sum(1 << b for b in listed)


case('mask_branches', 0xCF56F0, 0xCF59C4, 'src/core/pose_plan.cpp:BoneMask::set_branches', {'self': 'AnimNodeBlendPerBone', 'mesh': 'TdSkeletalMeshComponent', 'skin': 'SkeletalMesh'},
     [F(f'bones+{72 * b + 56}', 'i', choices=[0]) for b in range(BONES)] + [F(f'first+{4 * k}', 'i', choices=[0]) for k in range(FIRST)] + [F('self.bOnlyJointsBelowParent', 'b')],
     [(f'weights+{4 * b}', 'f') for b in range(BONES)] + [('edge', 'i')], args=[], host_args=[], refs={'self.SkelComponent': 'mesh', 'mesh.SkeletalMesh': 'skin', 'allocator+0': 'table'}, arrays={'self.BranchStartBoneName': FIRST},
     blocks={'bones': 72 * BONES, 'first': 4 * FIRST, 'weights': 4 * BONES, 'starts': 4 * FIRST, 'edges': 64, 'allocator': 4, 'table': 16}, lists={'skin.RefSkeleton': ('bones', BONES)}, readable=['allocator', 'table'],
     words={'table+8': NEW_LIST, 'table+12': FREE}, shape=a_skeleton, edges=False, setup=mask_start, after=mask_edges, globals={0x1F78AA0: 0x1234, 0x2018708: 0}, code=[(0xCF4F00, 0xCF4F76)],
     stubs={0x40ADC0: Stub('make room', 3, mask_room), 0xD19D90: Stub('the bone of a name', 2, mask_name), 0x1311002: Stub('memset', 0, mask_zero), 0x10DC290: Stub('room for more', 1, lambda *a: 64),
            0x40AD30: Stub('insert', 4, mask_insert), NEW_LIST: Stub('new list', 3, lambda m, t, a: m.spans_by_label['edges']), FREE: Stub('free', 1, lambda *a: 0),
            0x404320: Stub('the allocator', 0, lambda m, t, a: m.set_global(0x2018708, m.spans_by_label['allocator']))},
     title='UAnimNodeBlendPerBone, the weights of a mask and its edge')


# The five ways a rotation is packed in a clip. The key is as it stands in the memory of the PC.
KEYS = {'fixed48': (0xD06E10, 0xD06EA9, 2), 'fixed32': (0xD06EB0, 0xD06F5A, 1), 'float96': (0xD06F60, 0xD06FD7, 3), 'interval': (0xD06FE0, 0xD070B0, 1), 'float32': (0xD070C0, 0xD071E2, 1)}


def a_key(way):
    def shape(v, r):
        """A turn of any size, written the way a clip has it: the vector part is never longer than 1."""
        q = [r.gauss(0, 1) * r.choice([1, 1, .01]) for _ in range(3)] + [abs(r.gauss(0, 1))]
        size = sum(a * a for a in q) ** .5 or 1.
        x, y, z = (a / size for a in q[:3])
        if way == 'fixed48':
            a, b, c = (int(k * 32767 + 32767.5) & 0xFFFF for k in (x, y, z))
            v['key+0'], v['key+4'] = a | b << 16, c
        elif way in ('fixed32', 'interval'):
            v['key+0'] = int(x * 1023 + 1023.5) << 21 | int(y * 1023 + 1023.5) << 10 | int(z * 511 + 511.5)
        elif way == 'float96':
            v['key+0'], v['key+4'], v['key+8'] = bits(x), bits(y), bits(z)
        else:
            v['key+0'] = r.getrandbits(32)
        for k in range(3):
            v[f'low+{4 * k}'], v[f'range+{4 * k}'] = bits(r.uniform(-.28, 0)), bits(r.uniform(0, .28))
    return shape


for _n, (_a, _z, _w) in KEYS.items():
    case('key_' + _n, _a, _z, 'src/core/anim.cpp:decode_quat', {}, [F(f'key+{4 * k}', 'i', choices=[0]) for k in range(3)] + [F(f'{b}+{4 * k}', 'f', choices=[0]) for b in ('low', 'range') for k in range(3)],
         [(f'out+{4 * k}', 'f') for k in range(4)], args=['&out'] + (['&low', '&range'] if _n == 'interval' else []), host_args=[], this='key', edges=False,
         blocks={'key': 12, 'out': 16, 'low': 12, 'range': 12}, shape=a_key(_n), near={f'out+{4 * k}': 1e-3 if _n == 'fixed32' else 1e-4 for k in range(4)}, title='FQuat' + _n + 'NoW::ToQuat',
         note='ours makes the turn a unit, the PC leaves the rounding of the key in it')


# A clip that carries the body: what its root moved and turned goes to the mesh, then to the pawn and his controller.
def carry_shape(v, r):
    yaw = v['pawn.Rotation+4'] = r.randrange(-29000, 29000, 4) & 0xFFFFFFFF  # ours keeps a yaw in 16 bits, the PC does not
    a = (yaw & 0xFFFF) * math.pi / 32768
    v['turn'] = r.choice([0, r.randrange(-3000, 3000), r.randrange(-40, 40)]) & 0xFFFFFFFF
    x, y, z = (real(v[f'pawn.Location+{n}']) for n in (0, 4, 8))
    for name, a in (('LocalToWorld', a), ('LocalToLegRotatedWorld', a + r.uniform(-1.5, 1.5))):
        rows = [math.cos(a), math.sin(a), 0, 0, -math.sin(a), math.cos(a), 0, 0, 0, 0, 1, 0, x, y, z, 1]
        v.update({f'mesh.{name}+{4 * n}': bits(q) for n, q in enumerate(rows)})
    if r.random() < .7:
        v.update({f'mesh.RootMotionAccelScale+{4 * n}': bits(1.) for n in range(3)})


def moved(m, this, args):
    """UWorld::MoveActor, where nothing is in the way."""
    at = m.objects['pawn'] + 0xE8
    place, delta = (struct.unpack('<3f', m.uc.mem_read(a, 12)) for a in (at, args[1]))
    m.uc.mem_write(at, struct.pack('<3f', *(a + b for a, b in zip(place, delta))) + bytes(m.uc.mem_read(args[2], 12)))
    return 1


def carried_atoms(m, this, args):
    """The pose of the tree: only the movement of its root counts here."""
    v = m.log['values']
    half = struct.unpack('<i', struct.pack('<I', v['turn']))[0] * math.pi / 65536
    m.uc.mem_write(args[2], struct.pack('<8f', 0, 0, math.sin(half), math.cos(half), *(real(v[f'motion+{n}']) for n in (0, 4, 8)), 1.))
    m.uc.mem_write(args[3], struct.pack('<I', v['moves']))


def leg_word(m):
    """The PC tests the whole word of bUseLegRotationHack1, which has no other flag: the noise around it goes, and comes back."""
    at = m.objects['mesh'] + m.layout.fields('SkeletalMeshComponent')['bUseLegRotationHack1'][0]
    word = m.log['word'] = struct.unpack('<I', m.uc.mem_read(at, 4))[0]
    m.uc.mem_write(at, struct.pack('<I', word & 1))


def leg_word_back(m):
    at = m.objects['mesh'] + m.layout.fields('SkeletalMeshComponent')['bUseLegRotationHack1'][0]
    m.uc.mem_write(at, struct.pack('<I', m.log['word'] & ~1 | struct.unpack('<I', m.uc.mem_read(at, 4))[0] & 1))


CARRIED = [(f'mesh.RootMotionDelta+{16 + n}', 'f') for n in (0, 4, 8)] + [(f'mesh.RootMotionVelocity+{n}', 'f') for n in (0, 4, 8)]
for _whose, _pawn, _mind, _of in (('', 'TdBotPawn', 'TdAIController', ''), ('_her', 'TdPlayerPawn', 'TdPlayerController', ', of Faith')):
    CASES.append(Case('clip_carries' + _whose, 0xD235C0, 0xD23FF0, 'src/core/animtree.cpp:process_root_motion', {'mesh': 'TdSkeletalMeshComponent', 'skin': 'SkeletalMesh', 'node': 'TdAnimNodeSequence', 'pawn': _pawn, 'mind': _mind},
         [F('dt', 'f', .004, .1, far=False), F('zero', 'i', choices=[0]), F('moves', 'i', choices=[1, 1, 1, 0]), F('turn', 'i', choices=[0])] + vectors('motion', -30, 30) + vectors('pawn.Location', -20000, 20000) +
         [F(f'mesh.RootMotionDelta+{16 + n}', 'f', -30, 30, far=False) for n in (0, 4, 8)] + vectors('mesh.RootMotionAccelScale', 0, 1.5) + [F(f'mesh.{k}+{4 * n}', 'f', choices=[0]) for k in ('LocalToWorld', 'LocalToLegRotatedWorld') for n in range(16)] +
         [F('mesh.RootMotionMode', 'y', choices=[2, 3, 3]), F('mesh.PreviousRMM', 'y', choices=[2, 3]), F('mesh.PendingRMM', 'y', choices=[2]), F('mesh.OldPendingRMM', 'y', choices=[2]), F('mesh.RootMotionRotationMode', 'y', choices=[0, 1, 1]),
          F('mesh.bUseLegRotationHack1', 'b'), F('pawn.bDeleteMe', 'b', choices=[0]), F('mesh.bUpdateSkelWhenNotRendered', 'b', choices=[1]), F('mesh.bRequiredBonesUpToDate', 'i', choices=[1]), F('mesh.bIgnoreControllers', 'i', choices=[0]), F('mesh.CachedAtomsTag', 'i', choices=[0]), F('skin.FaceFXAsset', 'r:skin', choices=[0]), F('mesh.PhysicsAssetInstance', 'r:skin', choices=[0]), *[F(f'{k}+{n}', 'f', choices=[0]) for k, at in (('local', 16), ('bones', 28)) for n in (at, at + 4, at + 8)], *[F(f'mesh.{k}', 'b', choices=[0]) for k in ('bNotUpdatingKinematicDueToDistance', 'bSkipAllUpdateWhenPhysicsAsleep', 'bForceDiscardRootMotion', 'bHasHadPhysicsBlendedIn', 'bRootMotionModeChangeNotify', 'bRootMotionExtractedNotify')], F('mesh.bForceRefpose', 'i', choices=[0]), F('mesh.bRMMOneFrameDelay', 'i', choices=[0]), F('mesh.LastRenderTime', 'f', choices=[0]), F('mesh.MinDistFactorForKinematicUpdate', 'f', choices=[0]), F('mind.bForceDesiredRotation', 'b'), F('pawn.Physics', 'y', choices=[1]), F('pawn.MovementState', 'y', choices=[1])] +
         [F(f'{k}+{n}', 'i', -32768, 32767, far=False) for k in ('pawn.Rotation', 'pawn.DesiredRotation', 'mind.Rotation', 'mind.DesiredRotation') for n in (4,)] +
         [F(f'{k}+{n}', 'i', choices=[0]) for k in ('pawn.Rotation', 'pawn.DesiredRotation', 'mind.Rotation', 'mind.DesiredRotation') for n in (0, 8)] + [
             F(f'{k}+{n}', 'f', choices=[bits(a)]) for k, a in (('pawn.DrawScale3D', 1.), ('mesh.Scale3D', 1.)) for n in (0, 4, 8)] + [F(k, 'f', choices=[bits(1.)]) for k in ('pawn.DrawScale', 'mesh.Scale')] + [F(f'mesh.Rotation+{n}', 'i', choices=[0]) for n in (0, 4, 8)],
         CARRIED + [('mesh.PreviousRMM', 'y'), ('mesh.bUpdateSkelWhenNotRendered', 'b'), ('mesh.bHasHadPhysicsBlendedIn', 'b')] + [(f'{k}+{n}', 'i') for k in ('pawn.Rotation', 'pawn.DesiredRotation', 'mind.Rotation', 'mind.DesiredRotation') for n in (4, 0, 8)], args=['dt', 'zero'], host_args=[], this='mesh', shape=carry_shape,
         refs={'mesh.SkeletalMesh': 'skin', 'mesh.Animations': 'node', 'mesh.Owner': 'pawn', 'pawn.Mesh': 'mesh', 'pawn.Controller': 'mind'}, blocks={'motion': 12, 'bases': 64, 'local': 32, 'bones': 0x48},
         lists={'mesh.SpaceBases': ('bases', 1), 'mesh.LocalAtoms': ('local', 1), 'skin.RefSkeleton': ('bones', 1)}, classes={'pawn': 0x1FFE9B0},
         code=[(0x545E50, 0x545E6C), (0xB516F0, 0xB5172E), (0xB51730, 0xB51755), (0x116F1C0, 0x116F3E0), (0x481E10, 0x481F8F), (0x695C40, 0x695D3B), (0x4814E0, 0x481621), (0x116F0A0, 0x116F1C0), (0x48DAB0, 0x48DB0D), (0x4A0D70, 0x4A0EF1), (0x84D560, 0x84D5B5)],
         stubs={0xC12050: Stub('MoveActor', 5, moved), 0x1212590: Stub('the pose of the clip', 4, carried_atoms), 0xB83190: Stub('the time', 0, lambda *a: 0., 'd'), 0xD1F600: Stub('the root as the options want it', 0, lambda *a: 0), 0xD1E430: Stub('the matrices of the bones', 2, lambda *a: 0)},
         globals={0x1FFBCA4: 0, 0x1F78AA0: 0x1234, **{0x1F73520 + 4 * k: bits(float(k == 3)) for k in range(4)}}, tables={**SINES, 0x1F659E4: struct.pack('<8f', 0, 0, 0, 1, 0, 0, 0, 1)},
         ignored={'mesh.bIgnoreControllers': 'set during the call, then put back', 'mesh.CachedAtomsTag': 'a count of the poses of the PC', **{f'mesh.RootBoneTranslation+{n}': 'nobody of ours reads it' for n in (0, 4, 8)}, **{f'mesh.RootMotionDelta+{n}': 'our turn goes straight to the pawn' for n in (0, 4, 8, 12)}},
         near={k: 2e-3 if 'Velocity' in k else 1e-5 for k, _ in CARRIED}, note='ours turns the movement by the rotation of the mesh and of the pawn, the PC by the matrix of the mesh', setup=leg_word, after=leg_word_back, title='the root of a clip in USkeletalMeshComponent::UpdateSkelPose' + _of))


# The place and the turn of one bone at a time of its clip: the two keys around it, and what is between them.
KEYS_OF_CLIP = 5


def two_keys(v, r):
    v['places'], v['turns'] = r.choice([1, KEYS_OF_CLIP]), r.choice([1, KEYS_OF_CLIP])
    length = real(v['length'])
    v['time'] = bits(r.choice([r.uniform(0, length), r.uniform(0, length), r.uniform(0, length), length, 0., length * r.randint(0, KEYS_OF_CLIP) / KEYS_OF_CLIP, length * r.randint(0, 4) / 4, length * (1 if v['loop'] else 1.1)]))
    q = [r.gauss(0, 1) for _ in range(4)]
    for n in range(KEYS_OF_CLIP):
        q = [a + r.gauss(0, .3) for a in q] if r.random() < .8 else [r.gauss(0, 1) for _ in range(4)]
        size = math.sqrt(sum(a * a for a in q)) * (1 if q[3] >= 0 else -1)
        at = 0 if v['turns'] == 1 else 24
        v.update({f'turn+{at + 12 * n + 4 * k}': bits(q[k] / size) for k in range(3)})


CASES.append(Case('clip_bone', 0xD07B90, 0xD08248, 'src/core/anim.h:sample_track', {}, [F('length', 'f', .1, 4, far=False), F('time', 'f', 0, 4), F('loop', 'i', choices=[0, 1]), F('places', 'i', choices=[1]), F('turns', 'i', choices=[1]), F('zero', 'i', choices=[0]), F('format', 'i', choices=[1])] +
     [F(f'place+{4 * k}', 'f', -60, 60, far=False) for k in range(3 * KEYS_OF_CLIP)] + [F(f'turn+{4 * k}', 'f', choices=[0]) for k in range(3 * KEYS_OF_CLIP + 6)],
     [(f'out+{4 * k}', 'f') for k in range(8)], args=['&out', '&place', 'places', '&turn', 'turns', 'zero', 'format', 'length', 'time', 'loop'], host_args=[], this='out', shape=two_keys,
     blocks={'out': 32, 'place': 12 * KEYS_OF_CLIP, 'turn': 24 + 12 * KEYS_OF_CLIP}, code=[(0xD078A0, 0xD079B2), (0xD06F60, 0xD06FD7), (0x695C40, 0x695D3B)], stubs={0x131172C: Stub('floor', 0, floor, 'd')},
     scratch={0x1FFCEA0: 28}, globals={0x1FFCEA0 + 4 * k: 0 for k in range(7)}, near={**{f'out+{4 * k}': 3e-4 for k in range(4)}, **{f'out+{4 * k}': 1e-4 for k in (4, 5, 6)}}, turns=['out+0'], title='the place and the turn of a bone between two keys'))
