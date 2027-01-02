"""The inputs, the clock and the events of a SeqAct_Interp. Addresses and field names only."""
import math
import struct
from bench import Case, F, bits, real
from cases_anim import cast
import numpy as np
from pcfn import Stub

PLACES = 6  # changes of position that a row can keep


def moved(m, this, args):
    """UInterpGroup::UpdateGroup (00e50c10): where the tracks go, and whether it is a jump."""
    at, _, _, jump = args
    n = m.log.get('event.moves', 0)
    m.log['event.moves'] = n + 1
    if n < PLACES:
        m.log[f'event.to{n}'], m.log[f'event.how{n}'] = at, 1 + int(jump != 0)
    return 0


def rebase(m, this, args):
    n = m.log.get('event.moves', 0)
    m.log['event.moves'] = n + 1
    if n < PLACES:
        m.log[f'event.how{n}'] = 3
    return 0


FLAGS = ['bIsPlaying', 'bPaused', 'bReversePlayback', 'bLooping', 'bRewindOnPlay', 'bNoResetOnRewind', 'bRewindIfAlreadyPlaying', 'bForceStartPos']
STATE = [('self.Position', 'f'), ('self.bIsPlaying', 'b'), ('self.bPaused', 'b'), ('self.bReversePlayback', 'b')]
PULSES = [f'in+{32 * n + 12}' for n in range(5)]
INPUTS = ([F(f'self.{k}', 'b') for k in FLAGS] + [F(k, 'i', choices=[0, 0, 1]) for k in PULSES] +
          [F('self.Position', 'f', 0, 5, edges=[0, 1e-4, 5], far=False), F('self.ForceStartPosition', 'f', -1, 8, edges=[0], far=False),
           F('self.PlayRate', 'f', choices=[bits(1.), bits(1.), bits(.5), bits(2.5), bits(0.)]), F('data.InterpLength', 'f', .5, 5, far=False),
           F('dt', 'f', 0, .5, edges=[0, 1 / 60], far=False), F('out+24', 'i', choices=[0, 0, 2]), F('out+68', 'i', choices=[0, 0, 2])] +
          [F(f'self.{k}', 'b', choices=[0]) for k in ('bClientSideOnly', 'bSkipUpdateIfNotVisible', 'bInterpForPathBuilding')] + [F(f'self.{k}', 'r:data', choices=[0]) for k in ('ReplicatedActor', 'ReplicatedActorClass')])


def places(v, r):
    if r.random() < .3:  # at an end
        v['self.Position'] = r.choice([0, v['data.InterpLength']])


def case(name, pc, end, title, outputs, **k):
    return Case(name, pc, end, 'src/core/matinee.h:MatineeClock', {'self': 'SeqAct_Interp', 'data': 'InterpData', 'group': 'InterpGroup', 'inst': 'InterpGroupInst'},
                INPUTS, outputs, title=title, shape=places, refs={'self.InterpData': 'data', 'inst.Group': 'group', 'insts+0': 'inst'},
                lists={'self.InputLinks': ('in', 5), 'self.OutputLinks': ('out', 2), 'self.GroupInst': ('insts', 1), 'self.LatentActors': ('none', 0)}, blocks={'in': 160, 'out': 88, 'insts': 4, 'none': 4},
                readable=['in', 'out', 'insts'], scratch={'in': 160},
                stubs={0xE50C10: Stub('the tracks', 4, moved), 0xE51CA0: Stub('the relative moves start again', 0, rebase), 0xE3C2A0: Stub('tells the actors', 0, lambda *a: 0),
                       0xE066C0: Stub('USequenceOp::Activated', 0, lambda *a: 0), 0xE4F380: Stub('binds the tracks', 0, lambda *a: 0),
                       0xE25E30: Stub('USequenceOp::GetObjectVars', 2, lambda *a: 0), 0xE3FB20: Stub('lets the tracks go', 0, lambda *a: 0), 0xB82C30: Stub('a client of a network game', 0, lambda *a: 3)},
                globals={0x1FFBCA4: 0x3000, 0x1F78AA0: 0}, **k)


