"""Nodes of the animation trees, controls of the bones, sequence actions, sounds and HUD effects. Addresses, field names and
thresholds only."""
import math
import struct
import cases_anim as anim
from bench import Case, F, bits, real
from cases_anim import CHILD, IS_CLIP, RAND, RAND_IMPORT, cast
from pcfn import BenchFailure, Stub

CASES = []


def case(*a, **k):
    CASES.append(Case(*a, **k))


# The memory manager of the PC: an object whose table holds "give back". An array that grows takes a place in the block `room`.
MANAGER = 0x0F000300
ALLOCATOR = {'tables': {MANAGER: struct.pack('<5I', MANAGER + 4, 0, 0, 0x404330, 0x404320)}, 'globals': {0x2018708: MANAGER, 0x1F78AA0: 0}}


def grow(m, this, args):
    data, num, _ = struct.unpack('<3i', m.uc.mem_read(this, 12))
    if not data:
        at = m.log['room'] = m.log.get('room', m.spans_by_label['room'] - 64) + 64
        data = at
    m.uc.mem_write(this, struct.pack('<3i', data, num + args[0], 16))
    return num


ROOM = {0x40ADC0: Stub('grow an array', 3, grow), 0x404320: Stub('give memory back', 1, lambda *a: 0)}


def rand(m, this, args):
    seed = m.log['seed'] = (m.log.get('seed', m.log['values']['seed']) * 214013 + 2531011) & 0xFFFFFFFF
    return seed >> 16 & 32767


CHANCE = {'stubs': {RAND: Stub('rand', 0, rand)}, 'globals': {RAND_IMPORT: RAND}}
NAMES = range(3)
STARTED = [('CurrentTime', 'f'), ('PreviousTime', 'f'), ('Rate', 'f'), ('bPlaying', 'b'), ('bLooping', 'b')]
RANDOM = [F('seed', 'i', 0, 2000000000, far=False), F('self.ActiveChildIndex', 'i', 0, 2, far=False), F('self.bCallPlayOnChild', 'b', choices=[1, 1, 0]), F('self.bRunOnce', 'b', choices=[0, 0, 0, 1]),
          F('self.BlendTimeToGo', 'f', 0, .2, far=False), F('self.bPlayActiveChild', 'b', choices=[0])]
for n in NAMES:
    RANDOM += [F(f'self.RandomInfo[{n}].Chance', 'f', 0, 1, far=False)] + [F(f'self.RandomInfo[{n}].LoopCount{k}', 'y', 0, 3) for k in ('Min', 'Max', '')]
    RANDOM += [F(f'self.Children[{n}].Weight', 'f', 0, 1, far=False), F(f'self.TargetWeight[{n}]', 'f', 0, 1, far=False)]
    RANDOM += [F(f'clip{n}.{k}', 'b', choices=[0]) for k in ('bLoopingWithNotify', 'bForceRefposeWhenNotPlaying', 'bCauseActorAnimPlay')]
PICKED = [('self.ActiveChildIndex', 'i'), ('self.BlendTimeToGo', 'f')] + [
    x for n in NAMES for x in [(f'self.RandomInfo[{n}].LoopCount', 'y'), (f'self.Children[{n}].Weight', 'f'), (f'self.TargetWeight[{n}]', 'f')] + [(f'clip{n}.{k}', t) for k, t in STARTED]]
RANDOMS = dict(refs={'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn', **{f'self.Children[{n}].Anim': f'clip{n}' for n in NAMES}}, blocks={'room': 256}, readable=['room'], scratch={'room': 256},
               arrays={'self.Children': 3, 'self.TargetWeight': 3, 'self.RandomInfo': 3, 'self.BlendWeight': 0, 'self.BlendOutWeight': 0},
               elements={'self.Children': CHILD, 'self.RandomInfo': 'TdGame.TdAnimNodeRandom.TdRandomAnimInfo'}, host='random_clip', host_args=[],
               globals={**ALLOCATOR['globals'], **CHANCE['globals']}, tables=ALLOCATOR['tables'])