MOVES = [('event.moves', 'i')] + [(f'event.how{n}', 'i') for n in range(PLACES)] + [(f'event.to{n}', 'f') for n in range(PLACES)]
CODE = [(0xE51D70, 0xE51DCD), (0xE39C90, 0xE39CD1), (0xE3C340, 0xE3C483), (0xE51DD0, 0xE5206A)]
CASES = [
    case('matinee_start', 0xE52070, 0xE522D8, 'USeqAct_Interp::Activated', STATE + MOVES, code=CODE),
    case('matinee_update', 0xE522E0, 0xE523B5, 'USeqAct_Interp::UpdateOp', STATE + MOVES + [('ret', 'i')], args=['dt'], ret='i', code=CODE),
    case('matinee_end', 0xE44F80, 0xE450D1, 'USeqAct_Interp::DeActivated', [('out+24', 'i'), ('out+68', 'i')],
         ignored={f'self.LatentActors+{n}': 'the list of actors is emptied' for n in (0, 4, 8)}),
]


def name_of(m, this, args):
    """FName::ToString (01113310): the number of the name says which key fires."""
    m.log['event.fired'] = m.log.get('event.fired', 0) | 1 << struct.unpack('<I', m.uc.mem_read(this, 4))[0]
    m.uc.mem_write(args[0], bytes(12))
    return args[0]


def on_a_key(v, r):
    v['data.InterpLength'] = v['time'] if r.random() < .15 else v['data.InterpLength']
    for a, b in (('time', 'at.LastUpdatePosition'), ('keys+0', 'time'), ('keys+12', 'at.LastUpdatePosition'), ('keys+24', 'data.InterpLength')):
        if r.random() < .25:
            v[a] = v[b]


CASES.append(Case('matinee_events', 0xE41F70, 0xE42199, 'src/core/matinee.cpp:matinee_event_due',
    {'self': 'InterpTrackEvent', 'at': 'InterpTrackInstEvent', 'inst': 'InterpGroupInst', 'op': 'SeqAct_Interp', 'group': 'InterpGroup', 'data': 'InterpData'},
    [F('time', 'f', 0, 3, edges=[0], far=False), F('jump', 'i', choices=[0, 0, 1]), F('at.LastUpdatePosition', 'f', 0, 3, edges=[0], far=False), F('data.InterpLength', 'f', .5, 3, far=False),
     F('op.bReversePlayback', 'b'), *[F(f'self.bFireEventsWhen{k}', 'b') for k in ('Forwards', 'Backwards', 'JumpingForwards')],
     *[F(f'keys+{12 * n}', 'f', 0, 3, edges=[0], far=False) for n in range(3)], *[F(f'keys+{12 * n + 4}', 'i', choices=[n]) for n in range(3)], *[F(f'keys+{12 * n + 8}', 'i', choices=[0]) for n in range(3)],
     F('out+24', 'i', choices=[0])],
    [('event.fired', 'i')], args=['time', '&at', 'jump'], host_args=[], title='UInterpTrackEvent::UpdateTrack', shape=on_a_key, outer={'at': 'inst', 'inst': 'op', 'self': 'group', 'group': 'data'},
    lists={'self.EventTrack': ('keys', 3), 'op.OutputLinks': ('out', 1)}, blocks={'keys': 36, 'out': 44}, readable=['keys', 'out'],
    ignored={'at.LastUpdatePosition': 'ours is the position of the action', 'out+24': 'counted by key'}, globals={0x1F78AA0: 0},
    stubs={0x1113310: Stub('FName::ToString', 1, name_of), 0xE07FC0: Stub('the output of that name', 2, lambda *a: 0)}))

# The fade of a scene. The PC reads the curve with 00d4a1d0, which gives a number here.
FADE = {'self': 'InterpTrackFade', 'at': 'InterpTrackInstFade', 'inst': 'InterpGroupInst', 'pc': 'TdPlayerController', 'camera': 'Camera'}
CASTS = {k: cast() for k in (0x5D95A0, 0xE4FE70)}
FADED = [('camera.bEnableFading', 'b'), ('camera.FadeAmount', 'f')]
FADE_IN = [F('inst.GroupActor', 'r:pc', choices=[1, 1, 1, 0]), F('pc.PlayerCamera', 'r:camera', choices=[1, 1, 1, 0]), F('camera.bEnableFading', 'b'),
           F('camera.FadeAmount', 'f', 0, 1, far=False)]
for name, pc, end, title, args, more in (
        ('fade_track', 0xE46C20, 0xE46C80, 'UInterpTrackFade::UpdateTrack', ['time', '&at', 'zero'],
         [F('time', 'f', 0, 9, far=False), F('curve', 'f', -1, 2, edges=[0, 1], far=False), F('zero', 'i', choices=[0]), F('pc.bDeleteMe', 'b', choices=[0, 0, 0, 1]), F('camera.bDeleteMe', 'b', choices=[0, 0, 0, 1])]),
        ('fade_track_end', 0xE50570, 0xE505C9, 'UInterpTrackInstFade::TermTrackInst', ['&self'],
         [F('self.bPersistFade', 'b'), F('camera.bDeleteMe', 'b', choices=[0, 0, 0, 1])])):
    CASES.append(Case(name, pc, end, 'src/core/me_fade.cpp:me_track_camera_fade' if args[0] == 'time' else 'src/core/me_fade.cpp:me_end_camera_fade', FADE, FADE_IN + more, FADED,
                      this='self' if args[0] == 'time' else 'at', args=args, host_args=[], title=title, outer={'at': 'inst'}, code=[(0xE42580, 0xE425EF)] if args[0] == 'time' else [],
                      stubs={0xD4A1D0: Stub('the curve of the track', 3, lambda m, this, args: real(m.log['values']['curve']), 'f'), **CASTS}))

# The curves of a scene. Method 1 takes the slopes as they are, whatever the time between two keys. No map has it, ours does not read it.
def keyed(size):
    def shape(v, r):
        t = 0.
        for k in range(4):
            v[f'keys+{size * k}'] = bits(t)
            t += r.choice([0., .25, 1., r.uniform(.01, 8.)]) if k else r.uniform(.01, 8.)
        if r.random() < .15:
            v['at'] = v[f'keys+{size * r.randrange(4)}']
    return shape


for name, pc, end, track, size, wide in (('curve_float', 0xD4A1D0, 0xD4A368, 'InterpTrackFloatProp', 20, 1), ('curve_vector', 0x7B53E0, 0x7B560D, 'InterpTrackVectorProp', 44, 3)):
    CASES.append(Case(name, pc, end, 'src/core/matinee.cpp:' + ('eval_curve' if wide == 1 else 'eval_curve_vec'), {'self': track},
        [F('curve+4', 'i', choices=[0, 1, 2, 4, 4, 4]), F('curve+12', 'i', choices=[0]), F('at', 'f', -1, 20, far=False), F('zero', 'i', choices=[0]), *[F(f'none+{4 * k}', 'f', choices=[0]) for k in range(wide)],
         *[F(f'keys+{size * k + 4 * o}', 'f', -500, 500, far=False) for k in range(4) for o in range(1, 1 + 3 * wide)], *[F(f'keys+{size * k}', 'f', 0, 20, far=False) for k in range(4)],
         *[F(f'keys+{size * k + size - 4}', 'i', choices=[0, 1, 2, 3, 4]) for k in range(4)]],
        [('ret', 'f')] if wide == 1 else [(f'place+{4 * k}', 'f') for k in range(3)], this='curve', args=(['at', '&none', 'zero'] if wide == 1 else ['&place', 'at', '&none', 'zero']), host_args=[],
        blocks={'curve': 16, 'keys': 4 * size, 'none': 12, **({} if wide == 1 else {'place': 12})}, refs={'curve+0': 'keys'}, ret='f' if wide == 1 else None, shape=keyed(size),
        code=[(0xD0FD90, 0xD0FE26)] if wide == 1 else [(0x6BF570, 0x6BF5F2), (0x7B46D0, 0x7B4811)], title='FInterpCurve::Eval', near={**({'ret': 2e-4} if wide == 1 else {f'place+{4 * k}': 2e-4 for k in range(3)})}, note='the method of old content is left out, no map has it'))