RANDOM_CODE = [(0x1210020, 0x12100AA), (0xCF13A0, 0xCF147E), (0x120DFD0, 0x120E016), (0xD02C10, 0xD02C8C)]
KIND = {'self': 'TdAnimNodeRandom', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn', **{f'clip{n}': 'TdAnimNodeSequence' for n in NAMES}}
def one_child(v, r):
    for n in NAMES:
        v[f'self.TargetWeight[{n}]'] = bits(float(n == v['self.ActiveChildIndex']))


case('random_clip', 0x12122A0, 0x1212533, 'src/core/animtree.cpp:choose_next_clip', KIND, RANDOM + [F('ended', 'i', choices=[0xFFFFFFFF])], PICKED, code=RANDOM_CODE,
     stubs={**IS_CLIP, **ROOM, **CHANCE['stubs']}, title='UTdAnimNodeRandom::ChooseNextAnimation', shape=one_child, **RANDOMS)


def ended_clip(v, r):
    one_child(v, r)
    v['ended'] = v['self.ActiveChildIndex'] if r.random() < .8 else r.randrange(3)


case('random_clip_over', 0x1212210, 0x121229A, 'src/core/animtree.cpp:end_random_clip', KIND, RANDOM + [F('ended', 'i', 0, 2, far=False)], PICKED,
     code=[(0x12122A0, 0x1212533), *RANDOM_CODE], stubs={**IS_CLIP, **ROOM, **CHANCE['stubs'], 0xCEDFE0: Stub('tell the parents', 3, lambda *a: 0)},
     title='UTdAnimNodeRandom::OnChildAnimEnd', shape=ended_clip, args=[lambda m: m.objects[f'clip{m.log["values"]["ended"]}'], 0, 0], **RANDOMS)
case('random_start', 0x1214370, 0x1214394, 'src/core/animtree.cpp:choose_next_clip', KIND, RANDOM + [F('ended', 'i', choices=[0xFFFFFFFF])], PICKED,
     code=[(0x12122A0, 0x1212533), *RANDOM_CODE], stubs={**IS_CLIP, **ROOM, **CHANCE['stubs'], 0x12142C0: Stub('InitAnim of the base class', 2, lambda *a: 0)}, args=['&mesh', 0],
     title='UTdAnimNodeRandom::InitAnim', shape=one_child, **RANDOMS)

# One tick of a slot with the clip of a move in it: the way out starts when the clip has no more time than that, and goes one step at once.
def slot_shape(v, r):
    n = v['self.TargetChildIndex'] = r.randrange(2)
    for c in range(2):
        v[f'self.TargetWeight[{c}]'] = bits(float(c == n))
    if not real(v['self.BlendTimeToGo']) > 0:  # a blend that is over has its child at 1
        v['self.BlendTimeToGo'] = 0
        for c in range(2):
            v[f'self.Children[{c}].Weight'] = v[f'self.TargetWeight[{c}]']
    if r.random() < .5:  # near the end of the clip, where the way out starts
        v['seq.CurrentTime'] = bits(real(v['clip.SequenceLength']) - r.random() * .3)


SLOT_OUT = [(x, t) for x, t in (('self.BlendTimeToGo', 'f'), ('self.TargetChildIndex', 'i'), ('self.bIsPlayingCustomAnim', 'b'), ('self.PendingBlendOutTime', 'f'))]
SLOT_OUT += [(f'self.{k}[{c}]{e}', 'f') for k, e in (('Children', '.Weight'), ('TargetWeight', '')) for c in range(2)]
case('slot_tick', 0xCF32F0, 0xCF347F, 'src/core/animtree.cpp:me_step_linear_blend', {'self': 'TdAnimNodeSlot', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn', 'seq': 'TdAnimNodeSequence', 'clip': 'AnimSequence'},
     [F('dt', 'f', .001, .1, edges=[1 / 60, 1 / 30], far=False), F('self.bIsPlayingCustomAnim', 'b'), F('self.CustomChildIndex', 'i', -1, 1, far=False), F('self.PendingBlendOutTime', 'f', -.3, .6, edges=[-1., 0., .2, .3], far=False),
      F('self.BlendTimeToGo', 'f', 0, .5, far=False), F('self.TargetChildIndex', 'i', 0, 1, far=False), F('self.Children[0].Weight', 'f', 0, 1, far=False), F('self.Children[1].Weight', 'f', 0, 1, far=False),
      F('self.TargetWeight[0]', 'f', choices=[0]), F('self.TargetWeight[1]', 'f', choices=[0]), F('self.Children[0].Anim', 'i', choices=[0]), F('self.Children[1].Anim', 'r:seq', choices=[1]),
      F('self.bRelevant', 'b', choices=[1]), F('seq.AnimSeq', 'r:clip', choices=[1]), F('seq.CurrentTime', 'f', 0, 3, far=False), F('seq.Rate', 'f', -2, 2), F('seq.SynchGroupName+0', 'i', choices=[0]), F('seq.SynchGroupName+4', 'i', choices=[0]),
      F('clip.SequenceLength', 'f', .1, 3, far=False), F('clip.RateScale', 'f', .5, 2), F('mesh.GlobalAnimRateScale', 'f', .5, 2)],
     SLOT_OUT, args=['dt', 'dt'], refs={'self.SkelComponent': 'mesh', 'seq.SkelComponent': 'mesh', 'mesh.Owner': 'pawn'}, arrays={'self.Children': 2, 'self.TargetWeight': 2}, elements={'self.Children': CHILD}, host='tick_slot',
     code=[(0xCF3180, 0xCF31A5), (0xCEFF80, 0xCF0036), (0xD02D30, 0xD02DC8), (0xD045D0, 0xD04676), (0xCEDEF0, 0xCEDF3E)],
     stubs={0xCF0580: anim.cast(), 0xCEDEA0: Stub('the child gets its weight', 1, lambda *a: 0)}, title='UAnimNodeSlot::TickAnim with StopCustomAnim, SetActiveChild and GetTimeLeft', shape=slot_shape)

# A crossfader that holds two clips at fixed shares: what each clip gets in one tick. The tree gives the node its full weight.
case('crossfader', 0xCF5590, 0xCF5675, 'src/core/animtree.cpp:share_two', {'self': 'AnimNodeCrossfader', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn', 'first': 'TdAnimNodeSequence', 'second': 'TdAnimNodeSequence'},
     [F('dt', 'f', .001, .1, far=False), F('self.Child2Weight', 'f', 0, 1, edges=[0., .25564, .5, 1.], far=False), F('self.BlendTimeToGo', 'f', choices=[0]), F('self.PendingBlendOutTimeOneShot', 'f', choices=[0]), F('self.bDontBlendOutOneShot', 'b'),
      F('self.NodeTotalWeight', 'f', choices=[0x3F800000]), F('self.bRelevant', 'b', choices=[1]), F('first.TotalWeightAccumulator', 'f', choices=[0]), F('second.TotalWeightAccumulator', 'f', choices=[0])],
     [('first.TotalWeightAccumulator', 'f'), ('second.TotalWeightAccumulator', 'f')] + [(f'self.Children[{c}].{k}', 'f') for c in range(2) for k in ('Weight', 'TotalWeight')], args=['dt', 'dt'], host_args=['dt'], host='crossfade',
     refs={'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn', 'self.Children[0].Anim': 'first', 'self.Children[1].Anim': 'second'}, arrays={'self.Children': 2}, elements={'self.Children': CHILD},
     code=[(0xCEE0D0, 0xCEE1A3), (0xCEDEF0, 0xCEDF3E), (0xCEDEA0, 0xCEDEE6)], title='UAnimNodeCrossfader::TickAnim with UAnimNodeBlend::TickAnim, no blend running')
case('mask_share', 0xCEE0D0, 0xCEE1A3, 'src/core/animtree.cpp:me_tick_anim_nodes', {'self': 'AnimNodeBlendPerBone', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn', 'first': 'TdAnimNodeSequence', 'second': 'TdAnimNodeSequence'},
     [F('dt', 'f', .001, .1, far=False), F('self.Child2Weight', 'f', 0, 1, edges=[0., .25564, .5, 1.], far=False), F('self.BlendTimeToGo', 'f', choices=[0]),
      F('self.NodeTotalWeight', 'f', choices=[0x3F800000]), F('self.bRelevant', 'b', choices=[1]), F('first.TotalWeightAccumulator', 'f', choices=[0]), F('second.TotalWeightAccumulator', 'f', choices=[0])],
     [('first.TotalWeightAccumulator', 'f'), ('second.TotalWeightAccumulator', 'f')] + [(f'self.Children[{c}].{k}', 'f') for c in range(2) for k in ('Weight', 'TotalWeight')], args=['dt', 'dt'], host_args=['dt'], host='crossfade',
     refs={'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn', 'self.Children[0].Anim': 'first', 'self.Children[1].Anim': 'second'}, arrays={'self.Children': 2}, elements={'self.Children': CHILD},
     code=[(0xCEE220, 0xCEE29D), (0xCEDEF0, 0xCEDF3E), (0xCEDEA0, 0xCEDEE6)], title='UAnimNodeBlendPerBone, the weights that its two children get')

# The nodes of a hang, a ledge and a swing, for one whole tick.
TURN = dict(edges=[0, 16384, -16384, 32768, -32768])
SET_MOVE = (0x1210020, 0x12100AA)
OURS = 'src/core/animtree.cpp:me_tick_anim_nodes'


def hang(name, pc, end, cls, move, at, inputs, children, caster, title, code=(), objects=None, stubs=None, **k):
    anim.whole(name, pc, end, cls, [SET_MOVE, *code], {**({'move': move} if move else {}), **(objects or {})}, inputs, {f'pawn.Moves[{at}]': 'move'} if move else {}, children=children,
               stubs={**({caster: cast()} if caster else {}), **(stubs or {})}, title=title, ignored={}, arrays={'pawn.Moves': at + 1} if move else {}, enums=False, ours=OURS, **k)


hang('ledge_walk', 0x1213350, 0x12133CF, 'TdAnimNodeLedgeWalk', 'TdMove_LedgeWalk', 30, [F('move.StrafeFactor', 'f', -1, 1)], 2, 0x120E870, 'UTdAnimNodeLedgeWalk::TickAnim')
hang('grab_transfer_node', 0x1211B60, 0x1211BDD, 'TdAnimNodeGrabTransfer', 'TdMove_GrabTransfer', 31, [F('move.TransferHint', 'y', 0, 3)], 3, 0x120E750, 'UTdAnimNodeGrabTransfer::TickAnim')
hang('swing', 0x1213950, 0x1213A43, 'TdAnimNodeSwing', 'TdMove_Swing', 60, [F('move.SwingAngle', 'f', -2, 2)], 3, 0x120E8D0, 'UTdAnimNodeSwing::TickAnim')
SIDES = [x for k in ('MoveNormal', 'MoveLedgeNormal') for x in [F(f'pawn.{k}+{4 * n}', 'f', -1, 1, far=False) for n in range(3)]]


def unit(v, r):
    for k in ('MoveNormal', 'MoveLedgeNormal'):
        way = [r.gauss(0, 1), r.gauss(0, 1), 0. if k == 'MoveNormal' else r.gauss(0, 1)]
        size = sum(x * x for x in way) ** .5
        v.update({f'pawn.{k}+{4 * n}': bits(x / size) for n, x in enumerate(way)})


def asin(m, this, args):
    import math
    x = m.x87(0)
    return math.asin(x) if abs(x) <= 1 else math.nan


hang('grab_slope', 0x1213EA0, 0x1213ECA, 'TdAnimNodeGrabSlope', None, 0, SIDES, 3, None, 'UTdAnimNodeGrabSlope::TickAnim with UpdateWeights', code=[(0x1213ED0, 0x1214085)],
     stubs={0x13118EA: Stub('asin', 0, asin, '1')}, extra=unit)
hang('grabbing', 0x12118A0, 0x1211B44, 'TdAnimNodeGrabbing', 'TdMove_Grab', 3,
     [F('pawn.Controller', 'r:pc'), F('pc.Rotation+4', 'i', -40000, 40000, **TURN), F('pawn.Rotation+4', 'i', -40000, 40000, **TURN), F('pawn.RemoteViewYaw', 'i', -40000, 40000, **TURN),
      F('pawn.CurrentGrabTurnType', 'y', 0, 4), F('move.GrabType', 'y', 0, 2), F('move.PreviousGrabType', 'y', 0, 2), F('move.bSlopedLedge', 'b'), F('move.StartTurningAngle', 'f', 0, 16384, far=False)],
     6, 0x1206A90, 'UTdAnimNodeGrabbing::TickAnim', code=[(0x11F2E90, 0x11F2EA9)], objects={'pc': 'TdPlayerController'},
     more_outputs=[('self.CurrentDeltaYaw', 'i')] + [(f'self.BlendWeight[{n}]', 'f') for n in range(2)])


def activated(v, r):
    """Its Activate gives any weights to reach."""
    if real(v['self.BlendTimeToGo']) > 0:
        for n in range(3):
            v[f'self.TargetWeight[{n}]'] = bits(r.random())


hang('custom_blend', 0x1214090, 0x12140F4, 'TdAnimNodeCustomBlend', None, 0, [F('self.Duration', 'f', 0, .3), F('self.BlendOutTime', 'f', 0, .5)], 3, None, 'UTdAnimNodeCustomBlend::TickAnim',
     extra=activated, more_outputs=[('self.Duration', 'f')])
case('slot_blend_out', 0x120DEB0, 0x120DEC1, 'src/core/me_parkour.cpp:set_slot_blend_out_time', {'self': 'TdAnimNodeSlot'}, [F('seconds', 'f', 0, 2)], [('self.PendingBlendOutTime', 'f')],
     args=['seconds'], host='native:SetBlendOutTime', title='UTdAnimNodeSlot::SetBlendOutTime')
CASES += [c for c in anim.CASES if c.name in ('ledge_walk', 'grab_transfer_node', 'swing', 'grab_slope', 'grabbing', 'custom_blend')]


# The direction of the legs, and what the node gives to the bones after it: turned over when bInvertXAxis says so.
anim.aim_case('dir_bone_turned', *anim.DIR, 'TdAnimNodeDirBone', anim.LOOK + anim.LEGS + [F('self.bUsePitch', 'b'), F('self.bInvertXAxis', 'b')], anim.AIM,
              'UTdAnimNodeDirBone::TickAnim, then GetAim', objects={'ai': 'TdAIController'}, stubs=anim.CONTROLLED, code=[(0x120E130, 0x120E16B)], then=[(0x120E130, ('&self.Aim+0',))])


def controller(m):
    v = m.log['values']
    m.uc.mem_write(m.objects['pawn'] + 0x1CC, struct.pack('<I', m.objects['ai'] if v['mind'] else 0))
    m.uc.mem_write(m.objects['ai'] + 0x34, struct.pack('<I', m.spans_by_label['class']))
    m.uc.mem_write(m.spans_by_label['class'], struct.pack('<ii', 0, 1) + bytes(0x24) + struct.pack('<ii', 1 if v['is_celeste'] else 2, 0))
    for at, size in ((m.objects['pawn'] + 0x1CC, 4), (m.objects['ai'] + 0x34, 4), (m.spans_by_label['class'], 0x34)):
        m.allow(at, size)
    return 1


def taser_test(m, this, args):
    """CruddyCelesteTaserTest: neither in the state Taser nor in Immobile."""
    m.uc.mem_write(args[1] + 4, struct.pack('<I', m.log['values']['state'] not in (1, 2)))


anim.switch('fists', 'TdAnimNodeIdleAnimationSwitch', [(0x120E500, 0x120E566), (0x120D7B0, 0x120D7FD)], {'ai': 'TdAIController:TdAi_Celeste', 'other': 'TdAIController'},
            [F('mind', 'i', choices=[1, 1, 1, 0]), F('is_celeste', 'i', choices=[1, 1, 0]), F('state', 'i', 0, 3, far=False)], 'UTdAnimNodeIdleAnimationSwitch::GetState',
            blocks={'class': 0x40}, stubs_too={0x11090D0: Stub('find a script function', 3, lambda m, this, args: 1), 0x114AB80: Stub('run the test of the state', 3, taser_test)},
            globals={0x205627C: controller, 0x2056280: 0, 0x2055810: 1, 0x2055814: 0}, host='fists')


def mesh_owner(m):
    who = m.log['values']['who']
    m.uc.mem_write(m.objects['mesh'] + 0x4C, struct.pack('<I', [0, m.objects['pawn'], m.objects['weapon']][who]))
    m.allow(m.objects['mesh'] + 0x4C, 4)
    return 0


def pawn_found(m):
    m.log['found'] = int(struct.unpack('<I', m.uc.mem_read(m.objects['self'] + 0x164, 4))[0] == m.objects['pawn'])


def node_pawn_found(m):
    m.log['found'] = int(struct.unpack('<I', m.uc.mem_read(m.objects['self'] + 0x104, 4))[0] == m.objects['pawn'])


# A weapon on a socket has the owner of the mesh that carries it (00D24E40), so for the PC it is the pawn like her own mesh.
OWNERS = {0x11C3390: cast(lambda m: anim.stack(m) == m.objects['pawn']), 0x120E6F0: cast(lambda m: anim.stack(m) == m.objects['weapon'])}
case('state_owner', 0x12142C0, 0x1214318, 'src/core/animtree.cpp:state_pawn',
     {'self': 'TdAnimNodeWalkingState', 'mesh': 'TdSkeletalMeshComponent', 'body': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn', 'weapon': 'TdWeapon'},
     [F('who', 'i', 0, 2, far=False), F('on_socket', 'i', choices=[0, 1]), F('weapon.Owner', 'r:pawn'), F('body.Owner', 'r:pawn', choices=[1]), F('self.TdPawnOwner', 'r:pawn', choices=[0]),
      F('zero', 'i', choices=[0])], [('found', 'i')], args=['&mesh', 'zero'], stubs={**OWNERS, 0xCF59F0: Stub('InitAnim of the base class', 2, lambda *a: 0)}, globals={0x2020740: mesh_owner},
     after=node_pawn_found, ignored={'self.TdPawnOwner': 'compared as `found`'}, title='UTdAnimNodeBlendList::InitAnim')
case('clip_owner', 0x12143A0, 0x1214404, 'src/core/animtree.cpp:me_resolve_td_pawn_owner', {'self': 'TdAnimNodeSequence', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn', 'weapon': 'TdWeapon'},
     [F('who', 'i', 0, 2, far=False), F('weapon.Owner', 'r:pawn'), F('self.TdPawnOwner', 'r:pawn', choices=[0]), F('self.bCached', 'b', choices=[0]), F('zero', 'i', choices=[0])], [('found', 'i'), ('self.bCached', 'b')], args=['&mesh', 'zero'],
     stubs={**OWNERS, 0xD02350: Stub('InitAnim of the base class', 2, lambda *a: 0)},
     globals={0x2020740: mesh_owner}, after=pawn_found, ignored={'self.TdPawnOwner': 'compared as `found`'}, title='UTdAnimNodeSequence::InitAnim')
CASES += [c for c in anim.CASES if c.name in ('dir_bone_turned', 'fists')]


# The breath and the clothes of a clip. The controller of the player is asked for a component: which cue, and at a place or on her.
def component(m, this, args):
    m.log['cue'] = next((n + 1 for n in range(6) if m.objects[f'cue{n}'] == args[0]), 0)
    m.log['placed'] = args[3]
    if m.log['cue'] and args[1] != m.objects['pawn']:
        raise BenchFailure('the sound is not of the pawn')
    return 0


def pawn_of_mesh(m):
    m.uc.mem_write(m.objects['mesh'] + 0x4C, struct.pack('<I', m.objects['pawn'] if m.log['values']['owned'] else 0))
    m.allow(m.objects['mesh'] + 0x4C, 4)
    return 1


def bone_place(m, this, args):
    m.allow(m.spans_by_label['place'], 12)
    return m.spans_by_label['place']


case('character_sound', 0x12126C0, 0x1212851, 'src/core/audio_runtime.cpp:me_character_cue',
     {'self': 'TdAnimNotify_CharacterSound', 'node': 'TdAnimNodeSequence', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn', 'player': 'TdPlayerController', **{f'cue{n}': 'SoundCue' for n in range(6)}},
     [F('owned', 'i', choices=[1, 1, 1, 0]), F('pawn.Controller', 'r:player'), F('self.TriggerType', 'y', 0, 8), F('pawn.NoOfBreathingSounds', 'y', 0, 4), F('pawn.bDisableCharacterSounds', 'b', choices=[0, 0, 0, 1]),
      F('pawn.bCharacterInhaling', 'b'), F('pawn.bDeleteMe', 'b', choices=[0]), F('self.BoneName+0', 'i', choices=[0, 0, 5]), F('self.BoneName+4', 'i', choices=[0]), F('self.bFollowActor', 'b'),
      *[F(f'mesh.LocalToWorld+{n}', 'f', choices=[0]) for n in (48, 52, 56)]],
     [('cue', 'i'), ('placed', 'i'), ('pawn.bCharacterInhaling', 'b')], args=['&node'], host_args=[], refs={'node.SkelComponent': 'mesh', **{f'pawn.CharacterSoundCues[{n}]': f'cue{n}' for n in range(6)}},
     arrays={'pawn.CharacterSoundCues': 6}, blocks={'place': 12}, code=[(0x12B5E30, 0x12B5EA5), (0xB99630, 0xB99640), (0x41E0B0, 0x41E0CF)],
     stubs={0x11C3390: cast(), 0x5D95A0: cast(), 0xD1A9D0: Stub('the place of a bone', 4, bone_place), 0xEF68F0: Stub('a component of the player', 7, component)},
     globals={0x2027FD8: pawn_of_mesh}, readable=['place'], title='UTdAnimNotify_CharacterSound::Notify', note='the place itself is not compared')


# The node of the weapon's grip hands on the pose of its child, or the pose of the skeleton when it has none.
def every_bone(m):
    m.uc.mem_write(m.spans_by_label['order'], bytes(range(6)))
    m.allow(0x1F659E4, 32)
    return 0


def through_shape(v, r):
    v['self.Children[0].Anim'] = v['fed']
    anim.rest_shape(v, r)
    for n in range(5):
        v.pop(f'rest+{4 * n}')


case('pose_through', 0x1210460, 0x12104DD, 'src/core/animtree.cpp:PlanWriter', {'self': 'TdAnimNodeWeaponPoseOffset', 'mesh': 'TdSkeletalMeshComponent', 'skin': 'SkeletalMesh', 'clip': 'TdAnimNodeSequence', 'pawn': 'TdBotPawn'},
     [F(f'{name}+{at + 4 * k}', 'f', choices=[0]) for n in range(6) for name, at in (('pose', 32 * n), ('bones', 0x48 * n + 0xC)) for k in range(7)] +
     [F('fed', 'i', choices=[1, 1, 1, 0]), F('self.Children[0].Anim', 'r:clip'), F('has', 'i', choices=[0])], [(k, 'f') for k in anim.REST_OUT], args=['&atoms', '&wanted', '&motion', '&flag'], host_args=[], host='rest_bones',
     refs={'self.SkelComponent': 'mesh', 'mesh.SkeletalMesh': 'skin'}, arrays={'self.Children': 1}, elements={'self.Children': CHILD},
     blocks={'atoms': 12, 'out': 192, 'bones': 6 * 0x48, 'wanted': 12, 'order': 8, 'motion': 32, 'flag': 4}, readable=['order'],
     lists={'atoms': ('out', 6), 'skin.RefSkeleton': ('bones', 6), 'wanted': ('order', 6)}, shape=through_shape, scratch={'motion': 32, 'flag': 4}, code=[(0xCEDCB0, 0xCEDD21)],
     globals={0x1F659E4: every_bone}, stubs={0xCF7DF0: Stub('the pose kept from before', 3, lambda *a: 0), 0x1212590: Stub('the pose of the clip', 4, anim.child_atoms)}, near={k: 2e-7 for k in anim.REST_OUT},
     note='ours makes each rotation a unit again', title='UTdAnimNodePoseOffset::GetBoneAtoms')


# The names of the bones that keep their rest become numbers, in order. Names 100 to 105 are bones, others are not.
def sort_numbers(m, this, args):
    raw = m.uc.mem_read(args[0], 4 * args[1])
    m.uc.mem_write(args[0], struct.pack(f'<{args[1]}i', *sorted(struct.unpack(f'<{args[1]}i', raw))))


def found_bones(m):
    data, count, _ = struct.unpack('<3i', m.uc.mem_read(m.objects['self'] + 0xDC, 12))
    m.log['count'] = count
    m.log.update({f'bone{n}': 0 for n in range(3)})
    m.log.update({f'bone{n}': v for n, v in enumerate(struct.unpack(f'<{count}i', m.uc.mem_read(data, 4 * count)) if count else ())})


def other_names(v, r):
    v.update({f'names+{8 * n}': k for n, k in enumerate(r.sample(range(100, 109), 3))})


case('rest_names', 0x12178E0, 0x1217917, 'src/core/animtree.cpp:bind_ignored_transforms', {'self': 'TdAnimNodeIgnoreTransforms', 'mesh': 'TdSkeletalMeshComponent', 'skin': 'SkeletalMesh', 'pawn': 'TdBotPawn'},
     [F(f'names+{8 * n}', 'i', choices=[100 + n]) for n in range(3)] + [F(f'names+{8 * n + 4}', 'i', choices=[0]) for n in range(3)] + [F('self.bHierarchicalInclusion', 'b', choices=[0]), F('zero', 'i', choices=[0])],
     [('count', 'i')] + [(f'bone{n}', 'i') for n in range(3)], args=['&mesh', 'zero'], host_args=[], refs={'mesh.SkeletalMesh': 'skin'}, blocks={'names': 24, 'numbers': 64}, lists={'self.BoneNames': ('names', 3), 'self.BoneIndices': ('numbers', 0)},
     shape=other_names, scratch={'numbers': 64}, code=[(0x1214CC0, 0x1214E0F)], after=found_bones, tables=ALLOCATOR['tables'], globals=ALLOCATOR['globals'], ignored={f'self.BoneIndices+{n}': 'compared as numbers in order' for n in (0, 4, 8)},
     stubs={0xCF51A0: Stub('InitAnim of the base class', 2, lambda *a: 0), 0xD2D970: Stub('the bone of a name', 2, lambda m, this, args: args[0] - 100 if args[0] < 106 else 0xFFFFFFFF), 0x10DC290: Stub('room for an array', 1, lambda *a: 8),
            0x404330: Stub('more room', 3, lambda m, *a: m.spans_by_label['numbers']), 0x10F2DA0: Stub('sort', 0, lambda m, this, args: sort_numbers(m, this, [anim.stack(m, n) for n in range(2)]))},
     title='UTdAnimNodeIgnoreTransforms::InitAnim', note='bHierarchicalInclusion is false in every object of the packages')


# The nodes of a playing sound. The PC keeps numbers for each node in a block of the component; the first run makes it.
def kept(m, this, args):
    m.uc.mem_write(args[0], struct.pack('<i', -1 if m.log['values']['fresh'] else 0))
    return args[0]


KEPT = {0xB780F0: Stub('where the numbers of a node are', 2, kept), 0x40ADC0: Stub('room for them', 3, lambda *a: 0), 0xB7CF10: Stub('note the place', 2, lambda *a: 0),
        0xB75550: Stub('the nodes below', 5, lambda *a: 0), 0xB822C0: Stub('the world', 0, lambda m, *a: m.objects['info']),
        0xB82C60: Stub('the player, for a drawing', 0, lambda *a: 0), 0x410D50: Stub('a cast', 0, lambda *a: 0)}
CURVE = (0x1227F40, 0x1227FCC)
HEARD = [F('sound.CurrentVolume', 'f', 0, 2, far=False), F('sound.CurrentPitch', 'f', .4, 2, far=False)]
SOUND = [('sound.CurrentVolume', 'f'), ('sound.CurrentPitch', 'f')]


def node_case(name, pc, end, cls, inputs, outputs, words=3, objects=None, stubs=None, globals=None, code=(), blocks=None, lists=None, readable=(), scratch=None, args=(0, 0, 0, '&sound', 0), **k):
    out = [o for o, _ in outputs]
    case(name, pc, end, k.pop('ours', 'src/core/sound_nodes.cpp:SoundLeafNodes::apply'), {'self': cls, 'sound': 'AudioComponent', 'info': 'WorldInfo', **(objects or {})}, inputs + [F('fresh', 'i', choices=[0]) for _ in 'x' if not any(f.key == 'fresh' for f in inputs)], outputs,
         args=list(args), host_args=[], blocks={'data': 64, 'pair': 16, **(blocks or {})}, readable=['data', 'pair', *readable], scratch={'data': 4 * words, **(scratch or {})},
         lists={'sound.SoundNodeOffsetMap': ('pair', 1), 'sound.SoundNodeData': ('data', 0), **(lists or {})}, stubs={**KEPT, **(stubs or {})}, globals={0x1FFBCA4: 0x0F000200, **(globals or {})}, code=[CURVE, (0x1227FE0, 0x122805C), *code], **k)


HIGH = [0, bits(.2), bits(.7), bits(1.), bits(.55), bits(3.)]
case('sound_high', 0xB65D20, 0xB65DE6, 'src/core/scripted_sound.cpp:HighRamp::at', {'self': 'AudioComponent'},
     [F(f'self.{k}', 'f', 0, 20) for k in ('PlaybackTime', 'AdjustLowPassStartTime', 'AdjustLowPassStopTime')] + [F(f'self.{k}', 'f', choices=HIGH) for k in ('AdjustLowPassTargetLevel', 'CurrAdjustLowPassLevel')],
     [('ret', 'f'), ('self.CurrAdjustLowPassLevel', 'f'), ('self.AdjustLowPassStartTime', 'f')], title='UAudioComponent, the value of AdjustLowPassFiltering', ret='f')


def slower_first(v, r):
    for a, b in (('Min', 'Max'),):
        lo, hi = v[f'self.{a}Speed'], v[f'self.{b}Speed']
        if real(hi) < real(lo):
            v[f'self.{a}Speed'], v[f'self.{b}Speed'] = hi, lo


node_case('sound_velocity', 0x122BE20, 0x122C33A, 'TdSoundNodeVelocity',
          HEARD + [F('fresh', 'i', choices=[0, 0, 0, 1]), F('data+0', 'i', choices=[0]), F('data+4', 'i', choices=[0]), F('data+8', 'f', 0, 900, far=False), F('sound.Owner', 'r:pawn'), F('pawn.CustomSoundInput', 'f', 0, 900, far=False), F('info.DeltaSeconds', 'f', 0, .1, far=False),
                   F('self.TypeOfSpeed', 'y', 0, 3), F('self.InterpolationMethod', 'y', 0, 3), F('self.bModulateVolume', 'b', choices=[1, 1, 0]), F('self.bModulatePitch', 'b', choices=[1, 1, 0]),
                   F('self.MinSpeed', 'f', 0, 500, far=False), F('self.MaxSpeed', 'f', 0, 900, far=False), F('self.FadeInTimeFilter', 'f', choices=[0, bits(.5), bits(1.)]), F('self.FadeOutTimeFilter', 'f', choices=[0, bits(.5), bits(1.)]),
                   *[F(f'self.{k}At{a}Speed', 'f', 0, 1.5, far=False) for k in ('Volume', 'Pitch') for a in ('Min', 'Max')],
                   *[F(f'{o}+{n}', 'f', -500, 500, far=False) for o, at in (('pawn.Velocity', 0), ('listener', 52)) for n in (at, at + 4, at + 8)]],
          SOUND + [('data+8', 'f')], objects={'pawn': 'TdPlayerPawn'}, refs={'sound.Listener': 'listener'}, blocks={'listener': 64}, shape=slower_first, stubs={0x11C3390: cast()}, code=[(0x1228060, 0x12280AE)],
          ours='src/core/audio_runtime.cpp:AudioVelocity::apply', title='UTdSoundNodeVelocity::ParseNodes')
node_case('sound_envelope', 0x122A810, 0x122AAE9, 'TdSoundNodeADSR',
          HEARD + [F('data+0', 'i', choices=[0]), F('seconds', 'f', 0, 6, far=False), F('sound.PlaybackTime', 'f', 0, 6, far=False), *[F(f'data+{n}', 'f', 0, 3, far=False) for n in (4, 8, 16)], F('data+12', 'f', 0, 1, far=False),
                   *[F(f'self.{k}InterpolationMethod', 'y', 0, 3) for k in ('Attack', 'Decay', 'Release')], F('self.bModulateVolume', 'b', choices=[1, 1, 0]), F('self.bModulatePitch', 'b')],
          SOUND + [(f'data+{n}', 'f') for n in (8, 12, 16)], words=5, stubs={0xB755C0: Stub('how long the nodes below last', 0, lambda m, *a: real(m.log['values']['seconds']), 'f')}, code=[(0x12280B0, 0x1228104)],
          ours='src/core/sound_nodes.cpp:SoundEnvelope', title='UTdSoundNodeADSR::ParseNodes')
node_case('sound_slow', 0x1229060, 0x122921F, 'TdSoundNodeSlowMotion', HEARD + [F('info.TimeDilation', 'f', .05, 1, far=False), F('self.PitchInterpolationMethod', 'y', 0, 3), F('self.bModulateVolume', 'b'), F('self.bModulatePitch', 'b')],
          SOUND, title='UTdSoundNodeSlowMotion::ParseNodes')
node_case('sound_place', 0x122B8F0, 0x122BC7C, 'TdSoundNodeRelativePosition',
          [F('fresh', 'i', choices=[0, 0, 0, 1]), F('data+0', 'i', choices=[0]), *[F(f'data+{n}', 'f', -300, 300, far=False) for n in (4, 8, 12)], F('sound.Owner', 'r:pawn'),
           *[F(f'pawn.Rotation+{n}', 'i', -65536, 65536) for n in (0, 4, 8)], *[F(f'sound.CurrentLocation+{n}', 'f', -5000, 5000, far=False) for n in (0, 4, 8)],
           *[F(f'eyes+{n}', 'f', -5000, 5000, far=False) for n in (0, 4, 8)], *[F(f'eyes+{n}', 'i', -65536, 65536) for n in (12, 16, 20)],
           *[F(f'self.RelativePos+{n}', 'f', -500, 500, far=False) for n in (0, 4, 8)], F('self.bCalculateOnce', 'b'), F('self.bRelativeToCamera', 'b')],
          [(f'sound.CurrentLocation+{n}', 'f') for n in (0, 4, 8)] + [(f'data+{n}', 'f') for n in (4, 8, 12)], words=4, objects={'pawn': 'TdPlayerPawn'}, blocks={'eyes': 24}, readable=['eyes'],
          stubs={0x1227E90: Stub('the eyes of the actor', 2, lambda m, this, args: [m.uc.mem_write(args[k], bytes(m.uc.mem_read(m.spans_by_label['eyes'] + 12 * k, 12))) for k in (0, 1)] and 0)},
          tables=anim.SINES, code=[(0x4A0D70, 0x4A0EF1)], ours='src/core/sound_nodes.cpp:SoundPlace::place', title='UTdSoundNodeRelativePosition::ParseNodes',
          near={**{f'data+{n}': 5e-4 for n in (4, 8, 12)}, **{f'sound.CurrentLocation+{n}': 1e-3 for n in (0, 4, 8)}}, note='ours takes the sine of a float for the table of the engine')

GROUP = {0x0C: (0, 1.5), 0x10: (0, 1), 0x14: (.4, 1), 0x18: (.2, 1), 0x1C: (0, 1), 0x20: (0, 1), 0x28: (0, 3), 0x2C: (0, 1), 0x30: (0, 1.5), 0x38: (0, 1), 0x3C: (-3, 3), 0x44: (-3, 3)}
THREE = range(3)


def group_words(*at):
    return [F(f'groups+{0x48 * n + a}', 'f', *GROUP[a], far=False) for n in THREE for a in at]


def group_out(*at):
    return [(f'groups+{0x48 * n + a}', 'f') for n in THREE for a in at]


GROUPS = dict(blocks={'mixer': 16, 'groups': 0x48 * 3}, lists={'mixer+4': ('groups', 3)}, readable=['groups', 'mixer'])


def goals(v, r):
    # Half of the levels have arrived. The pitch of a group never moves.
    for n in THREE:
        at = 0x48 * n
        v[f'groups+{at + 0x34}'] = v[f'groups+{at + 0x14}']
        for now, goal in ((0x0C, 0x30), (0x1C, 0x38)):
            if r.random() < .5:
                v[f'groups+{at + goal}'] = v[f'groups+{at + now}']


case('mix_tick', 0x11C8620, 0x11C8673, 'src/core/sound_nodes.cpp:SoundMixGroups::tick', {'info': 'WorldInfo'},
     group_words(*GROUP) + [F(f'groups+{0x48 * n + 0x34}', 'f', .4, 1, far=False) for n in THREE] + [F(f'groups+{0x48 * n + a}', 'i', choices=[0, 1]) for n in THREE for a in (8, 0x24)] + [F('seconds', 'f', 0, .5, far=False), F('info.TimeDilation', 'f', .05, 1, far=False)],
     group_out(*GROUP) + [(f'groups+{0x48 * n + 0x24}', 'i') for n in THREE], this='mixer', args=['seconds'], host_args=[], shape=goals, stubs={0xB822C0: KEPT[0xB822C0]}, globals={0x1FFBCA4: 0x0F000200},
     code=[(0x11C8490, 0x11C8613)], title='the mix groups of the sound device, each tick', **GROUPS)
for name, pc, end, at in (('mix_fade', 0x11C8680, 0x11C86FC, (0x0C, 0x30, 0x3C)), ('mix_fade_high', 0x11C87B0, 0x11C882C, (0x1C, 0x38, 0x44))):
    case(name, pc, end, 'src/core/sound_nodes.cpp:SoundMixGroups::fade', {'info': 'WorldInfo'}, group_words(*at) + [F('group', 'i', choices=[0, 1, 2]), F('level', 'f', 0, 1, far=False), F('seconds', 'f', choices=[0, bits(.6), bits(1.7)])],
         group_out(*at), this='mixer', args=['group', 'level', 'seconds', 0], host_args=[], host='mix_fade', title='a mix group goes to a level', **GROUPS)


# The names 100 to 102 are the three groups, the others are none.
def named(v, r):
    for n in THREE:
        v[f'groups+{0x48 * n}'] = 100 + n


GROUP_NAMES = [F(f'groups+{0x48 * n + 4 * k}', 'i', choices=[0]) for n in THREE for k in (0, 1)] + [F(f'names+{8 * n}', 'i', choices=[100, 101, 102, 105]) for n in range(2)] + [F(f'names+{8 * n + 4}', 'i', choices=[0]) for n in range(2)]
DEVICE = dict(blocks={**GROUPS['blocks'], 'device': 0x168, 'engine': 0x2C0, 'client': 4, 'table': 0x130, 'names': 16, 'ids': 32}, readable=['groups', 'mixer', 'device', 'engine', 'client', 'table', 'names', 'ids'],
              refs={f'device+{0x160}': 'mixer', f'engine+{0x2B8}': 'client', 'client+0': 'table'})
DEVICE_IN = [F('mixer+0', 'i', choices=[0x1C1EBB0]), F(f'table+{0x12C}', 'i', choices=[0xAFD410])]
DEVICE_STUB = {0xAFD410: Stub('the sound device', 0, lambda m, *a: m.spans_by_label['device'])}
DEVICE_GLOBAL = {0x1FF8B20: lambda m: m.spans_by_label['engine']}


def two_numbers(m, *a):  # the first call of the function: the node has two saved numbers again
    m.uc.mem_write(m.objects['self'] + 0x60, struct.pack('<i', 2))
    return 0


def one_more(m, this, args):
    num = m.log['numbers'] = m.log.get('numbers', 2) + 1
    m.uc.mem_write(this + 4, struct.pack('<i', num))
    return num - 1


node_case('mix_node', 0x12292A0, 0x1229436, 'TdSoundNodeMixGroup', HEARD + DEVICE_IN + GROUP_NAMES + group_words(0x0C, 0x10, 0x14, 0x18, 0x1C, 0x20) + [F(f'ids+{4 * n}', 'i', 0, 2, far=False) for n in range(2)]
          + [F(f'self.b{k}', 'b', choices=[1]) for k in ('ModulateVolume', 'ModulatePitch', 'ModulateLowPass', 'FirstRun')] + [F('sound.CurrentHighFrequencyGain', 'f', 0, 1, far=False)],
          SOUND + [('sound.CurrentHighFrequencyGain', 'f')], args=('&device', 0, 0, '&sound', 0), blocks=DEVICE['blocks'], readable=DEVICE['readable'], refs=DEVICE['refs'], lists={**GROUPS['lists'], 'self.MixGroups': ('names', 2), 'self.MixGroupIDs': ('ids', 2)},
          stubs={**DEVICE_STUB, 0x40ADC0: Stub('one more number', 3, one_more), 0x410D50: Stub('a cast', 0, two_numbers)}, globals=DEVICE_GLOBAL, code=[(0x11C8850, 0x11C8881), (0x11C8700, 0x11C8717), (0x11C8790, 0x11C87A7), (0x11C8830, 0x11C8847)], shape=named, scratch={'ids': 32},
          ignored={'self.bFirstRun': 'ours adds the names when the cue is read', **{f'self.MixGroupIDs+{n}': 'the same' for n in (0, 4, 8)}}, title='UTdSoundNodeMixGroup::ParseNodes')


def list_of_groups(m, this, args):
    # A copy of an array for a call by value: our bench gives the same place.
    m.uc.mem_write(this, bytes(m.uc.mem_read(args[0], 12)))
    return this


def one_group(m, this, args):
    data, num, room = struct.unpack('<3i', m.uc.mem_read(this, 12))
    m.uc.mem_write(this, struct.pack('<3i', m.spans_by_label['ids'], num + 1, 8))
    return num


node_case('mix_duck', 0x122B2A0, 0x122B7C8, 'TdSoundNodeDuckTrigger', [F('fresh', 'i', choices=[1]), *DEVICE_IN, *GROUP_NAMES, *group_words(0x28, 0x2C), *[F(f'groups+{0x48 * n + 0x24}', 'i', choices=[0, 1]) for n in THREE],
          F('self.DuckLevel', 'f', 0, 1.2, far=False), F('self.DuckDuration', 'f', 0, 3, far=False), F('self.bAttenuate', 'b', choices=[0]), F('self.bInvertMixGroupSelection', 'b')],
          group_out(0x28, 0x2C) + [(f'groups+{0x48 * n + 0x24}', 'i') for n in THREE], args=('&device', 0, 0, '&sound', 0), blocks=DEVICE['blocks'], readable=DEVICE['readable'], refs=DEVICE['refs'], lists={**GROUPS['lists'], 'self.MixGroups': ('names', 2)},
          stubs={**DEVICE_STUB, 0x40ADC0: Stub('room, or one more number', 3, lambda m, this, args: one_group(m, this, args) if args[0] == 1 and args[1] == 4 else 0), 0x4BBAD0: Stub('copy of an array', 1, list_of_groups), 0x404320: ROOM[0x404320], 0x404330: Stub('give back', 3, lambda *a: 0)},
          globals={**DEVICE_GLOBAL, **ALLOCATOR['globals']}, tables=ALLOCATOR['tables'], shape=named, scratch={'ids': 32}, code=[(0x11C8850, 0x11C8881), (0x11C8890, 0x11C88E1), (0x11C8930, 0x11C89E7), (0x11C89F0, 0x11C8AA5)],
          ours='src/core/sound_nodes.cpp:SoundMixGroups::duck', note='bAttenuate is false in every node of the packages', title='UTdSoundNodeDuckTrigger::ParseNodes')


def radius(m, this, args):
    return real(m.log['values']['farthest' if this == m.objects['self'] + 0x6C else 'nearest'])


def ordered(v, r):
    if real(v['farthest']) < real(v['nearest']):
        v['farthest'], v['nearest'] = v['nearest'], v['farthest']


node_case('sound_far', 0x122AE80, 0x122B114, 'TdSoundNodeAttenuation', [HEARD[0], F('fresh', 'i', choices=[1]), F('nearest', 'f', 0, 400, far=False), F('farthest', 'f', 0, 4000, far=False), F('sound.bAllowSpatialization', 'b', choices=[1]),
          F('self.bAttenuate', 'b', choices=[1, 1, 0]), F('self.bDelay', 'b', choices=[0]), F('self.bSpatialize', 'b'), F('sound.CurrentUseSpatialization', 'i', choices=[0]), *[F(f'{o}+{n}', 'f', -2000, 2000, far=False) for o, at in (('sound.CurrentLocation', 0), ('listener', 4)) for n in (at, at + 4, at + 8)]],
          [SOUND[0]], words=6, refs={'sound.Listener': 'listener'}, blocks={'listener': 64}, shape=ordered, stubs={0xB7D8C0: KEPT[0xB7CF10], 0xB83190: Stub('the time', 0, lambda *a: 5., 'f'), 0x1169EB0: Stub('a radius', 2, radius, 'f'), 0xB7DD60: Stub('the usual attenuation', 5, lambda *a: 0)},
          ignored={'sound.CurrentUseSpatialization': 'as in the usual attenuation'}, note='bDelay is false in every node of the packages', ours='src/core/sound_nodes.cpp:sound_start_level', title='UTdSoundNodeAttenuation::ParseNodes')


def played(m, this, args):
    m.log['child'] = 1 if this == m.objects['room'] else 2
    return 0


node_case('sound_side', 0x122B7D0, 0x122B8EF, 'TdSoundNodeInsideOutside', [F('fresh', 'i', choices=[1]), F('found', 'i', choices=[0, 1, 1, 1]), F('zone.vType', 'y', 0, 2), F('self.ChildNodes[0]', 'r:room', choices=[1]), F('self.ChildNodes[1]', 'r:street', choices=[1])],
          [('child', 'i')], words=2, objects={'zone': 'TdReverbVolume', 'room': 'SoundNodeWave', 'street': 'SoundNodeWave'}, arrays={'self.ChildNodes': 2},
          stubs={0xC0F170: Stub('the reverb volume of a place', 1, lambda m, *a: m.objects['zone'] if m.log['values']['found'] else 0), 0x1229240: Stub('a cast', 0, lambda m, *a: m.objects['zone']), 0x410D50: Stub('a cast, always first', 0, lambda m, *a: m.log.update(child=0) or 0),
                 0xB77880: Stub('a child plays', 5, played)}, code=[],
          ours='src/core/audio_runtime.cpp:PlanBuilder::build', note='a missing child cannot be asked for: every node of the packages has two', title='UTdSoundNodeInsideOutside::ParseNodes')


# A child is drawn by its weight. The PC keeps the list of the children that have played in the node itself.
def once_each(v, r):
    v['self.NumRandomUsed'] = sum(v[f'spent+{4 * n}'] for n in range(5))


node_case('sound_random', 0xB7EF20, 0xB7F11F, 'SoundNodeRandom',
          [F('fresh', 'i', choices=[1]), F('draw', 'i', 0, 32767), F('self.bRandomizeWithoutReplacement', 'b', choices=[1, 1, 1, 0]), F('self.NumRandomUsed', 'i', choices=[0]), *[F(f'self.Weights[{n}]', 'f', choices=[bits(1.), bits(1.), bits(.5), bits(3.), 0]) for n in range(5)],
           *[F(f'spent+{4 * n}', 'i', choices=[0, 1]) for n in range(5)], *[F(f'self.ChildNodes[{n}]', f'r:wave{n}') for n in range(5)]],
          [('child', 'i'), ('self.NumRandomUsed', 'i'), *[(f'spent+{4 * n}', 'i') for n in range(5)]], words=2, objects={f'wave{n}': 'SoundNodeWave' for n in range(5)},
          arrays={'self.ChildNodes': 5, 'self.Weights': 5}, blocks={'spent': 20}, lists={'self.HasBeenUsed': ('spent', 5)}, readable=['spent'], shape=once_each, globals={RAND_IMPORT: RAND}, code=[(0xB77DF0, 0xB77E42)],
          ignored={'sound.CurrentUseSeamlessLooping': 'the wave plays once, and the loop above starts it again'},
          stubs={RAND: Stub('rand', 0, lambda m, *a: m.log.setdefault('child', 0) or m.log['values']['draw']),
                 0xB77880: Stub('a child plays', 5, lambda m, this, args: m.log.update(child=1 + [m.objects[f'wave{n}'] for n in range(5)].index(this)) or 0)},
          ours='src/core/sound_nodes.cpp:sound_random_child', note='the number of rand is given', title='USoundNodeRandom::ParseNodes')
node_case('sound_oscillator', 0xB7E2E0, 0xB7E46C, 'SoundNodeOscillator',
          HEARD + [F('data+0', 'i', choices=[0]), F('data+4', 'f', 0, 1, far=False), F('data+8', 'f', 0, 20, far=False), F('data+12', 'f', 0, 6, far=False), F('data+16', 'f', 0, 2, far=False), F('sound.PlaybackTime', 'f', 0, 900, far=False),
                   F('self.bModulateVolume', 'b'), F('self.bModulatePitch', 'b')],
          SOUND, words=5, ours='src/core/sound_nodes.cpp:SoundOscillator::at', note='the four numbers are given: they are drawn when the sound starts', title='USoundNodeOscillator::ParseNodes')


def rising(v, r):
    for a, b in ((4, 8), (12, 16)):
        lo, hi = sorted((v[f'data+{a}'], v[f'data+{b}']), key=real)
        v[f'data+{a}'], v[f'data+{b}'] = lo, hi


node_case('sound_attenuation', 0xB7DD60, 0xB7E12B, 'SoundNodeAttenuation',
          [HEARD[0], F('sound.CurrentHighFrequencyGain', 'f', 0, 1, far=False), F('data+0', 'i', choices=[0]), *[F(f'data+{n}', 'f', 0, hi, far=False) for n, hi in ((4, 1500), (8, 6000), (12, 1500), (16, 6000))],
           F('sound.bAllowSpatialization', 'b', choices=[1, 1, 1, 0]), F('sound.CurrentUseSpatialization', 'i', choices=[0]), F('self.bAttenuate', 'b', choices=[1, 1, 0]), F('self.bSpatialize', 'b'), F('self.bAttenuateWithLowPassFilter', 'b', choices=[1, 1, 0]),
           F('self.DistanceModel', 'y', 0, 4), F('self.dBAttenuationAtMax', 'f', -90, 0, far=False),
           *[F(f'{o}+{n}', 'f', -2500, 2500, far=False) for o, at in (('sound.CurrentLocation', 0), ('listener', 4)) for n in (at, at + 4, at + 8)]],
          [SOUND[0], ('sound.CurrentHighFrequencyGain', 'f')], words=5, refs={'sound.Listener': 'listener'}, blocks={'listener': 64}, shape=rising, stubs={0x1311720: Stub('pow', 0, lambda x, y: math.pow(x, y), 'x87')},
          ignored={'sound.CurrentUseSpatialization': 'the leaf of the plan has it'}, ours='src/core/sound_nodes.cpp:SoundFalloff', note='the four radii are given: they are drawn when the sound starts', title='USoundNodeAttenuation::ParseNodes')