def power(m, this, args):
    from cases import number_on_top
    base = number_on_top(m, 1)
    return math.pow(base, number_on_top(m)) if base >= 0 else math.nan


# A colour that a scene moves: the light of the curve (0 to 1) to the bytes of a light component.
CASES.append(Case('colour_bytes', 0x45E400, 0x45E4E4, 'src/core/matinee.cpp:me_colour_byte', {'self': 'PointLightComponent'},
    [*[F(f'light+{4 * k}', 'f', -.2, 1.4, edges=[0, .5, 1], far=False) for k in range(3)], F('light+12', 'f', choices=[bits(1.)])], [('bytes+0', 'i')],
    this='bytes', args=['&light'], host_args=[], blocks={'bytes': 4, 'light': 16}, title='FColor(FLinearColor)',
    stubs={0x1311720: Stub('pow', 0, power, 'd', 2)}))


# The turns of a move track. The keys give roll, pitch and yaw in degrees.
KEYS = 3
SINES = {0x2028088: struct.pack('<16384f', *(math.sin(i * 2. * math.pi / 16384) for i in range(16384)))}
MATRICES = [(0x4FCE80, 0x4FD007), (0x116F0A0, 0x116F1BC), (0x4A0D70, 0x4A0EF1)]


def axes(r):
    """The matrix of a rotation, in rows."""
    (sp, cp), (sy, cy), (sr, cr) = ((math.sin(a), math.cos(a)) for a in ((n >> 2 & 0x3FFF) * 2 * math.pi / 16384 for n in r))
    return np.array([[cp * cy, cp * sy, sp], [sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp], [-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp]])


def as_a_turn(m, block='rot'):
    """The rotation of the PC as a quaternion: near the vertical two sets of angles are one rotation."""
    at = m.spans_by_label[block]
    (sp, cp), (sy, cy), (sr, cr) = ((math.sin(a), math.cos(a)) for a in (n * math.pi / 65536 for n in struct.unpack('<3i', m.uc.mem_read(at, 12))))
    for n, q in enumerate((cr * sp * sy - sr * cp * cy, -cr * sp * cy - sr * cp * sy, cr * cp * sy - sr * sp * cy, cr * cp * cy + sr * sp * sy)):
        m.log[f'event.q{n}'] = bits(q)


TURN = [(f'event.q{n}', 'f') for n in range(4)]
TURNED = dict(turns=['event.q0'], scratch={'loc': 12, 'rot': 12}, after=as_a_turn, note='the rotation is compared, not its angles: near the vertical two sets of angles are one rotation. The PC takes its sines from a table of 16384 angles')


def in_order(v, r):
    at = sorted(real(v[f'turns+{44 * n}']) for n in range(KEYS))
    for n in range(KEYS):
        v[f'turns+{44 * n}'] = bits(at[n])
        if r.random() < .3:  # a yaw alone, as most keys of the game
            v[f'turns+{44 * n + 4}'] = v[f'turns+{44 * n + 8}'] = 0
    if r.random() < .2:
        v['time'] = v[f'turns+{44 * r.randrange(KEYS)}']


CASES.append(Case('matinee_quat_turn', 0xE41080, 0xE4133E, 'src/core/matinee.h:matinee_rotation_by_quat', {'self': 'InterpTrackMove', 'inst': 'InterpTrackInstMove'},
    [F(f'turns+{44 * n + 4 + 4 * k}', 'f', -400, 400, edges=[0, 90, 180, -180, 360], far=False) for n in range(KEYS) for k in range(3)] +
    [F(f'turns+{44 * n}', 'f', 0, 5, far=False) for n in range(KEYS)] + [F('time', 'f', -.5, 5.5, edges=[0], far=False)] +
    [F(f'names+{4 * n}', 'i', choices=[0]) for n in range(3 * KEYS)] + [F('self.bUseQuatInterpolation', 'b', choices=[1])], TURN,
    args=['&inst', 'time', '&loc', '&rot'], host_args=[], title='UInterpTrackMove::GetKeyTransformAtTime', shape=in_order, blocks={'turns': 44 * KEYS, 'names': 12 * KEYS, 'loc': 12, 'rot': 12},
    readable=['turns', 'names', 'loc', 'rot'], lists={'self.EulerTrack': ('turns', KEYS), 'self.LookupTrack': ('names', KEYS)}, tables=SINES, near={k: 4e-4 for k, _ in TURN},
    code=MATRICES + [(0xE408D0, 0xE40AE0), (0x116FC20, 0x116FDEC), (0x11720C0, 0x117215D), (0x1172000, 0x1172058), (0x116F1C0, 0x116F3E0), (0x4814E0, 0x481621)],
    stubs={0xE40AE0: Stub('the place on the curve', 3, lambda m, this, args: args[0]), 0x1311908: Stub('acos', 0, lambda m, this, args: math.acos(m.x87(0)), '1')}, **TURNED))


def key_place(m, this, args):
    """The place that the keys give at the time: vf_174 (00e41080), here an input."""
    for n, at in ((0, args[2]), (12, args[3])):
        m.uc.mem_write(at, bytes(m.uc.mem_read(m.spans_by_label['key'] + n, 12)))
    return 0


def from_a_start(v, r):
    whole = lambda k: [v[f'{k}+{n}'] - (v[f'{k}+{n}'] >> 31 << 32) for n in (12, 16, 20)]
    if r.random() < .3:
        for n in range(6):  # a track whose first key is zero
            v[f'first+{4 * n}'] = 0
    if r.random() < .3:  # a start with a yaw alone
        v['start+12'] = v['start+20'] = 0
    if r.random() < .15:
        for n in (12, 16, 20):
            v[f'key+{n}'] = v[f'first+{n}']
    if r.random() < .5:  # the camera and its target are near each other
        v['actor.Location+8'] = v['target.Location+8']
    spot = lambda k: np.array([real(v[f'{k}+{n}']) for n in (0, 4, 8)])
    first, start = axes(whole('first')), axes(whole('start'))
    turn = first.T @ start
    for row, x in enumerate([*turn, spot('start') - spot('first') @ turn]):
        for n in range(4):
            v[f'inst.InitialTM+{16 * row + 4 * n}'] = bits(x[n]) if n < 3 else bits(float(row == 3))


PLACES6 = lambda k: [F(f'{k}+{4 * n}', 'f', -9000, 9000, far=False) for n in range(3)] + [F(f'{k}+{4 * n}', 'i', -70000, 70000) for n in range(3, 6)]
CASES.append(Case('matinee_move_place', 0xE41340, 0xE41798, 'src/core/matinee.cpp:matinee_place_from_start',
    {'self': 'InterpTrackMove', 'inst': 'InterpTrackInstMove', 'group': 'InterpGroupInst', 'op': 'SeqAct_Interp', 'other': 'InterpGroupInst', 'actor': 'CameraActor', 'target': 'InterpActor'},
    PLACES6('key') + PLACES6('first') + PLACES6('start') + [F(f'inst.InitialTM+{4 * n}', 'f', -4e4, 4e4) for n in range(16)] +
    [F(f'{k}.Location+{4 * n}', 'f', -9000, 9000, far=False) for k in ('actor', 'target') for n in range(3)] +
    [F('self.MoveFrame', 'y', choices=[0, 1, 1]), F('self.RotMode', 'y', choices=[0, 0, 1]), F('self.LookAtGroupName', 'i', choices=[5]), F('self.LookAtGroupName+4', 'i', choices=[0]),
     *[F(f'{k}.bDeleteMe', 'b', choices=[0]) for k in ('actor', 'target')], *[F(f'{k}.Base', 'i', choices=[0]) for k in ('actor', 'target')]],
    [(f'loc+{n}', 'f') for n in (0, 4, 8)] + TURN, args=['&inst', 0, '&loc', '&rot'], host_args=[], title='UInterpTrackMove::ComputeWorldSpaceKeyTransform', shape=from_a_start,
    blocks={'key': 24, 'first': 24, 'start': 24, 'loc': 12, 'rot': 12, 'turns': 44}, readable=['loc', 'rot', 'turns'], lists={'self.EulerTrack': ('turns', 1)}, tables={**SINES, 0x1F734E0: np.eye(4, dtype='<f4').tobytes()},
    outer={'inst': 'group', 'group': 'op', 'other': 'op'}, refs={'group.GroupActor': 'actor', 'other.GroupActor': 'target'},
    near={**{f'loc+{n}': 2e-2 for n in (0, 4, 8)}, **{k: 4e-4 for k, _ in TURN}},
    code=MATRICES + [(0xE3CA00, 0xE3CACE), (0xE3C6D0, 0xE3C79F), (0xE3C7A0, 0xE3C9C0), (0x4465B0, 0x446800), (0x116E4D0, 0x116E5C0), (0x116F000, 0x116F040), (0x116F040, 0x116F09F), (0x116E670, 0x116E6CE), (0x4AE050, 0x4AE230)],
    stubs={0xE41080: Stub('the place of the keys', 4, key_place), 0xE3C540: Stub('the group of that name', 2, lambda m, this, args: m.objects['other']), 0x5D95A0: Stub('no controller', 0, lambda *a: 0)}, **TURNED))


def the_key(v, r):
    at = sorted(real(v[f'keys+{16 * n}']) for n in range(3))
    for n in range(3):
        v[f'keys+{16 * n}'] = bits(at[n])
    for a, b in (('time', 'keys+16'), ('inst.LastUpdatePosition', 'keys+16'), ('inst.LastUpdatePosition', 'keys+0'), ('time', 'keys+32')):
        if r.random() < .15:
            v[a] = v[b]


def new_sound(m, this, args):
    m.log['event.starts'] = 1
    return m.objects['sound']


def sound_case(name, curve):
    """A sound track whose curve has `curve` keys."""
    CASES.append(Case(name, 0xE4ED20, 0xE4F05A, 'src/core/matinee.h:matinee_sound_level',
        {'self': 'InterpTrackSound', 'inst': 'InterpTrackInstSound', 'at': 'InterpGroupInst', 'group': 'InterpGroup', 'sound': 'AudioComponent', 'engine': 'GameEngine'},
        [F(f'keys+{16 * n + 4 * k}', 'f', *((0, 3) if k == 0 else (.2, 2)), far=False) for n in range(3) for k in range(3)] + [F(f'keys+{16 * n + 12}', 'i', choices=[n + 1]) for n in range(3)] +
        [F('time', 'f', 0, 3, edges=[0], far=False), F('jump', 'i', choices=[0, 0, 0, 1]), F('inst.LastUpdatePosition', 'f', 0, 3, edges=[0], far=False), F('inst.PlayAudioComp', 'r:sound', choices=[0]),
         F('at.GroupActor', 'i', choices=[0]), F('group.Class', 'i', choices=[0]), F('engine.TinyFont', 'i', choices=[0]), F('self.bSuppressSubtitles', 'b', choices=[0]), F('sound.bAllowSpatialization', 'b', choices=[1])] +
        [F(f'curve+{4 * n}', 'f', 0, 2, far=False) for n in range(4)] * bool(curve),
        [('event.starts', 'i'), ('sound.VolumeMultiplier', 'f'), ('sound.PitchMultiplier', 'f')], args=['time', '&inst', 'jump'], host_args=[], title='UInterpTrackSound::UpdateTrack', shape=the_key,
        outer={'inst': 'at', 'self': 'group'}, blocks={'keys': 48, 'curve': 44}, readable=['keys', 'curve'], lists={'self.Sounds': ('keys', 3), 'self.VectorTrack': ('curve', curve)},
        code=[(0xE3D2D0, 0xE3D360)] + [(0x7B53E0, 0x7B5630)] * bool(curve), globals={0x1FFD68C: 0x3000, 0x1FFBCA4: lambda m: m.objects['engine']}, scratch={},
        ignored={'inst.LastUpdatePosition': 'ours is the position of the action', 'inst.PlayAudioComp': 'the voice that started', 'sound.SubtitlePriority': 'play_director_cue gives the same number', 'sound.bAllowSpatialization': 'the sound of a director track'},
        stubs={0xB6B550: Stub('the voice of a cue', 0, new_sound), 0xB6A240: Stub('it plays', 0, lambda *a: 0), 0x408930: Stub('a director group', 1, lambda *a: 0)}))


sound_case('matinee_sound', 1)
sound_case('matinee_sound_no_curve', 0)


def toggled(m, this, args):
    m.log['event.asked'] = 1 + (args[0] != 0)
    return 0


def times_in_order(v, r):
    at = sorted(real(v[f'keys+{8 * n}']) for n in range(3))
    for n in range(3):
        v[f'keys+{8 * n}'] = bits(at[n])
        if r.random() < .15:
            v['time'] = v[f'keys+{8 * n}']
    if r.random() < .15:
        v['inst.LastUpdatePosition'] = v['time']


CASES.append(Case('matinee_toggle', 0xE418B0, 0xE41AE5, 'src/core/matinee.cpp:TrackToggle', {'self': 'InterpTrackToggle', 'inst': 'InterpTrackInstToggle', 'at': 'InterpGroupInst', 'actor': 'Emitter', 'dust': 'ParticleSystemComponent'},
    [F(f'keys+{8 * n}', 'f', 0, 3, far=False) for n in range(3)] + [F(f'keys+{8 * n + 4}', 'i', choices=[0, 1, 1, 2]) for n in range(3)] +
    [F('time', 'f', 0, 3, edges=[0], far=False), F('inst.LastUpdatePosition', 'f', 0, 3, edges=[0], far=False), F('jump', 'i', choices=[0, 0, 0, 1]), F('actor.bDeleteMe', 'b', choices=[0]), F('self.bActivateSystemEachUpdate', 'b', choices=[0])],
    [('event.asked', 'i')], args=['time', '&inst', 'jump'], host_args=[], title='UInterpTrackToggle::UpdateTrack, an emitter', shape=times_in_order, outer={'inst': 'at'}, blocks={'keys': 24}, readable=['keys'],
    refs={'at.GroupActor': 'actor', 'actor.ParticleSystemComponent': 'dust'}, lists={'self.ToggleTrack': ('keys', 3)}, ignored={'inst.LastUpdatePosition': 'ours is the position of the action'},
    note='bActivateSystemEachUpdate is off in all 173 tracks of the game',
    stubs={0x5AFBD0: Stub('it is an emitter', 0, lambda m, this, args: m.objects['actor']), 0xE3DCE0: Stub('no lens flare', 0, lambda *a: 0), 0x4F5730: Stub('no light', 0, lambda *a: 0), 0xD5D320: Stub('SetActive', 1, toggled)}))


def switched(value):
    def stub(m, this, args):
        m.log['event.switched'] = value
        return 0
    return stub


CASES.append(Case('particle_set_active', 0xD5D320, 0xD5D352, 'src/core/particle_life.h:particle_change', {'self': 'ParticleSystemComponent'},
    [F('on', 'i', choices=[0, 1]), *[F(f'self.{k}', 'b') for k in ('bIsActive', 'bWasDeactivated', 'bWasCompleted')]], [('event.switched', 'i')], args=['on'], host_args=[], title='UParticleSystemComponent::SetActive',
    stubs={0xD5D110: Stub('ActivateSystem', 1, switched(1)), 0xD56480: Stub('DeactivateSystem', 0, switched(2))}))
