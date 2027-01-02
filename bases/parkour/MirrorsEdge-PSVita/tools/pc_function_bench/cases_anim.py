"""The nodes of the animation trees. Addresses, field names and thresholds only."""
import math
import struct
from bench import Case, F, bits, real
from pcfn import BenchFailure, Stub

CASES = []
CHILD = 'Engine.AnimNodeBlendBase.AnimBlendChild'
KINDS = {0x11F3660: 'TdBotPawn', 0x11C3390: 'TdPawn', 0x1211470: 'TdPawn', 0x410D50: 'PlayerController'}


def case(*a, **k):
    CASES.append(Case(*a, **k))


def stack(m, n=0):
    from unicorn import x86_const as ux
    return struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4 + 4 * n, 4))[0]


def cast(yes=lambda m: 1):
    """Cast<T>(object): the object or nothing. The caller takes the argument from the stack."""
    return Stub('cast', 0, lambda m, this, args: stack(m) if stack(m) and yes(m) else 0)


BOT, PAWN, PLAYER = cast(), cast(), cast()
CASTS = {0x11F3660: BOT, 0x11C3390: PAWN}


def choice(name, pc, end, cls, objects, inputs, refs, code=(), stubs=None, title='', children=5, mapping=4, states=6,
           arrays_too=None, **k):
    """A node that chooses its child by a state of the pawn: UTdAnimNodeState::GetActiveState with the GetState of the class."""
    arrays = {'self.Children': children, **(arrays_too or {})}
    if mapping:
        arrays['self.StateMapping'] = mapping
        inputs = inputs + [F(f'self.StateMapping[{n}]', 'i', 0, states, far=False) for n in range(mapping)]
        k.setdefault('ignored', {'self.SavedEnum': 'ours passes the state on in the same call'})
    case(name, pc, end, 'src/core/animtree.cpp:2797', {'self': cls, 'pawn': 'TdBotPawn', **objects}, inputs, [('ret', 'i')],
         host=k.pop('host', 'child'), title=title, ret='i', refs={'self.TdPawnOwner': 'pawn', **refs}, arrays=arrays, elements={'self.Children': CHILD},
         code=list(code), stubs=stubs or {}, **k)


ACTIVE = (0x1210960, 0x12109C5)  # UTdAnimNodeState::GetActiveState


def state(name, cls, code, objects=None, inputs=(), refs=None, stubs=None, title='', **k):
    choice(name, *ACTIVE, cls, objects or {}, list(inputs), refs or {}, code, stubs, f'UTdAnimNodeState::GetActiveState with {title}', **k)


state('wall_state', 'TdAnimNodeAgainstWallState', [(0x120E450, 0x120E465)], inputs=[F('pawn.AgainstWallState', 'y', 0, 7)],
      title='UTdAnimNodeAgainstWallState::GetState')
state('walking_node', 'TdAnimNodeWalkingState', [(0x120E470, 0x120E485)], inputs=[F('pawn.CurrentWalkingState', 'y', 0, 7)],
      title='UTdAnimNodeWalkingState::GetState')
state('weapon_state', 'TdAnimNodeWeaponState', [(0x120E490, 0x120E4A5)], inputs=[F('pawn.WeaponAnimState', 'y', 0, 7)],
      title='UTdAnimNodeWeaponState::GetState')
state('weapon_type', 'TdAnimNodeWeaponTypeState', [(0x120E4B0, 0x120E4C6), (0x12B0900, 0x12B0914)], {'weapon': 'TdWeapon'},
      [F('pawn.MyWeapon', 'r:weapon'), F('weapon.WeaponType', 'y', 0, 7)], title='UTdAnimNodeWeaponTypeState::GetState')
MIND = {'anim': 'TdAIAnimationController'}
state('ai_animation', 'TdAnimNodeAiAnimationState', [(0x1210E50, 0x1210E80), (0x120CF60, 0x120CF70)], MIND,
      [F('pawn.myAnimationController', 'r:anim'), F('anim.AnimationState', 'y', 0, 7)], stubs=CASTS, title='UTdAnimNodeAiAnimationState::GetState')
state('cover_direction_node', 'TdAnimNodeCoverDirection', [(0x1210ED0, 0x1210F00), (0x120CFE0, 0x120CFF0)], MIND,
      [F('pawn.myAnimationController', 'r:anim'), F('anim.CoverDirection', 'y', 0, 7)], stubs=CASTS, title='UTdAnimNodeCoverDirection::GetState')
state('cover_state', 'TdAnimNodeCoverState', [(0x1210F00, 0x1210F46), (0x120CFD0, 0x120CFE0)], {**MIND, 'ai': 'TdAIController'},
      [F('pawn.myAnimationController', 'r:anim'), F('pawn.myController', 'r:ai'), F('ai.IsInCover', 'b'), F('anim.CoverState', 'y', 0, 7)],
      stubs=CASTS, title='UTdAnimNodeCoverState::GetState')
state('cover_type', 'TdAnimNodeCoverType', [(0x1210F50, 0x1210F82)], {'ai': 'TdAIController', 'cover': 'TdCover'},
      [F('pawn.myController', 'r:ai'), F('ai.CurrentCover', 'r:cover'), F('cover.CoverType', 'y', 0, 7)],
      stubs=CASTS, title='UTdAnimNodeCoverType::GetState')
choice('movement_state', 0x1210D40, 0x1210DC5, 'TdAnimNodeMovementState', {}, [
    F('self.bUseOldState', 'b'), F('pawn.OldMovementState', 'y', 0, 7), F('pawn.AnimationMovementState', 'y', 0, 7), F('pawn.MovementState', 'y', 0, 7)],
    {}, title='UTdAnimNodeMovementState::GetActiveState')
choice('aim_node_state', 0x1211110, 0x1211188, 'TdAnimNodeAimNodeState', MIND,
       [F('pawn.myAnimationController', 'r:anim'), F('anim.AimState', 'y', 0, 7)], {}, [(0x120CF70, 0x120CF80)], CASTS,
       title='UTdAnimNodeAimNodeState::GetActiveState', ignored={})

# UTdPawn::GetAimMode without a view, or the mode of the move alone. A weapon of type 1 is heavy.
MODES = {f'move{n}': 'TdMove:TdMove_Walking' for n in range(3)}
state('aim_mode', 'TdAnimNodeAimState', [(0x1210E80, 0x1210EC1), (0x12BA920, 0x12BAA50), (0x11F2D70, 0x11F2D76)], {'weapon': 'TdWeapon', **MODES},
      [F('self.bOnlyMoveMode', 'b'), F('pawn.MovementState', 'y', 0, 2), F('pawn.AgainstWallState', 'y', 0, 4), F('pawn.WeaponAnimState', 'y', 0, 4),
       F('pawn.MyWeapon', 'r:weapon'), F('weapon.WeaponType', 'y', 0, 2)] + [F(f'{m}.AimMode', 'y', 0, 4) for m in MODES],
      {f'pawn.Moves[{n}]': f'move{n}' for n in range(3)}, title='UTdAnimNodeAimState::GetState', arrays_too={'pawn.Moves': 3})

# The switches of two children: the first when the state is true.
SWITCH = (0x120E270, 0x120E282)


def switch(name, cls, code, objects=None, inputs=(), title='', stubs_too=None, **k):
    choice(name, *SWITCH, cls, objects or {}, list(inputs), {}, code, {**CASTS, 0x1211470: PAWN, 0x410D50: PLAYER, **(stubs_too or {})},
           f'UTdAnimNodeSwitch::GetActiveState with {title}', children=2, mapping=0, ignored={}, **k)


switch('in_cover', 'TdAnimNodeIsInCoverSwitch', [(0x12111D0, 0x1211212), (0x120CFF0, 0x120CFFC)], MIND,
       [F('pawn.myAnimationController', 'r:anim'), F('anim.bIsInCover', 'b'), F('pawn.bDyingFromCover', 'b')], 'UTdAnimNodeIsInCoverSwitch::GetState')
switch('cinematic', 'TdAnimNodeCinematicSwitch', [(0x1214100, 0x1214136)], {'pc': 'TdPlayerController'},
       [F('pawn.Controller', 'r:pc'), F('pc.bCinematicMode', 'b')], 'UTdAnimNodeCinematicSwitch::GetState')


# The nodes that ask for a child in their tick. SetActiveMove(child, force) is answered, and the tick of the base class too.
def set_child(m, this, args):
    m.log['child'] = args[0]
    m.log['force'] = args[1]


TICK = {0x1210020: Stub('SetActiveMove', 2, set_child), 0x12117E0: Stub('tick of the base class', 2, lambda m, this, args: 0)}


def ticked(name, pc, end, cls, objects, inputs, refs, children, title, stubs=None, arrays=None, outputs=(('child', 'i'),), **k):
    case(name, pc, end, k.pop('ours', 'src/core/animtree.cpp:2797'), {'self': cls, 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn', **objects},
         [F('dt', 'f', .001, .1)] + inputs, list(outputs), host=k.pop('host', 'child'), title=title, args=['dt', 'dt'], host_args=[],
         refs={'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn', **refs}, arrays={'self.Children': children, **(arrays or {})},
         elements={'self.Children': CHILD}, stubs={**CASTS, 0x410D50: PLAYER, **TICK, **(stubs or {})}, **k)


ticked('forward_switch', 0x1212DA0, 0x1212DFF, 'TdAnimNodeDirSwitch', {}, [F('pawn.bGoingForward', 'b'), F('self.ActiveChildIndex', 'i', choices=[5]),
        # Only ours looks at the speed. Standing still must not hold back the flag.
        F('pawn.Velocity+0', 'f', choices=[0, bits(-310.5), bits(700.)]), F('pawn.Velocity+4', 'f', choices=[0, bits(12.25)])], {}, 2,
       'UTdAnimNodeDirSwitch::TickAnim with IsGoingForward', code=[(0x1212E00, 0x1212E26)])
BALANCE = {f'pawn.Moves[29]': 'balance'}
ticked('balance_walk', 0x12132B0, 0x1213346, 'TdAnimNodeBalanceWalk', {'balance': 'TdMove_Balance'},
       [F('balance.bIsInDangerMode', 'b'), F('balance.BalanceFactor', 'f', -1, 1)], BALANCE, 4, 'UTdAnimNodeBalanceWalk::TickAnim',
       {0x120E810: cast()}, {'pawn.Moves': 30})
YAWS = dict(edges=[0, 16384, -16384, 32768, -32768])
ticked('climb', 0x1213850, 0x1213943, 'TdAnimNodeClimb', {'climb': 'TdMove_Climb', 'pc': 'TdPlayerController'},
       [F('pawn.Controller', 'r:pc'), F('pc.Rotation+4', 'i', -40000, 40000, **YAWS), F('pawn.Rotation+4', 'i', -40000, 40000, **YAWS),
        F('pawn.RemoteViewYaw', 'i', -40000, 40000, **YAWS), F('climb.StartTurningAngle', 'i', 0, 20000), F('pawn.LadderType', 'y', 0, 2),
        F('pawn.bClimbDownFast', 'b'), F('pawn.bClimbLeftHand', 'b')], {'pawn.Moves[21]': 'climb'}, 8, 'UTdAnimNodeClimb::TickAnim',
       {0x1206AF0: cast()}, {'pawn.Moves': 22})


# One whole tick of a node that has weight: choose the child, start the blend, move it on. The script event of a node that
# gains weight is not part of the function.
BLEND = [(0x1210870, 0x121095B), (0x12117E0, 0x121189E), (0xCEE970, 0xCEEA4D), (0xCEDEF0, 0xCEDF3E), (0xCF13A0, 0xCF147E)]


def blend_shape(states, children, extra=None):
    def shape(v, r):
        n = v['self.ActiveChildIndex'] = r.randrange(children)
        for c in range(children):
            v[f'self.TargetWeight[{c}]'] = bits(float(c == n))
        if not real(v['self.BlendTimeToGo']) > 0:  # a blend that is over has its child at 1
            v['self.BlendTimeToGo'] = 0
            for c in range(children):
                v[f'self.Children[{c}].Weight'] = v[f'self.TargetWeight[{c}]']
        if states:
            v.update(zip([f'self.StateMapping[{c}]' for c in range(children - 1)], r.sample(range(states), children - 1)))
        if extra:
            extra(v, r)
    return shape


def whole(name, pc, end, cls, code, objects, inputs, refs=None, children=4, states=6, stubs=None, title='', ignored=None, arrays=None,
          enums=True, extra=None, times=('BlendWeight', 'BlendOutWeight'), **k):
    kids = range(children)
    blend = [F('self.BlendTimeToGo', 'f', 0, .8), F('self.ActiveChildIndex', 'i', 0, children - 1, far=False)]
    blend += [F(f'self.Children[{c}].Weight', 'f', 0, 1, far=False) for c in kids]
    fixed = [F(f'self.TargetWeight[{c}]', 'f', choices=[0]) for c in kids] + [F(f'self.Children[{c}].Anim', 'r:self', choices=[0]) for c in kids]
    fixed += [F('self.bPlayActiveChild', 'b', choices=[0]), F('self.bRelevant', 'b', choices=[1])]
    enum = [F('self.CurrentUsedEnum', 'i', 0, states - 1, far=False), F('self.PreviousUsedEnum', 'i', 0, states - 1, far=False)] if enums else []
    maps = [F(f'self.StateMapping[{c}]', 'i', 0, states - 1, far=False) for c in range(children - 1)] if enums else []
    lengths = [F(f'self.{t}[{c}]', 'f', 0, .8, far=False) for t in times for c in range(children - 1)]
    speed = [F('pawn.Velocity+0', 'f', -700, 700), F('pawn.Velocity+4', 'f', -700, 700)]
    tables, owner = ('BlendWeight', 'BlendOutWeight'), {}
    if k.pop('scaled', True):  # a class of Td, with its own times and the pawn
        speed.append(F('self.bScaleBlendTimeBySpeed', 'b'))
        owner = {'self.TdPawnOwner': 'pawn'}
    else:
        tables = ()
    outputs = [('self.BlendTimeToGo', 'f'), ('self.ActiveChildIndex', 'i')] + [(f'self.Children[{c}].Weight', 'f') for c in kids]
    outputs += [(f'self.TargetWeight[{c}]', 'f') for c in kids] + ([('self.CurrentUsedEnum', 'i'), ('self.PreviousUsedEnum', 'i')] if enums and not ignored else [])
    outputs += k.pop('more_outputs', [])
    sizes = {'self.Children': children, 'self.TargetWeight': children, **{f'self.{t}': children - 1 for t in tables}}
    if enums:
        sizes['self.StateMapping'] = children - 1
    case(name, pc, end, k.pop('ours', 'src/core/animtree.cpp:3099'), {'self': cls, 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdBotPawn', **objects},
         [F('dt', 'f', .001, .1, far=False)] + blend + fixed + enum + maps + lengths + speed + list(inputs), outputs, host='tick_node', title=title,
         args=['dt', 'dt'], host_args=['dt'], refs={**owner, 'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn', **(refs or {})},
         arrays={**sizes, **(arrays or {})}, elements={'self.Children': CHILD}, code=[*BLEND, *code], stubs={**CASTS, 0x1211470: PAWN, **(stubs or {})},
         globals={0x2020740: 0, **k.pop('more_globals', {})}, ignored=ignored if ignored is not None else {'self.SavedEnum': 'only the choice of the same tick reads it'},
         shape=blend_shape(states if enums else 0, children, extra), **k)


STATE = (0x12130E0, 0x1213142)
whole('walking_tick', *STATE, 'TdAnimNodeWalkingState', [ACTIVE, (0x120E470, 0x120E485), (0x120E240, 0x120E249)], {},
      [F('pawn.CurrentWalkingState', 'y', 0, 6), F('self.bUseCustomBlend', 'b', choices=[0])], title='UTdAnimNodeState::TickAnim')
whole('wall_tick', *STATE, 'TdAnimNodeAgainstWallState', [ACTIVE, (0x120E450, 0x120E465), (0x120E400, 0x120E435)], {},
      [F('pawn.AgainstWallState', 'y', 0, 6), F('self.bUseCustomBlend', 'b'), F('pawn.MovementState', 'y', 0, 12)],
      title='UTdAnimNodeState::TickAnim with UTdAnimNodeAgainstWallState::GetBlendValue')
MOVES = {f'move{n}': 'TdMove:TdMove_Walking' for n in range(6)}
whole('movement_tick', *STATE, 'TdAnimNodeMovementState', [(0x1210D40, 0x1210DC5), (0x1210DD0, 0x1210E42)], MOVES,
      [F('self.bUseCustomBlend', 'b'), F('self.bUseOldState', 'b'), F('pawn.OldMovementState', 'y', 0, 6), F('pawn.AnimationMovementState', 'y', 0, 6),
       F('pawn.MovementState', 'y', 0, 6)] + [F(f'{m}.AnimBlendTime', 'f', 0, .5, far=False) for m in MOVES],
      {f'pawn.Moves[{n}]': f'move{n}' for n in range(6)}, title='UTdAnimNodeState::TickAnim with UTdAnimNodeMovementState::GetBlendValue',
      arrays={'pawn.Moves': 6})
whole('aim_node_tick', *STATE, 'TdAnimNodeAimNodeState', [(0x1211110, 0x1211188), (0x1211190, 0x12111C5), (0x120CF70, 0x120CF90)], MIND,
      [F('self.bUseCustomBlend', 'b'), F('pawn.myAnimationController', 'r:anim'), F('anim.AimState', 'y', 0, 6), F('anim.AimStateBlendValue', 'f', 0, .5, far=False),
       F('self.SavedEnum', 'i', choices=[0])],
      title='UTdAnimNodeState::TickAnim with UTdAnimNodeAimNodeState::GetBlendValue',
      ignored={f'self.{n}UsedEnum': 'nothing reads it in this class' for n in ('Current', 'Previous')})
whole('switch_tick', 0x1213210, 0x12132A8, 'TdAnimNodeIsInCoverSwitch', [SWITCH, (0x12111D0, 0x1211212), (0x120CFF0, 0x120CFFC), (0x1210020, 0x12100AA)], MIND,
      [F('pawn.myAnimationController', 'r:anim'), F('anim.bIsInCover', 'b'), F('pawn.bDyingFromCover', 'b')], children=2, enums=False,
      stubs={0x11090D0: Stub('find the event StateSwitched', 3, lambda m, this, args: 0), 0x114AB80: Stub('run it', 3, lambda m, this, args: 0)},
      title='UTdAnimNodeSwitch::TickAnim', ignored={}, more_globals={0x2055850: 0, 0x2055854: 0},
      note='the script event StateSwitched is not sent by ours; only TdAnimNodeIsReloadingSwitch gives it a body, and no tree of chapters 0 and 1 has that node')

# The script asks for a child: the hang on a ledge with the feet on the wall or free, and the end of a turn on the spot.
case('set_active_move', 0x1210020, 0x12100AA, 'src/core/animtree.cpp:6556', {'self': 'TdAnimNodeGrabbing', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn'},
     [F('child', 'i', 0, 5, far=False), F('force', 'i', choices=[0, 1]), F('self.ActiveChildIndex', 'i', 0, 5, far=False), F('self.BlendTimeToGo', 'f', 0, .8, far=False),
      F('self.bPlayActiveChild', 'b', choices=[0])] + [F(f'self.{t}[{c}]', 'f', 0, .8, edges=[.2], far=False) for t in ('BlendWeight', 'BlendOutWeight') for c in range(2)] +
     [F(f'self.{k}[{c}]{e}', 'f', 0, 1, far=False) for k, e in (('Children', '.Weight'), ('TargetWeight', '')) for c in range(6)],
     [('ret', 'i'), ('self.BlendTimeToGo', 'f'), ('self.ActiveChildIndex', 'i')] + [(f'self.{k}[{c}]{e}', 'f') for k, e in (('Children', '.Weight'), ('TargetWeight', '')) for c in range(6)],
     ret='i', args=['child', 'force'], refs={'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn'}, arrays={'self.Children': 6, 'self.TargetWeight': 6, 'self.BlendWeight': 2, 'self.BlendOutWeight': 2},
     elements={'self.Children': CHILD}, code=[(0xCF13A0, 0xCF147E)], title='UTdAnimNodeBlendList::SetActiveMove')

# A clip of a move has started in a slot: its root options and the two events that it sends to the pawn.
def start_clip(m, this, args):
    """Gives the length. The class of the clip is empty like the answer for AnimNodeSequence, so the test of the class says yes."""
    at = m.objects['seq'] + 0x34
    m.allow(at, 4)
    m.uc.mem_write(at, bytes(4))
    return real(m.log['values']['length'])


NOTHING = Stub('the class of a node', 0, lambda *a: 0)
case('clip_options', 0x12BAA50, 0x12BAB2F, 'src/core/me_parkour.cpp:250', {'self': 'TdPlayerPawn', 'slot': 'TdAnimNodeSlot', 'seq': 'TdAnimNodeSequence'},
     [F('self.CustomCameraNode', 'r:slot'), F('self.CustomWeaponNode1p', 'r:slot'), F('seq.bDeltaCameraAnimation', 'b', choices=[0]), F('length', 'f', 0, 4), F('motion', 'i', choices=[0, 1]), F('rotation', 'i', choices=[0, 1]), F('slot.CustomChildIndex', 'i', choices=[1]), F('slot.bIsPlayingCustomAnim', 'b', choices=[1]),
      F('slot.Children[0].Anim', 'i', choices=[0]), F('slot.Children[1].Anim', 'r:seq', choices=[1]), F('seq.bCauseActorCeaseRelevant', 'b'), F('seq.bCauseActorAnimEnd', 'b'), F('zero', 'i', choices=[0])] +
     [F(f'seq.Root{k}Option[{n}]', 'y', 0, 2) for k in ('Bone', 'Rotation') for n in range(3)],
     [('ret', 'i'), ('seq.bCauseActorCeaseRelevant', 'b'), ('seq.bCauseActorAnimEnd', 'b'), ('slot.bIsPlayingCustomAnim', 'b')] + [(f'seq.Root{k}Option[{n}]', 'y') for k in ('Bone', 'Rotation') for n in range(3)],
     ret='i', args=['&slot'] + ['zero'] * 7 + ['motion', 'rotation'], arrays={'slot.Children': 2}, elements={'slot.Children': CHILD},
     code=[(0xCF3270, 0xCF3293), (0xCF32A0, 0xCF32E4), (0x120DED0, 0x120DEF2), (0xCF31B0, 0xCF326C), (0x121F600, 0x121F634)],
     stubs={0xCF67A0: Stub('start the clip in the slot', 7, start_clip, 'f'), 0xCF0580: cast(), 0x121D480: cast(), 0xD05FF0: NOTHING, 0xD02660: NOTHING},
     scratch={0x1FFCE74: 4}, globals={0x1FFCE74: 0}, ignored={'seq.bDeltaCameraAnimation': 'set by the change of the view that follows her clips, me/arms-follow-view'}, title='ATdPawn::PlayCustomAnim in one slot')


# The sequences.
SPEEDS = [F('self.ScalePlayRateBySpeed', 'b'), F('self.InversePlayRate', 'b'), F('self.ScalePlayRateType', 'y', 0, 5), F('self.BaseSpeed', 'f', 0, 700),
          F('self.ScaleByValue', 'f', .5, 2), F('self.RateMin', 'f', 0, 1), F('self.RateMax', 'f', .5, 4), F('pawn.bGoingForward', 'b'),
          F('pawn.Velocity+0', 'f', -700, 700), F('pawn.Velocity+4', 'f', -700, 700), F('pawn.Velocity+8', 'f', -1000, 500), F('pawn.AverageSpeed', 'f', 0, 700)]
RATE = [(0x1210200, 0x121038A)]
case('scale_play_rate', *RATE[0], 'src/core/animtree.cpp:3824', {'self': 'TdAnimNodeSequence', 'pawn': 'TdBotPawn'},
     [F('self.TdPawnOwner', 'r:pawn')] + SPEEDS, [('ret', 'f')], ret='f', title='UTdAnimNodeSequence::ScalePlayRate')


SHARE = [F('self.Child2Weight', 'f', 0, 1), F('self.Child2WeightTarget', 'f', 0, 1), F('self.BlendTimeToGo', 'f', 0, .3, edges=[0]), F('self.Children[0].Weight', 'f', 0, 1), F('self.Children[1].Weight', 'f', 0, 1)]
SHARED = dict(refs={'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn'}, arrays={'self.Children': 2}, elements={'self.Children': CHILD})
WHO = {'self': 'AnimNodeBlend', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn'}
case('share_order', 0xCEE1B0, 0xCEE217, 'src/core/animtree.cpp:set_blend_target', WHO, [F('target', 'f', -.5, 1.5), F('seconds', 'f', -.1, .4, edges=[0]), *SHARE], [(f.key, 'f') for f in SHARE],
     title='UAnimNodeBlend::SetBlendTarget', args=['target', 'seconds'], host_args=[], **SHARED)
case('share_tick', 0xCEE0D0, 0xCEE1A3, 'src/core/animtree.cpp:me_step_blend', WHO, [F('dt', 'f', .001, .1, far=False), *SHARE], [(f.key, 'f') for f in SHARE],
     title='UAnimNodeBlend::TickAnim', args=['dt', 'dt'], host_args=[], stubs={0xCEDEF0: Stub('tick of the base class', 2, lambda m, this, args: 0)}, **SHARED)


def fmod(m, this, args):
    y, x = m.x87(0), m.x87(1)
    return math.fmod(x, y) if y and math.isfinite(x) and y == y else math.nan


def floor(m, this, args):
    return math.floor(struct.unpack('<d', struct.pack('<II', stack(m), stack(m, 1)))[0])


def sequence_shape(v, r):
    length = max(real(v['clip.SequenceLength']), .1)
    v['clip.SequenceLength'] = bits(length)
    if r.random() < .5:  # near an end, or at the marks of a full playback
        v['self.CurrentTime'] = bits(r.choice([0., length, .04, .049, .94, .949]) + r.choice([0., .001, -.001]))
        v['self.bPlaying'] = 1


case('sequence_tick', 0x1220550, 0x122069F, 'src/core/animtree.cpp:3959',
     {'self': 'TdAnimNodeSequence', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdBotPawn', 'clip': 'AnimSequence'},
     [F('dt', 'f', .001, .1, far=False), F('weight', 'f', 0, 1), F('self.NodeTotalWeight', 'f', 0, 1), F('self.CurrentTime', 'f', 0, 3), F('self.AccualCurrentTime', 'f', 0, 3),
      F('self.Rate', 'f', -2, 2), F('clip.SequenceLength', 'f', .1, 3, far=False), F('clip.RateScale', 'f', .5, 2), F('mesh.GlobalAnimRateScale', 'f', .5, 2),
      F('self.bPlaying', 'b'), F('self.bLooping', 'b'), F('self.bForceFullPlayback', 'b'), F('self.bSnapToKeyFrames', 'b'), F('self.bLoopingWithNotify', 'b'),
      F('self.bHasLockedAnimation', 'b'), F('pawn.AnimLockRefCount', 'y', 0, 3), F('self.bCached', 'b', choices=[1]), F('self.bNoNotifies', 'b'), F('self.bRelevant', 'b'),
      F('self.NotifyWeightThreshold', 'f', 0, 1), F('self.SynchGroupName+0', 'i', choices=[0]), F('self.SynchGroupName+4', 'i', choices=[0]),
      F('self.bCauseActorAnimEnd', 'b', choices=[0]), F('self.bForceRefposeWhenNotPlaying', 'b', choices=[0]), F('mesh.bUseRawData', 'b'), F('pawn.Mesh', 'r:mesh')] + SPEEDS,
     [('self.CurrentTime', 'f'), ('self.PreviousTime', 'f'), ('self.AccualCurrentTime', 'f'), ('self.Rate', 'f'), ('self.bPlaying', 'b'), ('self.bHasLockedAnimation', 'b'),
      ('pawn.AnimLockRefCount', 'y')], host='tick_sequence', args=['dt', 'weight'],
     refs={'self.TdPawnOwner': 'pawn', 'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn', 'self.AnimSeq': 'clip'}, arrays={'self.ParentNodes': 0, 'clip.Notifies': 0},
     code=[*RATE, (0xD02850, 0xD028CF), (0x12101B0, 0x12101F8), (0xD02FB0, 0xD031FB), (0xD02990, 0xD02C03), (0x41E0B0, 0x41E0CF), (0x120E040, 0x120E07C), (0xD028D0, 0xD0298D)],
     stubs={0x1311738: Stub('fmod', 0, fmod, '2'), 0x131172C: Stub('floor', 0, floor, 'd')}, globals={0x1F75D30: 0x3D088889}, shape=sequence_shape,
     title='UTdAnimNodeSequence::TickAnim with AdvanceBy, ScalePlayRate and OnAnimEnd', ignored={'self.CachedBoneAtoms+4': 'the pose of the last frame, ours keeps none in the node'})

CLIP = {'self': 'TdAnimNodeSequence', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdBotPawn', 'clip': 'AnimSequence'}
ONE_CLIP = {'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn', 'self.AnimSeq': 'clip'}
case('clip_place', 0xD04500, 0xD045C4, 'src/core/animtree.cpp:me_set_position', CLIP,
     [F('time', 'f', -1, 4, edges=[0.], far=False), F('fire', 'i', 0, 1), F('self.CurrentTime', 'f', 0, 3), F('self.PreviousTime', 'f', 0, 3), F('clip.SequenceLength', 'f', .1, 3, far=False),
      F('self.NodeTotalWeight', 'f', 0, 1), F('self.NotifyWeightThreshold', 'f', 0, 1), F('self.bNoNotifies', 'b'), F('self.bLooping', 'b'), F('self.bCached', 'b', choices=[1])],
     [('self.CurrentTime', 'f'), ('self.PreviousTime', 'f')], args=['time', 'fire'], host_args=[], refs=ONE_CLIP, arrays={'clip.Notifies': 0}, code=[(0xD02990, 0xD02C03)],
     title='UAnimNodeSequence::SetPosition, without marks in the clip', ignored={'self.CachedBoneAtoms+4': 'the pose of the last frame, ours keeps none in the node'})
case('clip_time', 0xD023D0, 0xD02407, 'src/core/animtree.cpp:me_playback_length', CLIP,
     [F('clip.SequenceLength', 'f', .1, 3, far=False), F('clip.RateScale', 'f', .5, 2, edges=[1.]), F('self.Rate', 'f', -2, 2, edges=[0., 1.]), F('mesh.GlobalAnimRateScale', 'f', .5, 2, edges=[1.]),
      F('self.SynchGroupName+0', 'i', choices=[0]), F('self.SynchGroupName+4', 'i', choices=[0])],
     [('ret', 'f')], ret='f', refs=ONE_CLIP, host_args=[], code=[(0xD045D0, 0xD04676)], title='UAnimNodeSequence::GetAnimPlaybackLength with GetGlobalPlayRate, in no group')
case('clip_part', 0xD02C90, 0xD02CE1, 'src/core/animtree.cpp:me_normalized_position', CLIP,
     [F('clip.SequenceLength', 'f', .1, 3, far=False), F('self.CurrentTime', 'f', -.5, 4, edges=[0.])],
     [('ret', 'f')], ret='f', refs=ONE_CLIP, host_args=[], title='UAnimNodeSequence::GetNormalizedPosition')

GROUP = 'self.Groups[0]'
STEP = [f'seq{n}' for n in range(3)]


def in_step(v, r):
    for n in range(3):
        length = v[f'clip{n}.SequenceLength'] = bits(max(real(v[f'clip{n}.SequenceLength']), .1))
        v[f'seq{n}.CurrentTime'] = bits(r.choice([real(length) * r.random(), 0., real(length)]) if r.random() < .9 else real(v[f'seq{n}.CurrentTime']))


case('synch_tick', 0xCF2480, 0xCF26F4, 'src/core/animtree.cpp:me_tick_synch_node',
     {'self': 'AnimNodeSynch', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdBotPawn', **{k: 'TdAnimNodeSequence' for k in STEP}, **{f'clip{n}': 'AnimSequence' for n in range(3)}},
     [F('dt', 'f', .001, .1, far=False), F('weight', 'f', choices=[0x3F800000]), F(f'{GROUP}.MasterNode', 'r:seq0'), F(f'{GROUP}.RateScale', 'f', .5, 2, edges=[1.]),
      F(f'{GROUP}.bFireSlaveNotifies', 'b'), F(f'{GROUP}.bUseSharedMasterControlNode', 'b', choices=[0, 0, 0, 1]), F(f'{GROUP}.SharedMasterRelativePosition', 'f', 0, 1), F(f'{GROUP}.SharedMasterMoveDelta', 'f', 0, .1),
      F('self.bRelevant', 'b'), F('pawn.Mesh', 'r:mesh')] +
     [f for n in range(3) for f in (F(f'seq{n}.NodeTotalWeight', 'f', 0, 1, edges=[0., .99999, 1.], far=False), F(f'seq{n}.CurrentTime', 'f', 0, 3, far=False), F(f'seq{n}.PreviousTime', 'f', 0, 3), F(f'seq{n}.Rate', 'f', -2, 2, edges=[1., 0.], far=False),
                                    F(f'seq{n}.SynchPosOffset', 'f', 0, 1, edges=[0., .5], far=False), F(f'seq{n}.bForceAlwaysSlave', 'b', choices=[0, 0, 1]), F(f'seq{n}.bPlaying', 'b', choices=[1, 1, 1, 0]), F(f'seq{n}.bLooping', 'b', choices=[1, 1, 1, 0]),
                                    F(f'seq{n}.bNoNotifies', 'b', choices=[1]), F(f'seq{n}.bLoopingWithNotify', 'b', choices=[0]), F(f'seq{n}.NotifyWeightThreshold', 'f', 0, 1), F(f'seq{n}.bCauseActorAnimEnd', 'b', choices=[0]), F(f'seq{n}.bForceRefposeWhenNotPlaying', 'b', choices=[0]), F(f'seq{n}.bHasLockedAnimation', 'b', choices=[0]), F(f'seq{n}.bCached', 'b', choices=[1]),
                                    F(f'seq{n}.SynchGroupName+0', 'i', choices=[0]), F(f'seq{n}.SynchGroupName+4', 'i', choices=[0]), F(f'clip{n}.SequenceLength', 'f', .1, 3, far=False), F(f'clip{n}.RateScale', 'f', .5, 2, edges=[1.], far=False))],
     [(f'{GROUP}.MasterNode', 'r'), (f'{GROUP}.SharedMasterRelativePosition', 'f'), (f'{GROUP}.SharedMasterMoveDelta', 'f')] + [(f'seq{n}.{k}', t) for n in range(3) for k, t in (('CurrentTime', 'f'), ('PreviousTime', 'f'), ('bPlaying', 'b'))],
     host='tick_synch', args=['dt', 'weight'], host_args=[], shape=in_step, blocks={'members': 12}, readable=['members'], arrays={'self.Children': 0, 'self.Groups': (1, 'Engine.AnimNodeSynch.SynchGroup'), **{f'clip{n}.Notifies': 0 for n in range(3)}, **{f'seq{n}.ParentNodes': 0 for n in range(3)}},
     lists={f'{GROUP}.SeqNodes': ('members', 3)}, refs={'mesh.Owner': 'pawn', **{f'members+{4 * n}': f'seq{n}' for n in range(3)}, **{f'seq{n}.SkelComponent': 'mesh' for n in range(3)}, **{f'seq{n}.TdPawnOwner': 'pawn' for n in range(3)}, **{f'seq{n}.AnimSeq': f'clip{n}' for n in range(3)}},
     code=[(0xCEDEF0, 0xCEDF3E), (0xCEFA60, 0xCEFAD4), (0xCEED00, 0xCEEDAD), (0x12101B0, 0x12101F8), (0xD02FB0, 0xD031FB), (0xD02990, 0xD02C03), (0x41E0B0, 0x41E0CF), (0x120E040, 0x120E07C), (0xD028D0, 0xD0298D)],
     stubs={0x1311738: Stub('fmod', 0, fmod, '2'), 0x131172C: Stub('floor', 0, floor, 'd')}, globals={0x1F75D30: 0x3D088889, 0x2020740: 0},
     title='UAnimNodeSynch::TickAnim with its master, the relative place and AdvanceBy of each clip', ignored={f'seq{n}.CachedBoneAtoms+4': 'the pose of the last frame, ours keeps none in the node' for n in range(3)})


# The clips of a tree that play in step: which one leads, which one may fire its marks, and how far each goes.
ROW = 'self.AnimGroups[0]'


def in_group(v, r):
    in_step(v, r)
    level = r.choice([0., .5, 1.])  # often the same weight twice: then the PC keeps the leader of the tick before
    for n in range(3):
        if r.random() < .6:
            v[f'seq{n}.NodeTotalWeight'] = bits(level)
    if r.random() < .7:
        for n in range(3):
            v[f'seq{n}.bForceAlwaysMaster'] = 0


case('group_tick', 0xCF17F0, 0xCF1B57, 'src/core/animtree.cpp:me_tick_anim_groups',
     {'self': 'AnimTree', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdBotPawn', **{k: 'TdAnimNodeSequence' for k in STEP}, **{f'clip{n}': 'AnimSequence' for n in range(3)}},
     [F('dt', 'f', .001, .1, far=False), F(f'{ROW}.SynchMaster', 'r:seq0,seq1', choices=[0, 1, 2]), F(f'{ROW}.NotifyMaster', 'r:seq0,seq1', choices=[0, 1, 2]), F(f'{ROW}.RateScale', 'f', .5, 2, edges=[1.]), F(f'{ROW}.GroupName+0', 'i', choices=[1]), F(f'{ROW}.GroupName+4', 'i', choices=[0]),
      F('mesh.GlobalAnimRateScale', 'f', .5, 2, edges=[1.]), F('mesh.bUseRawData', 'b', choices=[0]), F('pawn.Mesh', 'r:mesh')] +
     [f for n in range(3) for f in (F(f'seq{n}.NodeTotalWeight', 'f', 0, 1, edges=[0., .99999, 1.], far=False), F(f'seq{n}.CurrentTime', 'f', 0, 3, far=False), F(f'seq{n}.PreviousTime', 'f', 0, 3), F(f'seq{n}.Rate', 'f', -2, 2, edges=[1., 0.], far=False),
                                    F(f'seq{n}.SynchPosOffset', 'f', 0, 1, edges=[0., .5], far=False), F(f'seq{n}.bForceAlwaysSlave', 'b', choices=[0, 0, 1]), F(f'seq{n}.bForceAlwaysMaster', 'b', choices=[0, 0, 1]), F(f'seq{n}.bSynchronize', 'b', choices=[1, 1, 1, 0]), F(f'seq{n}.bRelevant', 'b', choices=[1, 1, 0]),
                                    F(f'seq{n}.bPlaying', 'b', choices=[1, 1, 1, 0]), F(f'seq{n}.bLooping', 'b', choices=[1, 1, 1, 0]), F(f'seq{n}.bNoNotifies', 'b'), F(f'seq{n}.bLoopingWithNotify', 'b', choices=[0]), F(f'seq{n}.NotifyWeightThreshold', 'f', 0, 1), F(f'seq{n}.bCauseActorAnimEnd', 'b', choices=[0]),
                                    F(f'seq{n}.bForceRefposeWhenNotPlaying', 'b', choices=[0]), F(f'seq{n}.bHasLockedAnimation', 'b', choices=[0]), F(f'seq{n}.bCached', 'b', choices=[1]), F(f'seq{n}.SynchGroupName+0', 'i', choices=[1]), F(f'seq{n}.SynchGroupName+4', 'i', choices=[0]),
                                    F(f'clip{n}.SequenceLength', 'f', .1, 3, far=False), F(f'clip{n}.RateScale', 'f', .5, 2, edges=[1.], far=False))],
     [(f'{ROW}.SynchMaster', 'r'), (f'{ROW}.NotifyMaster', 'r')] + [(f'seq{n}.{k}', t) for n in range(3) for k, t in (('CurrentTime', 'f'), ('PreviousTime', 'f'), ('bPlaying', 'b'))],
     args=['dt'], host_args=[], shape=in_group, blocks={'members': 12}, readable=['members'], arrays={'self.AnimGroups': (1, 'Engine.AnimTree.AnimGroup'), **{f'clip{n}.Notifies': 0 for n in range(3)}, **{f'seq{n}.ParentNodes': 0 for n in range(3)}},
     lists={f'{ROW}.SeqNodes': ('members', 3)}, refs={'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn', **{f'members+{4 * n}': f'seq{n}' for n in range(3)}, **{f'seq{n}.SkelComponent': 'mesh' for n in range(3)}, **{f'seq{n}.TdPawnOwner': 'pawn' for n in range(3)}, **{f'seq{n}.AnimSeq': f'clip{n}' for n in range(3)}},
     code=[(0xCEEDB0, 0xCEEF47), (0xCEED00, 0xCEEDAD), (0x12101B0, 0x12101F8), (0xD02FB0, 0xD031FB), (0xD02990, 0xD02C03), (0x41E0B0, 0x41E0CF), (0x120E040, 0x120E07C), (0xD028D0, 0xD0298D)],
     stubs={0x1311738: Stub('fmod', 0, fmod, '2'), 0x131172C: Stub('floor', 0, floor, 'd')}, globals={0x1F75D30: 0x3D088889, 0x2020740: 0},
     title='UAnimTree::UpdateAnimGroups with the two leaders of a group', ignored={f'seq{n}.CachedBoneAtoms+4': 'the pose of the last frame, ours keeps none in the node' for n in range(3)})


# Blends that write the weights themselves.
def rand(m, this, args):
    seed = (m.log['values']['seed'] * 214013 + 2531011) & 0xFFFFFFFF
    return seed >> 16 & 32767


RAND, RAND_IMPORT = 0x131173E, 0x1A8B7C8  # the import of rand() leads to a jump of another import, answered here
whole('balance_node', 0x12135C0, 0x121374E, 'TdAnimNodeBalanceBlend', [], {'balance': 'TdMove_Balance'},
      [F('seed', 'i', 0, 2000000000), F('self.RandomLeanTarget', 'f', -1, 1), F('self.RandomLean', 'f', -.5, .5), F('self.BalanceFactor', 'f', -1, 1),
       F('balance.BalanceFactor', 'f', -1, 1)], {'pawn.Moves[29]': 'balance'}, children=3, enums=False, arrays={'pawn.Moves': 30},
      stubs={0x120E810: cast(), RAND: Stub('rand', 0, rand)}, more_globals={RAND_IMPORT: RAND}, ignored={}, ours='src/core/animtree.cpp:2952',
      extra=lambda v, r: v.update({'self.BlendTimeToGo': 0}), more_outputs=[(f'self.{k}', 'f') for k in ('RandomLeanTarget', 'RandomLean', 'BalanceFactor')],
      title='UTdAnimNodeBalanceBlend::TickAnim')


def speed_shape(v, r):
    v['self.LastChannel'] = v['self.ActiveChildIndex']
    for n, x in enumerate(sorted(r.uniform(0, 800) for _ in range(5))):
        v[f'self.Constraints[{n}]'] = bits(x)
    if r.random() < .3:
        v['pawn.AverageSpeed'] = v[f'self.Constraints[{r.randrange(5)}]']


whole('speed_tick', 0xCEEA50, 0xCEEB83, 'TdAnimNodeBlendBySpeed', [(0x1213CE0, 0x1213D24), (0xCEEB90, 0xCEEBF8)], {},
      [F('self.LastChannel', 'i', 0, 3, far=False), F('self.BlendUpTime', 'f', 0, .5, far=False), F('self.BlendDownTime', 'f', 0, .5, far=False),
       F('self.BlendDownPerc', 'f', 0, .5, far=False), F('self.bUseAverageSpeed', 'b'), F('self.bUseAcceleration', 'b', choices=[0]), F('pawn.AverageSpeed', 'f', 0, 800),
       F('pawn.Velocity+8', 'f', -900, 400)] + [F(f'self.Constraints[{n}]', 'f', 0, 800) for n in range(5)], enums=False, children=4, times=(), extra=speed_shape,
      arrays={'self.Constraints': 5}, ignored={'self.Speed': 'nothing else reads it', 'self.LastChannel': 'ours asks the active child'}, scaled=False,
      title='UAnimNodeBlendBySpeed::TickAnim with UTdAnimNodeBlendBySpeed::CalcSpeed')


def plain_speed_shape(v, r):
    speed_shape(v, r)
    v.pop('pawn.AverageSpeed', None)
    if r.random() < .3:  # just at a limit
        v.update({f'pawn.{f}+{4 * k}': (v[f'self.Constraints[{r.randrange(5)}]'] if not k else 0) for f in ('Velocity', 'Acceleration') for k in range(3)})


whole('plain_speed_tick', 0xCEEA50, 0xCEEB83, 'AnimNodeBlendBySpeed', [(0xCEEB90, 0xCEEBF8)], {},
      [F('self.LastChannel', 'i', 0, 3, far=False), F('self.BlendUpTime', 'f', 0, .5, far=False), F('self.BlendDownTime', 'f', 0, .5, far=False),
       F('self.BlendDownPerc', 'f', 0, .5, far=False), F('self.bUseAcceleration', 'b'), F('pawn.Velocity+8', 'f', -900, 400)] + [F(f'pawn.Acceleration+{4 * k}', 'f', -700, 700) for k in range(3)] +
      [F(f'self.Constraints[{n}]', 'f', 0, 800) for n in range(5)], enums=False, children=4, times=(), extra=plain_speed_shape,
      arrays={'self.Constraints': 5}, ignored={'self.Speed': 'nothing else reads it', 'self.LastChannel': 'ours asks the active child'}, scaled=False,
      title='UAnimNodeBlendBySpeed::TickAnim, the class of the engine')

case('lean_tick', 0x12100B0, 0x121014A, 'src/core/animtree.cpp:4301', {'self': 'TdAnimNodeLean', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdBotPawn'},
     [F('dt', 'f', .001, .1), F('self.InterpolatedCurveSteepness', 'f', -1, 1), F('pawn.CurveSteepness', 'f', -1, 1), F('pawn.InterpolatedSlope', 'f', -45, 45),
      F('self.CurrentProfileIndex', 'i', choices=[0])], [('self.Aim+0', 'f'), ('self.Aim+4', 'f'), ('self.InterpolatedCurveSteepness', 'f')], host='tick_aim',
     args=['dt', 'dt'], host_args=['dt'], refs={'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn'}, stubs={**CASTS, 0xCEDEF0: Stub('give weight to the children', 2, lambda *a: 0)},
     code=[(0x1171A70, 0x1171B07), (0x120DF80, 0x120DF98)], then=[(0x120DF80, ('&self.Aim+0',))], globals={0x1F75D2C: bits(7.)}, thresholds=(.01,), title='UTdAnimNodeLean::TickAnim')


def aim_case(name, pc, end, cls, inputs, outputs, title, code=(), refs=None, objects=None, stubs=None, **k):
    case(name, pc, end, k.pop('ours', 'src/core/animtree.cpp:4281'), {'self': cls, 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdBotPawn', **(objects or {})},
         [F('dt', 'f', .001, .1, far=False), F('self.CurrentProfileIndex', 'i', choices=[0])] + inputs, outputs, host='tick_aim', host_args=['dt'], args=k.pop('args', ['dt', 'dt']),
         refs={'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn', **(refs or {})}, code=list(code), title=title,
         stubs={**CASTS, 0xCEDEF0: Stub('give weight to the children', 2, lambda *a: 0), **(stubs or {})}, **k)


AIM = [('self.Aim+0', 'f'), ('self.Aim+4', 'f')]
ANGLE = dict(edges=[0, 16384, -16384, 32768, -32768])


def controller(m, this, args):
    """Cast to a class of controller: the one of the policeman is of TdAIController, the one of the player is not."""
    return stack(m) if stack(m) == m.objects['ai'] else 0


CONTROLLED = {0x11F1CE0: Stub('cast', 0, controller), 0xE09AC0: cast()}
LOOK = [F('pawn.Controller', 'r:ai'), F('pawn.Rotation+0', 'i', -2000, 2000), F('pawn.Rotation+4', 'i', -70000, 70000, **ANGLE), F('pawn.RemoteViewPitch', 'y', 0, 255),
        F('ai.AimingRotation+0', 'i', -16384, 16384, **ANGLE), F('ai.AimingRotation+4', 'i', -70000, 70000, **ANGLE)]
LEGS = [F('pawn.LegRotation', 'i', -70000, 70000, **ANGLE), F('pawn.GoBackLegAngleLimitMin', 'i', -16384, 0), F('pawn.GoBackLegAngleLimitMax', 'i', 0, 16384),
        F('pawn.MovementState', 'y', 0, 20)]
DIR = (0x1212E30, 0x1212FAC)
aim_case('dir_bone', *DIR, 'TdAnimNodeDirBone', LOOK + LEGS + [F('self.bUsePitch', 'b'), F('self.bInvertXAxis', 'b', choices=[0])], AIM, 'UTdAnimNodeDirBone::TickAnim, a policeman',
         objects={'ai': 'TdAIController'}, stubs=CONTROLLED)
aim_case('dir_bone_player', *DIR, 'TdAnimNodeDirBone', [F('pawn.Controller', 'r:pc'), F('pc.Rotation+0', 'i', -16384, 16384, **ANGLE)] + LOOK[1:4] + LEGS + [
         F('self.bUsePitch', 'b'), F('self.bInvertXAxis', 'b', choices=[0])], AIM, 'UTdAnimNodeDirBone::TickAnim, the player',
         objects={'pc': 'TdPlayerController'}, stubs={0x11F1CE0: cast(lambda m: 0)})
ROLLS = [F('pawn.Rotation+8', 'i', choices=[0]), F('ai.AimingRotation+8', 'i', choices=[0])]
STATE_OF_AIM = [F('ai.Rotation+0', 'i', -16384, 16384), F('ai.Rotation+4', 'i', -70000, 70000), F('pawn.myAnimationController', 'r:anim'), F('anim.AimState', 'y', 0, 2), F('ai.CurrentCover', 'r:cover')] + [
    F(f'cover.Direction+{4 * n}', 'f', -1, 1) for n in range(3)]
ROTATIONS = [(0x116E670, 0x116E6CE), (0x5FC880, 0x5FC8A5), (0x120CF70, 0x120CF77)]
UNIT = {'near': {k: 7e-5 for k in ('self.Aim+0', 'self.Aim+4', 'self.InterpolationValue')},
        'note': 'the direction of the cover can differ by one unit of angle, see vector_to_rot'}
WHO = {'ai': 'TdAIController', 'anim': 'TdAIAnimationController', 'cover': 'TdCover'}
aim_case('aim_angles', 0x1211E50, 0x121203B, 'TdAnimNodeAimOffset', LOOK + STATE_OF_AIM + ROLLS + [
         F('self.bManualAim', 'b', choices=[0]), F('self.bInterpolateHorizontalAiming', 'b', choices=[0])],
         AIM, 'UTdAnimNodeAimOffset::GetAim, not smoothed', code=ROTATIONS, objects=WHO, stubs=CONTROLLED, args=['&ret'], blocks={'ret': 8},
         ignored={f'ret+{n}': 'the same two numbers' for n in (0, 4)}, ours='src/core/animtree.cpp:4375', **UNIT)
aim_case('aim_follow', 0x1212040, 0x12121ED, 'TdAnimNodeAimOffset', LOOK + STATE_OF_AIM + [F('self.bInterpolateHorizontalAiming', 'b', choices=[1]), F('self.bAimSourceIsLegRotation', 'b'),
         F('pawn.LegRotation', 'i', -70000, 70000, **ANGLE), F('self.bManualAim', 'b', choices=[0]), F('only_wanted', 'i', choices=[1])] + ROLLS,
         [('self.WantedAiming+0', 'f')], 'UTdAnimNodeAimOffset::TickAnim, the wanted angle', code=ROTATIONS, objects=WHO, stubs=CONTROLLED,
         ignored={'self.DeltaTime': 'ours moves the angle in the same call'}, ours='src/core/animtree.cpp:4348', near={'self.WantedAiming+0': 7e-5}, note=UNIT['note'])
LAND = [F('self.Landed', 'f', 0, 1, far=False), F('self.IsLanding', 'b'), F('self.LandTimer', 'f', 0, 1.3, far=False)] + [
    F(f'self.{k}', 'f', choices=[bits(a), bits(b)]) for k, a, b in (('LandInto', .1, .3), ('LandOut', .4, .5), ('LandOverlap', .6, .3), ('OverlapSize', .12, .2))]
aim_case('land', 0x1213A50, 0x1213BBF, 'TdAnimNodeLandOffset', LAND, [('self.Aim+4', 'f'), ('self.Landed', 'f'), ('self.IsLanding', 'b'), ('self.LandTimer', 'f')],
         'UTdAnimNodeLandOffset::TickAnim', near={'self.Aim+4': 3e-7}, note='ours takes the sine of a float', ours='src/core/animtree.cpp:4360')


# The controls of the bones: one tick each, with the strength of the base class. `strength` is the node that can give it.

def control_case(name, pc, end, cls, inputs, outputs, title, objects=None, code=(), refs=None, stubs=None, arrays=None, globals=None, given=True, **k):
    strength = [F('self.ControlStrength', 'f', 0, 1, edges=[1e-5], far=False), F('self.StrengthTarget', 'f', 0, 1, far=False), F('self.BlendTimeToGo', 'f', 0, .3, far=False)]
    node, gives = {}, []
    if given:
        node = {'strength': 'TdAnimNodeSequence'}
        gives = [F('strength.bRelevant', 'b'), F('strength.NodeTotalWeight', 'f', 0, 1.2, far=False)]
    case(name, pc, end, k.pop('ours', 'src/core/animtree.cpp:6106'), {'self': cls, 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn', **node, **(objects or {})},
         [F('dt', 'f', .001, .1, far=False), F('self.bSetStrengthFromAnimNode', 'b', choices=[int(given)]), F('self.bInitializedCachedNodeList', 'b', choices=[1])] + strength + gives + list(inputs),
         [('self.ControlStrength', 'f'), ('self.StrengthTarget', 'f'), ('self.BlendTimeToGo', 'f')] + outputs, host='tick_control', args=['dt', '&mesh'], host_args=['dt'],
         refs={'mesh.Owner': 'pawn', **({'self.CachedNodeList[0]': 'strength', 'mesh.Animations': 'strength'} if given else {}), **(refs or {})},
         arrays={**({'self.CachedNodeList': 1} if given else {}), **(arrays or {})}, code=[(0xD132A0, 0xD134B1), (0xD10650, 0xD106B5), *code],
         stubs={**CASTS, 0x84D560: cast(), **(stubs or {})}, title=title, ignored={'self.SkelComponent': 'the tree knows its mesh', **k.pop('ignored', {})},
         globals={0x1F78AA0: 0x5A5A5A5A, 0x2020740: 0, 0x2027FD8: 1, **(globals or {})}, scratch={0: 4}, **k)


SPEED = [F('self.bScaleByVelocity', 'b'), F('self.MaxVelocity', 'f', 100, 700, far=False), F('self.MinVelocity', 'f', 0, 100, far=False),
         F('pawn.Velocity+0', 'f', -700, 700), F('pawn.Velocity+4', 'f', -700, 700)]
ARMS = [F('pawn.MyWeapon', 'r:weapon'), F('weapon.WeaponType', 'y', 0, 2)]
TURNED = [(f'self.BoneRotation+{n}', 'i') for n in (0, 4, 8)]
SPRING = [F('pawn.Controller', 'r:pc')] + [F(f'pc.Rotation+{n}', 'i', -70000, 70000, **ANGLE) for n in (0, 4, 8)] + [
    F('self.SourceAxis', 'y', 0, 2), F('self.AffectedAxis', 'y', 0, 2), F('self.InterpolateTime', 'f', 0, .5, edges=[.03], far=False), F('self.SpringMultiplier', 'f', -1, 1, far=False),
    F('self.HeavyWeaponModifier', 'f', 0, 2, far=False), F('self.LazyRotation', 'i', -40000, 40000, **ANGLE), F('self.MinAngle', 'i', -4000, 0, far=False), F('self.MaxAngle', 'i', 0, 4000, far=False),
    F('self.bOnlyPositiveInput', 'b'), F('self.bIgnoreSlomo', 'b', choices=[0]), F('self.bApplyTranslation', 'b', choices=[0]), F('self.bApplyRotation', 'b', choices=[1]),
    F('pawn.MovementState', 'y', 0, 2), F('pawn.AgainstWallState', 'y', 0, 4), F('pawn.WeaponAnimState', 'y', 0, 4)] + SPEED + ARMS + [F(f'{m}.AimMode', 'y', 0, 4) for m in MODES]
CODE = [(0x1222750, 0x12227A2), (0x40A2E0, 0x40A303), (0xEEDC10, 0xEEDC30), (0x12B0900, 0x12B0914), (0x12BA920, 0x12BAA50), (0x11F2D70, 0x11F2D76), (0x120CFB0, 0x120CFCF)]
SPRING_OUT = TURNED + [('self.bApplyRotation', 'b'), ('self.LazyRotation', 'i')]
MOVES = {f'pawn.Moves[{n}]': f'move{n}' for n in range(3)}
for given in (False, True):
    control_case('spring' + '_of_node' * given, 0x1223210, 0x122355C, 'TdSkelControlLazySpring', SPRING, SPRING_OUT, 'UTdSkelControlLazySpring::TickSkelControl' + ', strength of a node' * given,
                 {'pc': 'TdPlayerController', 'weapon': 'TdWeapon', **MODES}, CODE, MOVES, {0x11F3660: cast(lambda m: 0)}, {'pawn.Moves': 3}, given=given)
control_case('spring_of_guard', 0x1223210, 0x122355C, 'TdSkelControlLazySpring', [F('pawn.myAnimationController', 'r:mind'), F('mind.bUseLazySpring', 'b'), F('pawn.bDisableSkelControlSpring', 'b')] + SPRING, SPRING_OUT,
             'UTdSkelControlLazySpring::TickSkelControl, a policeman', {'pawn': 'TdBotPawn', 'pc': 'TdAIController', 'weapon': 'TdWeapon', 'mind': 'TdAIAnimationController', **MODES}, CODE,
             {**MOVES, 'mind.AiPawn': 'pawn'}, None, {'pawn.Moves': 3}, given=False)
control_case('shake', 0x1223560, 0x1223765, 'TdSkelControlRandom', [F('seed', 'i', 0, 2000000000), F('self.TimeToUpdate', 'f', -.1, 1, far=False), F('self.Frequency', 'f', 0, 1, far=False),
             F('self.TargetInterpolationTime', 'f', 0, 1, far=False), F('self.MinAngle', 'i', -4000, 0, far=False), F('self.MaxAngle', 'i', 0, 4000, far=False),
             F('self.CurrentAngle', 'i', -4000, 4000), F('self.TargetAngle', 'i', -4000, 4000), F('self.LastSign', 'i', -1, 1, far=False), F('self.AffectedAxis', 'y', 0, 2),
             F('self.bAlwaysSwitchSign', 'b'), F('pawn.WeaponAnimState', 'y', 0, 4)] + SPEED + ARMS,
             TURNED + [(f'self.{k}', 'i') for k in ('CurrentAngle', 'TargetAngle', 'LastSign')] + [('self.TimeToUpdate', 'f')], 'UTdSkelControlRandom::TickSkelControl',
             {'weapon': 'TdWeapon'}, [(0x12B0900, 0x12B0914)], stubs={RAND: Stub('rand', 0, rand)}, globals={RAND_IMPORT: RAND})
# The arms of Faith: how much they follow her view, and where they point. The move of a slot is a move of hers; 17 and 63 are quicker.
ARM_MOVES = {f'move{n}': 'TdMove:TdMove_Walking' for n in (0, 1, 2, 17, 63)}
control_case('arm_strength_moves', 0x1222D50, 0x1222E1B, 'TdSkelControlAim1p', [F('self.AimingType', 'y', choices=[2, 3]), F('pawn.MovementState', 'y', choices=[0, 1, 2, 17, 63]), F('pawn.AgainstWallState', 'y', 0, 4),
             F('pawn.WeaponAnimState', 'y', 0, 4), F('pawn.CurrentWalkingState', 'y', 0, 5)] + ARMS + [F(f'{m}.AimMode', 'y', 0, 4) for m in ARM_MOVES], [], 'UTdSkelControlAim1p::TickSkelControl',
             {'weapon': 'TdWeapon', **ARM_MOVES}, [(0x12BA920, 0x12BAA50), (0x11F2D70, 0x11F2D76), (0x12B0900, 0x12B0914)], {f'pawn.Moves[{m[4:]}]': m for m in ARM_MOVES}, {0xF2DFE0: Stub('IsHumanControlled', 0, lambda m, this, args: 1)}, {'pawn.Moves': 64}, given=False)
EFFECTOR = [(f'self.EffectorLocation+{n}', 'f') for n in (0, 4, 8)]
# The eyes of a policeman. No script and no tree of the game changes LookAtAlpha: 1, its target 1, no time to go.
control_case('eye_tick', 0xD13860, 0xD13911, 'TdSkelControlLookAt', [F('self.LookAtAlpha', 'f', choices=[bits(1.)]), F('self.LookAtAlphaTarget', 'f', choices=[bits(1.)]),
             F('self.LookAtAlphaBlendTimeToGo', 'f', choices=[0])], [('self.LookAtAlpha', 'f'), ('self.LookAtAlphaTarget', 'f'), ('self.LookAtAlphaBlendTimeToGo', 'f')],
             'USkelControlLookAt::TickSkelControl', given=False, note='the strength of the look itself is 1 in the whole game, as asked here')
control_case('recoil', 0x1222B60, 0x1222BD6, 'TdSkelControlRecoil', [F('self.RecoverDelay', 'f', -.01, .2, far=False), F('self.EffectorLocation+0', 'f', -1, 12),
             F('self.InterpFactor', 'f', 0, 20), F('self.MinInterpValue', 'f', 0, 1)], EFFECTOR[:1] + [('self.RecoverDelay', 'f')], 'UTdSkelControlRecoil::TickSkelControl')


# The hand on a wall. The matrix of the mesh is the one of the pawn: it stands at a place and looks in a direction.
def wall_shape(v, r):
    yaw = v['pawn.Rotation+4'] = r.randrange(-32768, 32768, 4) & 0xFFFFFFFF  # a step of the table of sines
    yaw = (yaw & 0xFFFF) * math.pi / 32768
    x, y, z = (real(v[f'pawn.Location+{n}']) for n in (0, 4, 8))
    rows = [math.cos(yaw), math.sin(yaw), 0, 0, -math.sin(yaw), math.cos(yaw), 0, 0, 0, 0, 1, 0, x, y, z, 1]
    v.update({f'mesh.LocalToWorld+{4 * n}': bits(a) for n, a in enumerate(rows)})
    for n in (0, 4, 8):
        low, high = sorted(r.uniform(-60, 60) for _ in range(2))
        v[f'self.MinLocation+{n}'], v[f'self.MaxLocation+{n}'] = bits(low), bits(high)
        at = real(v[f'pawn.Location+{n}'])
        for hand in ('Left', 'Right'):
            v[f'pawn.AgainstWall{hand}Hand+{n}'] = bits(at + r.uniform(-60, 60))
        if r.random() < .2:  # it is there already
            v[f'self.EffectorLocation+{n}'] = v[f'self.TargetLocation+{n}']


def inverse(m, this, args):
    import numpy as np
    a = np.array(struct.unpack('<16f', m.uc.mem_read(this, 64))).reshape(4, 4)
    m.uc.mem_write(args[0], struct.pack('<16f', *np.linalg.inv(a).ravel()))
    return args[0]


def vectors(name, lo, hi, **k):
    return [F(f'{name}+{n}', 'f', lo, hi, far=False, **k) for n in (0, 4, 8)]


WALL = [F('self.bLeftHand', 'b')] + sum((vectors(f'self.{k}', -60, 60) for k in ('EffectorLocation', 'TargetLocation', 'MinLocation', 'MaxLocation')), []) + vectors('self.HandOffset', -5, 5) + [
    F('self.EffectorLocationSpace', 'y', 0, 6), F('pawn.Rotation+0', 'i', choices=[0]), F('pawn.Rotation+4', 'i', -32768, 32767), F('pawn.Rotation+8', 'i', choices=[0])] + vectors('pawn.Location', -20000, 20000) + vectors(
    'pawn.AgainstWallLeftHand', -20000, 20000) + vectors('pawn.AgainstWallRightHand', -20000, 20000) + [F(f'mesh.LocalToWorld+{4 * n}', 'f') for n in range(16)]
PLAIN = [F(f'{k}+{n}', 'f', choices=[bits(a)]) for k, a in (('pawn.PrePivot', 0.), ('pawn.DrawScale3D', 1.), ('mesh.Scale3D', 1.), ('mesh.Translation', 0.)) for n in (0, 4, 8)] + [
    F(k, 'f', choices=[bits(1.)]) for k in ('pawn.DrawScale', 'mesh.Scale')] + [F(f'mesh.Rotation+{n}', 'i', choices=[0]) for n in (0, 4, 8)]
WALL_OUT = EFFECTOR + [(f'self.TargetLocation+{n}', 'f') for n in (0, 4, 8)] + [('self.EffectorLocationSpace', 'y')]
for free in (False, True):
    control_case('wall_hand' + '_off' * free, 0x12246B0, 0x12249A7, 'TdSkelControlAgainstWall', [F('pawn.AgainstWallState', 'y', *((0, 0) if free else (0, 4)))] + WALL + PLAIN, WALL_OUT,
                 'UTdSkelControlAgainstWall::TickSkelControl' + ', the hand is not on a wall' * free, code=[(0x1171800, 0x1171960)], shape=wall_shape, globals={0x1F75D2C: bits(7.)},
                 stubs={0x44A940: Stub('inverse of a matrix', 1, inverse)}, **({} if free else {
                     'near': {k: 5e-3 for k, _ in WALL_OUT[:6]}, 'note': 'the place of the wall goes through a matrix on the PC and through rotations here'}))

HAND = [F('self.bCached', 'b', choices=[1]), F('self.bDisable', 'b'), F('pawn.MyWeapon', 'r:weapon'), F('hand.bPropagateSetActive', 'b', choices=[0]),
        F('hand.NextControl', 'r:hand', choices=[0]), F('hand.BlendInTime', 'f', 0, .5, far=False), F('hand.BlendOutTime', 'f', 0, .5, far=False),
        F('hand.ControlStrength', 'f', 0, 1), F('hand.StrengthTarget', 'f', 0, 1), F('hand.BlendTimeToGo', 'f', 0, 1)]
for name, guard, who, more in (('grip', 0, 'TdPlayerPawn', [F('weapon.WeaponType', 'y', 0, 3), F('pawn.WeaponAnimState', 'y', 0, 6)]), ('grip_of_guard', 1, 'TdBotPawn', [F('pawn.bEnableInverseKinematics', 'b')])):
    case(name, 0x12128C0, 0x1212976, 'src/core/animtree.cpp:2190', {'self': 'TdAnimNodeIKEffectorController', 'hand': 'TdSkelControlLimb', 'pawn': who, 'weapon': 'TdWeapon'},
         [F('dt', 'f', .001, .1), F('policeman', 'i', choices=[guard])] + HAND + more, [(f'hand.{k}', 'f') for k in ('ControlStrength', 'StrengthTarget', 'BlendTimeToGo')], host='tick_grip',
         args=['dt', 'dt'], host_args=[], refs={'self.PawnOwner': 'pawn', 'self.LeftHandLocalIKController': 'hand'}, code=[(0xD0FCA0, 0xD0FCF1)],
         stubs={0x11F3660: cast(lambda m, g=guard: g), 0xCEDEF0: Stub('give weight to the children', 2, lambda *a: 0)}, globals={0x2027FD8: 1},
         title='UTdAnimNodeIKEffectorController::TickAnim' + ', a policeman' * guard)


# What a weapon changes in the pose of the hands: each bone turns and moves by a row of a table.
def turn_matrix(q):
    """The matrix that the PC keeps for a rotation, by columns."""
    x, y, z, w = q
    return [1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y), 0, 2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x), 0,
            2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y), 0]


def any_turn(r):
    q = [r.gauss(0, 1) for _ in range(4)]
    n = math.sqrt(sum(a * a for a in q))
    return [a / n for a in q]


def offset_shape(v, r):
    for name in ('atoms', 'turn'):
        for n, a in enumerate(any_turn(r)):
            v[f'{name}+{4 * n}'] = bits(a)
    rows = turn_matrix([real(v[f'turn+{4 * n}']) for n in range(4)]) + [-real(v[f'turn+{16 + 4 * n}']) for n in range(3)] + [1]
    v.update({f'rows+{4 * n}': bits(a) for n, a in enumerate(rows)})


SINES = {0x2028088: struct.pack('<16384f', *(math.sin(i * 2. * math.pi / 16384) for i in range(16384)))}  # as in cases.py
ATOM = [(f'atoms+{4 * n}', 'f') for n in range(7)]
case('pose_offset', 0x12104E0, 0x12106D4, 'src/core/pose_plan.h:178', {'self': 'TdAnimNodePoseOffset', 'mesh': 'TdSkeletalMeshComponent', 'skin': 'SkeletalMesh'},
     [F(k, 'f', -30, 30, far=False) for k, _ in ATOM] + [F(f'turn+{4 * n}', 'f', -30, 30, far=False) for n in range(7)] + [F(f'rows+{4 * n}', 'f') for n in range(16)] + [
         F('bones+0', 'i', choices=[0]), F('self.bDisable', 'b', choices=[0]), F('self.ActivePoseProfile+8', 'i', choices=[1])], ATOM, host='pose_offset',
     args=['&list', '&needed'], host_args=[], refs={'self.SkelComponent': 'mesh', 'mesh.SkeletalMesh': 'skin'}, blocks={'list': 12, 'needed': 12, 'atoms': 32, 'turn': 28, 'rows': 64, 'bones': 4},
     lists={'list': ('atoms', 1), 'self.ActivePoseProfile+12': ('bones', 1), 'self.ActivePoseProfile+24': ('rows', 1)}, shape=offset_shape,
     code=[(0x4814E0, 0x481621), (0xB8E500, 0xB8E56D), (0x4465B0, 0x4466D0), (0x1172090, 0x11720B8), (0x4A0D70, 0x4A0F00), (0x116F1C0, 0x116F400), (0x116F0A0, 0x116F1C0)],
     tables=SINES, turns=['atoms+0'], near={f'atoms+{4 * n}': 4e-4 for n in range(4)}, note='the PC rounds the result to its table of 16384 angles',
     title='UTdAnimNodePoseOffset, the change of a pose by a weapon')


# The step that Faith makes on the spot when she has looked away from her legs.
def step_child(m, this, args):
    set_child(m, this, args)
    m.uc.mem_write(this + m.layout.fields('TdAnimNodeTurn')['ActiveChildIndex'][0], struct.pack('<I', args[0]))


TURN = {'self': 'TdAnimNodeTurn', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn', 'step': 'TdAnimNodeSequence', 'clip': 'AnimSequence'}
IS_CLIP = {0xCF0580: cast()}
STEP = [('step.CurrentTime', 'f'), ('step.PreviousTime', 'f'), ('step.Rate', 'f'), ('step.bPlaying', 'b'), ('step.bLooping', 'b')]
TURNS = {'refs': {'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn', 'pawn.Mesh': 'mesh', 'step.AnimSeq': 'clip', 'self.Children[2].Anim': 'step', 'self.Children[4].Anim': 'step'},
         'arrays': {'self.Children': 5}, 'elements': {'self.Children': CHILD}, 'host': 'tick_turn', 'host_args': []}
def left_shape(v, r):
    if v['left']:  # the script of the node ends the step when the node loses its weight, so the PC starts without one
        v['self.PlayingTurnAnimation'] = 0


case('turn', 0x1214B80, 0x1214CB7, 'src/core/animtree.cpp:4397', TURN,
     [F('dt', 'f', .001, .1, far=False), F('weight', 'f', 0, 1, edges=[.1], far=False), F('finished', 'i', choices=[0]), F('same', 'i', choices=[0]), F('left', 'i', 0, 1, far=False), F('self.PlayingTurnAnimation', 'b'),
      F('self.LegTurnPerSecond', 'f', -40000, 40000, far=False), F('pawn.Rotation+4', 'i', -40000, 40000, **ANGLE), F('pawn.LegRotation', 'i', -40000, 40000, **ANGLE), F('pawn.Controller', 'r:pawn'),
      F('self.ExtendedRegionLimit', 'f', choices=[bits(65.)]), F('self.SafeRegionLimit', 'f', choices=[bits(25.)]), F('self.ActiveChildIndex', 'i', choices=[0]), F('self.TimeStandingStill', 'f', 0, 1),
      F('step.Rate', 'f', choices=[bits(1.)]), F('step.bLooping', 'b', choices=[0]), F('step.bLoopingWithNotify', 'b', choices=[0]), F('step.bForceRefposeWhenNotPlaying', 'b', choices=[0]),
      F('step.bCauseActorAnimPlay', 'b', choices=[0]), F('clip.SequenceLength', 'f', .2, 3, far=False)],
     [('child', 'i'), ('self.PlayingTurnAnimation', 'b'), ('self.LegTurnPerSecond', 'f'), ('pawn.LegRotation', 'i')] + STEP, args=['dt', 'weight'],
     code=[(0x12134E0, 0x121353B), (0x12133D0, 0x12134D4), (0x120E2D0, 0x120E304), (0x120E310, 0x120E331), (0x120DFD0, 0x120E016), (0xD02C10, 0xD02C8C)], stubs={
         **CASTS, **IS_CLIP, 0x11F1CE0: cast(lambda m: 0), 0x1210020: Stub('SetActiveMove', 2, step_child), 0x12117E0: TICK[0x12117E0]},
     ignored={'self.TimeStandingStill': 'only a policeman waits, and none has the node', 'self.ActiveChildIndex': 'compared as the child'}, title='UTdAnimNodeTurn::TickAnim', shape=left_shape, **TURNS)
case('turn_over', 0x1213540, 0x12135B4, 'src/core/animtree.cpp:4431', TURN, [F('dt', 'f', choices=[bits(.01)]), F('finished', 'i', choices=[1]), F('same', 'i', 0, 1, far=False), F('self.ActiveChildIndex', 'i', choices=[0, 2, 4]),
     F('self.PlayingTurnAnimation', 'b'), F('clip_node', 'i', choices=[0])], [('child', 'i'), ('self.PlayingTurnAnimation', 'b')], args=['clip_node', 'dt', 'dt'], stubs={
         **CASTS, 0xCF0580: Stub('cast', 0, lambda m, this, args: 0 if m.log['values']['same'] else m.objects['step']), 0x1210020: Stub('SetActiveMove', 2, set_child),
         0xCEDFE0: Stub('tell the parents', 3, lambda *a: 0)}, title='UTdAnimNodeTurn, the clip of a child is over', **TURNS)
case('base_speed', 0x12103A0, 0x12103EE, 'src/core/me_ai.cpp:663', {'self': 'TdAnimNodeSequence', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdBotPawn'},
     [F('self.ScalePlayRateBySpeed', 'b'), F('self.AnimationType', 'y', 0, 12), F('pawn.AnimationWalkSpeed', 'f', 0, 300), F('pawn.AnimationRunSpeed', 'f', 0, 600), F('self.BaseSpeed', 'f', 0, 500)],
     [('self.BaseSpeed', 'f')], host='native:UpdateBaseSpeed', refs={'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn'}, stubs=CASTS, title='UTdAnimNodeSequence::UpdateBaseSpeed')


# The pull of a hand: the arm and the forearm turn so that the hand is where the control wants it. The matrices of the five
# bones of `limb` in host_anim.cpp are made here from their local places, as the engine makes them.
def rows_of(q, at):
    """The matrix of a place, by rows."""
    m = turn_matrix(q)
    return [m[0], m[4], m[8], 0, m[1], m[5], m[9], 0, m[2], m[6], m[10], 0, *at, 1]


def product(a, b):
    return [sum(a[4 * r + k] * b[4 * k + c] for k in range(4)) for r in range(4) for c in range(4)]


PARENT = (0, 0, 1, 2, 0)


def limb_shape(v, r):
    world = []
    for n in range(5):
        q = [real(bits(a)) for a in any_turn(r)]
        size = (30, 15, 27, 25, 40)[n] * r.uniform(.8, 1.2)
        way = [r.gauss(0, 1) for _ in range(3)]
        length = math.sqrt(sum(a * a for a in way))
        at = [real(bits(a * size / length)) for a in way]
        v.update({f'local+{32 * n + 4 * k}': bits(a) for k, a in enumerate(q + at)})
        own = rows_of(q, at)
        world.append(product(own, world[PARENT[n]]) if n else own)
    v.update({f'bases+{64 * n + 4 * k}': bits(a) for n, m in enumerate(world) for k, a in enumerate(m)})
    # Most hands go to a place within reach of the shoulder. The control names it in the space of `from`.
    reach = r.uniform(5, 60)
    way = any_turn(r)[:3]
    goal = [world[1][12 + k] + way[k] * reach for k in range(3)]
    if v['from'] == 4:
        d = [goal[k] - world[4][12 + k] for k in range(3)]
        goal = [sum(d[k] * world[4][4 * c + k] for k in range(3)) for c in range(3)]
    v.update({f'self.EffectorLocation+{4 * k}': bits(goal[k]) for k in range(3)})
    v['self.EffectorLocationSpace'] = 5 if v['from'] == 4 else 2
    v['self.JointTargetLocationSpace'] = 3 if v['on_arm'] else 0
    if v['from'] != 4:
        v['self.bTakeRotationFromEffectorSpace'] = 0


def space_of(m, this, args):
    """The matrix from the component to a space, for the hand and then for the elbow."""
    import numpy as np
    v = m.log['values']
    n = {2: None, 0: None, 5: 4, 3: 2}[args[2] & 0xFF]
    own = np.eye(4) if n is None else np.linalg.inv(np.array([real(v[f'bases+{64 * n + 4 * k}']) for k in range(16)]).reshape(4, 4))
    m.uc.mem_write(args[0], struct.pack('<16f', *own.ravel()))
    return args[0]


def arm_turn(m, this, args):
    """The rotation of the arm in the component."""
    v = m.log['values']
    q = [real(v[f'local+{4 * k}']) for k in range(4)]
    a = [real(v[f'local+{32 + 4 * k}']) for k in range(4)]
    w = [q[3] * a[0] + q[0] * a[3] + q[1] * a[2] - q[2] * a[1], q[3] * a[1] - q[0] * a[2] + q[1] * a[3] + q[2] * a[0],
         q[3] * a[2] + q[0] * a[1] - q[1] * a[0] + q[2] * a[3], q[3] * a[3] - q[0] * a[0] - q[1] * a[1] - q[2] * a[2]]
    m.uc.mem_write(args[0], struct.pack('<4f', *w))
    return args[0]


LIMB_OUT = [(f'out+{4 * k}', 'f') for k in range(48)]
for keeps in (0, 1):
    case('limb' + '_keeps_roll' * keeps, 0x12229D0, 0x1222B5A, 'src/core/pose_plan.cpp:336', {'self': 'TdSkelControlLimb', 'mesh': 'TdSkeletalMeshComponent', 'skin': 'SkeletalMesh'},
         [F('from', 'i', choices=[4, 0xFFFFFFFF]), F('on_arm', 'i', choices=[0, 1])] + [F(f'local+{32 * n + 4 * k}', 'f', choices=[0]) for n in range(5) for k in range(8)] + [
             F(f'bases+{4 * k}', 'f', choices=[0]) for k in range(80)] + [F(f'bones+{0x48 * n + 0x38}', 'i', choices=[PARENT[n]]) for n in range(5)] + [F(f'bones+{0x48 * n + k}', 'i', choices=[n]) for n in range(5) for k in (0, 4)] +
         vectors('self.EffectorLocation', -60, 60) + vectors('self.JointTargetLocation', -60, 60) + [F('self.EffectorLocationSpace', 'y', 0, 6), F('self.JointTargetLocationSpace', 'y', 0, 6),
             F('self.BoneAxis', 'y', choices=[1]), F('self.JointAxis', 'y', choices=[2]), F('self.bInvertBoneAxis', 'b'), F('self.bInvertJointAxis', 'b'), F('self.bMaintainEffectorRelRot', 'b', choices=[0]),
             F('self.bTakeRotationFromEffectorSpace', 'b'), F('self.bDisableRotationAdjustment', 'b', choices=[keeps]), F('self.bInterpolateLocation', 'b', choices=[0]), F('self.bClampLocation', 'b', choices=[0]),
             F('self.EffectorSpaceBoneName', 'i', choices=[4]), F('self.EffectorSpaceBoneName+4', 'i', choices=[0]), F('self.JointTargetSpaceBoneName', 'i', choices=[2]), F('self.JointTargetSpaceBoneName+4', 'i', choices=[0]), F('hand', 'i', choices=[3])],
         LIMB_OUT, host='limb', args=['hand', '&mesh', '&result'], host_args=[], refs={'mesh.SkeletalMesh': 'skin'}, blocks={'result': 12, 'out': 192, 'local': 160, 'bases': 320, 'bones': 5 * 0x48},
         lists={'result': ('out', 3), 'mesh.SpaceBases': ('bases', 5), 'mesh.LocalAtoms': ('local', 5), 'skin.RefSkeleton': ('bones', 5)}, shape=limb_shape,
         code=[(0xD15120, 0xD1624D), (0x4465B0, 0x4466D0), (0x116E730, 0x116E96F), (0x4250E0, 0x4251C0), (0xD101E0, 0xD10640), (0x4A0D70, 0x4A0F00), (0x4814E0, 0x481621), (0x116F0A0, 0x116F1C0), (0x1172000, 0x1172058)],
         stubs={0xB822C0: Stub('the world info', 0, lambda *a: 0), 0x40ADC0: Stub('make room', 3, lambda *a: 0), 0x44A940: Stub('inverse of a matrix', 1, inverse), 0xD1B6B0: Stub('the matrix of a space', 5, space_of),
                0xD1A900: Stub('the rotation of a bone', 4, arm_turn), 0x1311908: Stub('acos', 0, lambda m, this, args: math.acos(m.x87(0)), '1')},
         globals={0x1FFBCA4: 0}, tables={**SINES, 0x1F734E0: struct.pack('<16f', *(float(k % 5 == 0) for k in range(16)))},
         near={k: 4e-3 if n % 16 > 11 else 1e-3 if keeps else 4e-4 for n, (k, _) in enumerate(LIMB_OUT)}, note='the PC goes through matrices and the angle of the elbow', title='UTdSkelControlLimb::CalculateNewBoneTransforms' + ', the arm keeps its roll' * keeps)


# The ground under a foot. Bone 0 is the root, 1 the hip, 2 the knee, 3 the foot. The ray is answered here, and compared.
def foot_shape(v, r):
    q = any_turn(r)
    at = [r.uniform(-2000, 2000) for _ in range(3)]
    space = [real(bits(a)) for a in rows_of(q, at)]
    v.update({f'world+{4 * k}': bits(a) for k, a in enumerate(space)})
    world = []
    for n, size in enumerate((30, 15, 42, 40)):
        q = [real(bits(a)) for a in any_turn(r)]
        way = [r.gauss(0, 1) for _ in range(3)]
        length = math.sqrt(sum(a * a for a in way)) or 1.
        at = [real(bits(a * size * r.uniform(.8, 1.2) / length)) for a in way]
        v.update({f'local+{32 * n + 4 * k}': bits(a) for k, a in enumerate(q + at)})
        own = rows_of(q, at)
        world.append(product(own, world[n - 1]) if n else own)
    v.update({f'bases+{64 * n + 4 * k}': bits(a) for n, m in enumerate(world) for k, a in enumerate(m)})
    hip, foot = (product(world[n], space)[12:15] for n in (1, 3))
    way = [b - a for a, b in zip(hip, foot)]
    length = math.sqrt(sum(a * a for a in way)) or 1.
    down = max(r.uniform(-60, 20), 8 - length) + real(v['self.FootOffset'])  # at the hip itself the leg has no direction
    v.update({f'place+{4 * k}': bits(foot[k] + way[k] / length * down) for k in range(3)})
    up = [r.gauss(0, .5), r.gauss(0, .5), 1.] if r.random() < .8 else [r.gauss(0, 1) for _ in range(3)]
    length = math.sqrt(sum(a * a for a in up)) or 1.
    v.update({f'normal+{4 * k}': bits(up[k] / length) for k in range(3)})
    if r.random() < .5:  # near where the control had it
        v['self.InterpolatedPosition'] = bits(foot[2] + r.uniform(-.2, .2))


def foot_memory(m):
    m.allow(m.objects['mesh'] + 0x70, 64)
    m.compare(m.objects['self'] + 0xE8, 12)


def foot_world(m):
    m.uc.mem_write(m.objects['mesh'] + 0x70, struct.pack('<16I', *(m.log['values'][f'world+{4 * k}'] for k in range(16))))


def foot_ray(m, this, args):
    for n, at in enumerate(args[:2]):
        for k, a in enumerate(struct.unpack('<3I', m.uc.mem_read(at, 12))):
            m.log[f'ray+{12 * n + 4 * k}'] = a
    for at, name in zip(args[2:], ('place', 'normal')):
        m.uc.mem_write(at, struct.pack('<3I', *(m.log['values'][f'{name}+{4 * k}'] for k in range(3))))
    return m.log['values']['met']


def bone_of_foot(m, this, args):
    """The rotation of a bone in the component, a quaternion."""
    v = m.log['values']
    q = (0., 0., 0., 1.)
    for n in range(2):
        b = [real(v[f'local+{32 * n + 4 * k}']) for k in range(4)]
        q = (q[3] * b[0] + q[0] * b[3] + q[1] * b[2] - q[2] * b[1], q[3] * b[1] - q[0] * b[2] + q[1] * b[3] + q[2] * b[0],
             q[3] * b[2] + q[0] * b[1] - q[1] * b[0] + q[2] * b[3], q[3] * b[3] - q[0] * b[0] - q[1] * b[1] - q[2] * b[2])
    m.uc.mem_write(args[0], struct.pack('<4f', *q))
    return args[0]


def foot_space(m, this, args):
    """The matrix from the component to a space: the world for the foot, then the bone of the knee."""
    import numpy as np
    v = m.log['values']
    if args[2] & 0xFF == 3:
        own = np.linalg.inv(np.array([real(v[f'bases+{128 + 4 * k}']) for k in range(16)]).reshape(4, 4))
    else:
        own = np.array([real(v[f'world+{4 * k}']) for k in range(16)]).reshape(4, 4)
    m.uc.mem_write(args[0], struct.pack('<16f', *own.ravel()))
    return args[0]


FOOT_OUT = [(f'ray+{4 * k}', 'f') for k in range(6)] + [(f'self.EffectorLocation+{4 * k}', 'f') for k in range(3)] + [('self.EffectorLocationSpace', 'y')] + [
    (f'self.{k}', 'b') for k in ('bAdjustFootPlacement', 'bAdjustFootRotation', 'bResetOnActivated')] + [('self.InterpolatedPosition', 'f')] + LIMB_OUT
FOOT_NEAR = {**{f'ray+{4 * k}': 4e-3 for k in range(6)}, **{f'self.EffectorLocation+{4 * k}': 4e-3 for k in range(3)}, 'self.InterpolatedPosition': 4e-3,
             **{k: 2e-2 if n % 16 > 11 else 2e-3 for n, (k, _) in enumerate(LIMB_OUT)}}
for faith in (1, 0):  # the feet of Faith, then every choice of the control
    free = lambda name, is_on: F(f'self.{name}', 'b', choices=[is_on]) if faith else F(f'self.{name}', 'b')
    case('foot_placement' if faith else 'foot_placement_all', 0x1223770, 0x12246AC, 'src/core/foot_placement.cpp',
         {'self': 'TdSkelControlFootPlacement', 'mesh': 'TdSkeletalMeshComponent', 'skin': 'SkeletalMesh', 'pawn': 'TdPlayerPawn', 'info': 'WorldInfo'},
         [F('td_pawn', 'i', choices=[1, 1, 1, 0]), F('met', 'i', choices=[1, 1, 1, 0]), F('foot', 'i', choices=[3])] +
         [F(f'{n}+{4 * k}', 'f', choices=[0]) for n, count in (('local', 32), ('bases', 64), ('world', 16), ('place', 3), ('normal', 3)) for k in range(count)] +
         [F(f'bones+{0x48 * n + 0x38}', 'i', choices=[max(n - 1, 0)]) for n in range(4)] +
         [F('info.DeltaSeconds', 'f', choices=[0, bits(1 / 60), bits(1 / 30), bits(.1)]), F('pawn.SmoothOffset', 'f', choices=[0, 0, bits(3.)]), F('pawn.Floor+0', 'f', choices=[bits(.2)]), F('pawn.Floor+4', 'f', choices=[bits(.1)]),
          F('pawn.Floor+8', 'f', choices=[bits(1.), bits(.95), bits(.9)]),
          F('self.FootOffset', 'f', choices=[bits(11.), bits(6.), bits(10.)]), F('self.MaxUpAdjustment', 'f', choices=[bits(50.)]), F('self.MaxDownAdjustment', 'f', choices=[bits(4.), bits(5.), 0]),
          F('self.MaxFootOrientAdjust', 'f', choices=[bits(45.), bits(10.)]), F('self.PositionInterpolationSpeed', 'f', choices=[bits(20.)]), F('self.RotationInterpolationSpeed', 'f', choices=[bits(20.)]),
          F('self.InterpolatedPosition', 'f', -2000, 2000, far=False), free('bOrientFootToGround', 0), free('bInterpolateRotation', 0), free('bInterpolatePosition', 0), free('bOnlyEnableForUpAdjustment', 0), free('bAlignFootPlacement', 1),
          F('self.bAdjustFootPlacement', 'b'), F('self.bAdjustFootRotation', 'b'), F('self.bResetOnActivated', 'b'), F('self.FootUpAxis', 'y', choices=[1, 2, 4]), F('self.bInvertFootUpAxis', 'b'),
          F('self.FootRotOffset+0', 'i', choices=[0]), F('self.FootRotOffset+4', 'i', choices=[0]), F('self.FootRotOffset+8', 'i', choices=[9102, 0x100000000 - 6917]),
          F('self.InterpolatedRotation+0', 'i', -9000, 9000, far=False), F('self.InterpolatedRotation+4', 'i', -32768, 32767, far=False), F('self.InterpolatedRotation+8', 'i', -32768, 32767, far=False),
          F('self.BoneAxis', 'y', choices=[2]), F('self.JointAxis', 'y', choices=[1]), F('self.bInvertBoneAxis', 'b'), F('self.bInvertJointAxis', 'b', choices=[0]), F('self.bMaintainEffectorRelRot', 'b', choices=[0]),
          F('self.bTakeRotationFromEffectorSpace', 'b', choices=[0]), F('self.EffectorSpaceBoneName', 'i', choices=[0]), F('self.EffectorSpaceBoneName+4', 'i', choices=[0]), F('self.JointTargetSpaceBoneName', 'i', choices=[0]),
          F('self.JointTargetSpaceBoneName+4', 'i', choices=[0]), F('self.JointTargetLocationSpace', 'y', choices=[3])] + vectors('self.JointTargetLocation', -20, 20),
         FOOT_OUT, host='foot_placement', args=['foot', '&mesh', '&result'], host_args=[], refs={'mesh.SkeletalMesh': 'skin', 'mesh.Owner': 'pawn'}, blocks={'result': 12, 'out': 192, 'local': 128, 'bases': 256, 'world': 64, 'place': 12, 'normal': 12, 'bones': 4 * 0x48},
         lists={'result': ('out', 3), 'mesh.SpaceBases': ('bases', 4), 'mesh.LocalAtoms': ('local', 4), 'skin.RefSkeleton': ('bones', 4)}, shape=foot_shape, once=foot_memory, setup=foot_world,
         code=[(0xD15120, 0xD1624D), (0x4465B0, 0x4466D0), (0x116E730, 0x116E96F), (0x4250E0, 0x4251C0), (0xD101E0, 0xD10640), (0xD10110, 0xD101D2), (0x4A0D40, 0x4A0F00), (0x4814E0, 0x481621), (0x116F0A0, 0x116F1C0),
               (0x116F460, 0x116F6FD), (0xD0FE30, 0xD0FEEA), (0x446CD0, 0x446D10), (0x1171940, 0x1171B07), (0xEEDC30, 0xEEDCB0), (0x1172000, 0x1172058)],
         stubs={0xB822C0: Stub('the world info', 0, lambda m, this, args: m.objects['info']), 0x11C3390: Stub('is it a pawn of the game', 0, lambda m, this, args: stack(m) if m.log['values']['td_pawn'] else 0),
                'TdSkeletalMeshComponent+0x21c': Stub('the ray', 4, foot_ray), 0x40ADC0: Stub('make room', 3, lambda *a: 0), 0x44A940: Stub('inverse of a matrix', 1, inverse), 0xD1B6B0: Stub('the matrix of a space', 5, foot_space),
                0xD1A900: Stub('the rotation of a bone', 4, bone_of_foot), 0x1311908: Stub('acos', 0, lambda m, this, args: math.acos(max(-1., min(1., m.x87(0)))), '1'),
                0x13118EA: Stub('asin', 0, lambda m, this, args: math.asin(max(-1., min(1., m.x87(0)))), '1')},
         globals={0x1FFBCA4: 0, 0x2020740: 0}, tables={**SINES, 0x1F734E0: struct.pack('<16f', *(float(k % 5 == 0) for k in range(16)))},
         ignored={f'self.InterpolatedRotation+{n}': 'an angle that no foot of Faith uses' for n in (0, 4, 8)} if faith else {}, near=FOOT_NEAR,
         note='the PC goes through matrices; no goal within 8 units of the hip', title='UTdSkelControlFootPlacement::CalculateNewBoneTransforms' + ('' if faith else ', every option'))


# Six poses of a run: forward, right and left, then backward, right and left.
def directional_shape(v, r):
    if abs(real(v['pawn.Velocity+0'])) < .01:  # she moves; standing still both sides keep the last direction
        v['pawn.Velocity+0'] = bits(.01)
    share, side = r.choice([0., 1., r.random()]), r.uniform(-.9, .9)
    v['self.ForwardBlend'] = bits(share)
    for n, a in enumerate((1 - abs(side), max(0., side), max(0., -side))):
        v[f'self.Children[{n}].Weight'], v[f'self.Children[{n + 3}].Weight'] = bits(a * share), bits(a * (1 - share))


SIX = [f'self.Children[{n}].Weight' for n in range(6)]
case('directional', 0x1212980, 0x1212B87, 'src/core/animtree.cpp:2942', {'self': 'TdAnimNodeBlendDirectional', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn'},
     [F('dt', 'f', .001, .1, far=False), F('self.bRelevant', 'b', choices=[1]), F('self.ForwardBlend', 'f', choices=[0]), F('self.ForwardInterpTime', 'f', choices=[bits(.4)]),
      F('self.DirInterpTime', 'f', choices=[bits(.1)]), F('self.Direction', 'f', -1, 1, far=False), F('self.Direction+4', 'f', -1, 1, far=False), F('pawn.bGoingForward', 'b'),
      F('pawn.Rotation+0', 'i', choices=[0]), F('pawn.Rotation+4', 'i', -40000, 40000, **ANGLE), F('pawn.Rotation+8', 'i', choices=[0]), F('pawn.Velocity+8', 'f', -300, 300, far=False)] +
     [F(f'pawn.Velocity+{n}', 'f', -700, 700, edges=[.5], far=False) for n in (0, 4)] + [F(k, 'f', choices=[0]) for k in SIX] + [F(f'self.Children[{n}].Anim', 'r:self', choices=[0]) for n in range(6)],
     [(k, 'f') for k in SIX], host='tick_node', args=['dt', 'dt'], host_args=['dt'], refs={'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn'}, arrays={'self.Children': 6}, elements={'self.Children': CHILD},
     code=[(0x1212B90, 0x1212D91), (0x4250E0, 0x42519E), (0x4A0D70, 0x4A0F00)], tables=SINES, shape=directional_shape,
     stubs={**CASTS, 0x44A940: Stub('inverse of a matrix', 1, inverse), 0xCEDEF0: Stub('give weight to the children', 2, lambda *a: 0)},
     ignored={k: 'ours keeps the weights alone' for k in ('self.Direction', 'self.Direction+4', 'self.ForwardBlend')}, near={k: 1e-5 for k in SIX}, note='the PC normalises the speed first',
     title='UTdAnimNodeBlendDirectional::TickAnim with UpdateDirection')


# An eye of a policeman turns to a place. Bone 0 is the head and bone 1 the eye, `world` is the place of the body.
def by_matrix(m, at, w=1.):
    """A place through a matrix by rows."""
    return [sum(at[k] * m[4 * k + c] for k in range(3)) + w * m[12 + c] for c in range(3)]


def eye_shape(v, r):
    turns = [[real(bits(a)) for a in any_turn(r)] for _ in range(4)]
    small = [r.gauss(0, .15) for _ in range(3)] + [1.]  # the clip turns the eye a little from its rest
    size = math.sqrt(sum(a * a for a in small))
    head, rest, body = turns[0], turns[1], turns[2]
    a, b = rest, [k / size for k in small]
    eye = [a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
           a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]]
    places = [[r.uniform(-80, 80) for _ in range(3)], [r.uniform(-8, 8) for _ in range(3)]]
    for n, (q, at) in enumerate(((head, places[0]), (eye, places[1]))):
        v.update({f'local+{32 * n + 4 * k}': bits(a) for k, a in enumerate(q + at)})
    v.update({f'bones+{0x48 + 0xC + 4 * k}': bits(a) for k, a in enumerate(rest + places[1])})
    world = rows_of(body, [r.uniform(-3000, 3000) for _ in range(3)])
    space = rows_of([real(v[f'local+{4 * k}']) for k in range(4)], places[0])
    own = product(rows_of([real(v[f'local+{32 + 4 * k}']) for k in range(4)], places[1]), space)
    # Half of the places are in front of the eye, the others anywhere.
    side = -1. if v['self.bInvertLookAtAxis'] else 1.
    way = by_matrix(product(rows_of(rest, [0, 0, 0]), space), [r.gauss(0, .4), r.gauss(0, .4), side], 0.) if r.random() < .5 else any_turn(r)[:3]
    far = r.uniform(30, 2000) / max(.01, math.sqrt(sum(k * k for k in way)))
    goal = [own[12 + k] + far * way[k] for k in range(3)]
    # The up of the world for our side, which works in the space of the bones.
    up = [world[4 * c + 2] for c in range(3)]
    for name, values in (('bases', space + own), ('world', world), ('goal', goal), ('up', up), ('self.TargetLocation', by_matrix(world, goal))):
        v.update({f'{name}+{4 * k}': bits(a) for k, a in enumerate(values)})


def world_of(m, this, args):
    m.uc.mem_write(args[0], struct.pack('<16I', *(m.log['values'][f'world+{4 * k}'] for k in range(16))))
    return args[0]


def inverse_of(m, this, args):
    """The matrix of the body is a field that the scripts do not know: it comes from the inputs."""
    if this == m.objects['mesh'] + 0x70:
        import numpy as np
        a = np.array([real(m.log['values'][f'world+{4 * k}']) for k in range(16)]).reshape(4, 4)
        m.uc.mem_write(args[0], struct.pack('<16f', *np.linalg.inv(a).ravel()))
        return args[0]
    return inverse(m, this, args)


EYE_OUT = [(f'out+{4 * k}', 'f') for k in range(16)]
case('eye', 0xD13920, 0xD1433A, 'src/core/pose_plan.cpp:302', {'self': 'TdSkelControlLookAt', 'mesh': 'TdSkeletalMeshComponent', 'skin': 'SkeletalMesh'},
     [F(f'{n}+{4 * k}', 'f', choices=[0]) for n, count in (('local', 16), ('bases', 32), ('world', 16), ('goal', 3), ('up', 3)) for k in range(count)] +
     [F(f'bones+{0x48 + 0xC + 4 * k}', 'f', choices=[0]) for k in range(7)] + [F(f'bones+{0x48 + 0x38}', 'i', choices=[0])] + vectors('self.TargetLocation', -60, 60) +
     [F(f'self.{k}', 'b') for k in ('bInvertLookAtAxis', 'bDefineUpAxis', 'bInvertUpAxis')] + [F(f'self.{k}', 'b', choices=[1]) for k in ('bEnableLimit', 'bLimitBasedOnRefPose', 'bAllowRotationX', 'bAllowRotationY', 'bAllowRotationZ')] +
     [F(f'self.{k}', 'b', choices=[0]) for k in ('bDisableBeyondLimit', 'bNotifyBeyondLimit')] + [F('self.TargetLocationSpace', 'y', choices=[0]), F('self.LookAtAxis', 'y', choices=[4]), F('self.UpAxis', 'y', choices=[2]),
      F('self.TargetSpaceBoneName', 'i', choices=[0]), F('self.TargetSpaceBoneName+4', 'i', choices=[0]), F('self.MaxAngle', 'f', choices=[bits(30.)]), F('self.DeadZoneAngle', 'f', choices=[0]), F('self.DeadZoneBehindAngle', 'f', choices=[0]),
      F('self.LookAtAlpha', 'f', choices=[bits(1.)]), F('self.LookAtAlphaTarget', 'f', choices=[bits(1.)]), F('self.LookAtAlphaBlendTimeToGo', 'f', choices=[0]), F('self.BlendInTime', 'f', choices=[bits(.2)]), F('self.BlendOutTime', 'f', choices=[bits(.2)]),
      F('self.ControlStrength', 'f', choices=[bits(1.)]), F('eye', 'i', choices=[1])] + [F(f'self.LimitCenterTweak+{n}', 'f', choices=[0]) for n in (0, 4, 8)],
     EYE_OUT, args=['eye', '&mesh', '&result'], host_args=[], refs={'mesh.SkeletalMesh': 'skin'}, blocks={'result': 12, 'out': 64, 'local': 64, 'bases': 128, 'bones': 0x90, 'info': 0xC40}, readable=['info'],
     lists={'result': ('out', 1), 'mesh.SpaceBases': ('bases', 2), 'mesh.LocalAtoms': ('local', 2), 'skin.RefSkeleton': ('bones', 2)}, shape=eye_shape,
     code=[(0x1221B80, 0x12220C0), (0xD10110, 0xD101D2), (0xD101E0, 0xD104DF), (0xD104E0, 0xD10645), (0xD10880, 0xD108C0), (0xD0FD30, 0xD0FD40), (0x116F460, 0x116F6FD), (0x695D40, 0x695E94),
           (0x116E730, 0x116E96F), (0x4465B0, 0x4466D0), (0x4250E0, 0x42519E), (0x4814E0, 0x481621)],
     stubs={0xB822C0: Stub('the world info', 0, lambda m, this, args: m.spans_by_label['info']), 0x40ADC0: Stub('make room', 3, lambda *a: 0), 0x44A940: Stub('inverse of a matrix', 1, inverse_of), 0xD1B6B0: Stub('the matrix of a space', 5, world_of),
            0x13118EA: Stub('asin', 0, lambda m, this, args: math.asin(max(-1., min(1., m.x87(0)))), '1')},
     globals={0x1FFBCA4: 0}, tables={0x1F734E0: struct.pack('<16f', *(float(k % 5 == 0) for k in range(16)))}, ignored={**{f'self.{k}+{n}': 'for the drawing of the editor' for k in ('BaseLookDir', 'BaseBonePos', 'LimitLookDir') for n in (0, 4, 8)},
              'self.LastCalcTime': 'for the drawing of the editor', 'self.LookAtAlphaTarget': 'always 1 without a limit that switches off', 'self.LookAtAlphaBlendTimeToGo': 'the same'},
     near={k: 1e-3 for k, _ in EYE_OUT}, note='the PC goes through matrices', title='USkelControlLookAt::CalculateNewBoneTransforms with the limit of UTdSkelControlLookAt')


# A control turns or moves one bone: 0 a turn in its own space, 1 the head around the axes of the chest, 2 an eyelid, 3 a move
# in the axes of the actor. Bone 0 is the parent, bone 1 turns, bone 2 is the chest.
def one_bone_shape(v, r):
    world = []
    for n in range(3):
        q, at = [real(bits(a)) for a in any_turn(r)], [r.uniform(-60, 60) for _ in range(3)]
        v.update({f'local+{32 * n + 4 * k}': bits(a) for k, a in enumerate(q + at)})
        own = rows_of(q, at)
        world.append(product(own, world[0]) if n == 1 else own)
    v.update({f'bases+{64 * n + 4 * k}': bits(a) for n, m in enumerate(world) for k, a in enumerate(m)})
    mode = v['mode']
    v['self.bApplyRotation'] = int(mode < 2)
    v['self.bApplyTranslation'] = int(mode > 1)
    v['self.bAddTranslation'] = 1
    v['self.BoneRotationSpace'], v['self.BoneTranslationSpace'] = (4, 5, 0, 0)[mode], (0, 0, 4, 1)[mode]
    if mode:
        v['self.bAddRotation'] = 1
        v['self.BoneRotation+0'] = v['self.BoneRotation+4'] = 0
    if mode == 2:
        v['self.BoneTranslation+0'] = v['self.BoneTranslation+8'] = 0


def frame_of(m, this, args):
    """The matrix from the component to a space: the actor stands as its component here."""
    import numpy as np
    v = m.log['values']
    n = {0: None, 1: None, 4: args[1], 5: 2}[args[2] & 0xFF]
    own = np.eye(4) if n is None else np.linalg.inv(np.array([real(v[f'bases+{64 * n + 4 * k}']) for k in range(16)]).reshape(4, 4))
    m.uc.mem_write(args[0], struct.pack('<16f', *own.ravel()))
    return args[0]


STEP = lambda n: F(f'self.BoneRotation+{n}', 'i', choices=[4 * k & 0xFFFFFFFF for k in (0, 1, -1, 100, -100, 1000, -1000, 4096, -4096, 7000, -7000, 8191, -8192, 12345, -12345, 777)])
case('one_bone', 0x12249B0, 0x12249FE, 'src/core/pose_plan.cpp:227', {'self': 'TdSkelControlHeadAim', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdBotPawn'},
     [F('mode', 'i', choices=[0, 1, 2, 3])] + [F(f'local+{32 * n + 4 * k}', 'f', choices=[0]) for n in range(3) for k in range(8)] + [F(f'bases+{4 * k}', 'f', choices=[0]) for k in range(48)] +
     [F(f'self.{k}', 'b') for k in ('bApplyRotation', 'bApplyTranslation', 'bAddRotation', 'bAddTranslation')] + [STEP(0), STEP(4), STEP(8)] + vectors('self.BoneTranslation', -8, 8) +
     [F(f'self.{k}', 'y', 0, 5) for k in ('BoneRotationSpace', 'BoneTranslationSpace')] + [F(f'self.{k}SpaceBoneName{e}', 'i', choices=[0]) for k in ('Rotation', 'Translation') for e in ('', '+4')] +
     [F('bone', 'i', choices=[1])], EYE_OUT, args=['bone', '&mesh', '&result'], host_args=[], refs={'mesh.Owner': 'pawn'}, blocks={'result': 12, 'out': 64, 'bases': 192, 'local': 96},
     lists={'result': ('out', 1), 'mesh.SpaceBases': ('bases', 3)}, shape=one_bone_shape,
     code=[(0xD134C0, 0xD13856), (0x4465B0, 0x4466D0), (0x4A0D70, 0x4A0F00)],
     stubs={0x11F3660: Stub('the policeman, with the handler that has the angles', 0, lambda *a: 0), 0x40ADC0: Stub('make room', 3, lambda *a: 0), 0x44A940: Stub('inverse of a matrix', 1, inverse), 0xD1B6B0: Stub('the matrix of a space', 5, frame_of)},
     tables=SINES, near={k: 1e-4 if n > 11 else 1e-5 for n, (k, _) in enumerate(EYE_OUT)}, note='the PC goes through matrices', title='UTdSkelControlHeadAim::CalculateNewBoneTransforms and USkelControlSingleBone')


# The pose of a clip: bone 0 is the eyes, bone 1 the camera, bone 2 a hand. The change by the weapon is known here, pose_offset has the real one.
def clip_atoms(m, this, args):
    at = struct.unpack('<I', m.uc.mem_read(args[0], 4))[0]
    m.allow(at, 96)
    m.uc.mem_write(at, struct.pack('<24I', *(m.log['values'][f'clip+{4 * k}'] for k in range(24))))


def weapon_atoms(m, this, args):
    at = struct.unpack('<I', m.uc.mem_read(args[0], 4))[0]
    for bone, move in ((1, (1, 2, 3)), (2, (4, 5, 6))):
        old = struct.unpack('<3f', m.uc.mem_read(at + 32 * bone + 16, 12))
        m.uc.mem_write(at + 32 * bone + 16, struct.pack('<3f', *(a + b for a, b in zip(old, move))))


def clip_shape(v, r):
    for n in range(3):
        v.update({f'clip+{32 * n + 4 * k}': bits(a) for k, a in enumerate([real(bits(a)) for a in any_turn(r)] + [r.uniform(-60, 60) for _ in range(3)] + [1.])})


case('clip_pose', 0x1212590, 0x12126B6, 'src/core/animtree.cpp:4929', {'self': 'TdAnimNodeSequence', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn', 'anim': 'AnimSequence', 'set': 'TdAnimSet', 'weapon': 'TdAnimNodeWeaponPoseOffset'},
     [F(f'clip+{4 * k}', 'f', choices=[0]) for k in range(24)] + [F(f'self.{k}', 'b') for k in ('bDeltaCameraAnimation', 'bForceNoWeaponPose', 'bLooping', 'bPlaying')] + [F('self.bLoopingWithNotify', 'b', choices=[0]),
      F('self.WeaponPoseOffsetNode', 'r:weapon'), F('self.AnimSeq', 'r:anim', choices=[1]), F('set.bIsCommonAnimSet', 'b'), F('weapon.bDisable', 'b', choices=[0]), F('weapon.ActivePoseProfileIndex', 'i', choices=[0]), F('zero', 'i', choices=[0])],
     [(f'out+{32 * n + 4 * k}', 'f') for n in range(3) for k in range(7)] + [('self.bLooping', 'b'), ('self.bPlaying', 'b')], args=['&atoms', 'zero', 'zero', 'zero'], host_args=[], refs={'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn'},
     blocks={'atoms': 12, 'out': 96}, lists={'atoms': ('out', 3)}, shape=clip_shape,
     stubs={0xD06290: Stub('the pose of the clip', 4, clip_atoms), 0xD19D90: Stub('the bone of a name', 2, lambda m, this, args: int(args[0] == 0x1B)), 0xD08250: Stub('the set of the clip', 0, lambda m, this, args: m.objects['set']),
            0x1211350: cast(), 0x12104E0: Stub('the change by the weapon', 2, weapon_atoms)},
     globals={0x2056294: 0x1A, 0x2056298: 0, 0x205629C: 0x1B, 0x20562A0: 0}, near={f'out+{32 * n + 4 * k}': 2e-7 for n in (1, 2) for k in range(4)}, note='ours makes the rotation a unit again after the change by the weapon, the stand-in for the PC function does not', title='UTdAnimNodeSequence::GetBoneAtoms')


# Five of six bones stay as the skeleton has them, whatever the clip says.
def rest_shape(v, r):
    for n in range(6):
        for name, at in (('pose', 32 * n), ('bones', 0x48 * n + 0xC)):
            v.update({f'{name}+{at + 4 * k}': bits(a) for k, a in enumerate([real(bits(a)) for a in any_turn(r)] + [r.uniform(-60, 60) for _ in range(3)])})
    v.update({f'rest+{4 * k}': n for k, n in enumerate(r.sample(range(6), 5))})


def child_atoms(m, this, args):
    at = struct.unpack('<I', m.uc.mem_read(args[0], 4))[0]
    m.allow(at, 192)
    m.uc.mem_write(at, struct.pack('<48I', *(m.log['values'].get(f'pose+{4 * k}', bits(1.)) for k in range(48))))


REST_OUT = [f'out+{32 * n + 4 * k}' for n in range(6) for k in range(8)]
case('rest_bones', 0x12109D0, 0x1210D37, 'src/core/animtree.cpp:5682', {'self': 'TdAnimNodeIgnoreTransforms', 'mesh': 'TdSkeletalMeshComponent', 'skin': 'SkeletalMesh', 'clip': 'TdAnimNodeSequence', 'pawn': 'TdBotPawn'},
     [F(f'{name}+{at + 4 * k}', 'f', choices=[0]) for n in range(6) for name, at in (('pose', 32 * n), ('bones', 0x48 * n + 0xC)) for k in range(7)] +
     [F(f'rest+{4 * k}', 'i', choices=[0]) for k in range(5)] + [F('self.Children[0].Anim', 'r:clip', choices=[1]), F('zero', 'i', choices=[0])],
     [(k, 'f') for k in REST_OUT], args=['&atoms', 'zero', 'zero', 'zero'], host_args=[], refs={'self.SkelComponent': 'mesh', 'mesh.SkeletalMesh': 'skin'}, arrays={'self.Children': 1},
     elements={'self.Children': CHILD}, blocks={'atoms': 12, 'out': 192, 'bones': 6 * 0x48, 'rest': 20}, lists={'atoms': ('out', 6), 'skin.RefSkeleton': ('bones', 6), 'self.BoneIndices': ('rest', 5)}, shape=rest_shape,
     stubs={0xCF7DF0: Stub('the pose kept from before', 3, lambda *a: 0), 0x1212590: Stub('the pose of the clip', 4, child_atoms)}, near={k: 2e-7 for k in REST_OUT}, note='ours makes each rotation a unit again',
     title='UTdAnimNodeIgnoreTransforms::GetBoneAtoms')


# The aim over the body: nine poses of a profile, the four around the aim mixed, over a chain of four bones of which two have poses.
AIMED = 4
def aim_shape(v, r):
    for n in range(AIMED):
        v.update({f'child+{32 * n + 4 * k}': bits(a) for k, a in enumerate([real(bits(a)) for a in any_turn(r)] + [r.uniform(-60, 60) for _ in range(3)] + [1.])})
    for c in range(2):
        for p in range(9):
            angle, axis = r.choice([0., r.uniform(-1, 1), r.uniform(-.2, .2)]), [r.uniform(-1, 1) for _ in range(3)]
            size = math.sqrt(sum(a * a for a in axis)) or 1.
            turn = [a / size * math.sin(angle / 2) for a in axis] + [math.cos(angle / 2)]
            turn = [-a for a in turn] if r.random() < .2 else turn
            v.update({f'poses+{260 * c + 8 + 28 * p + 4 * k}': bits(a) for k, a in enumerate(turn + [r.uniform(-9, 9) for _ in range(3)])})
    if r.random() < .15:  # a bone that the profile does not turn
        for p in range(9):
            v.update({f'poses+{8 + 28 * p + 4 * k}': bits(a) for k, a in enumerate([0., 0., 0., 1.])})


def aim_children(m, this, args):
    m.allow(m.spans_by_label['atom'], 128)
    m.uc.mem_write(m.spans_by_label['atom'], struct.pack('<32I', *(m.log['values'][f'child+{4 * k}'] for k in range(32))))


def the_profile(m, this, args):
    at = m.spans_by_label['profile']
    m.uc.mem_write(at + 0x18, struct.pack('<I', m.spans_by_label['poses']))
    m.allow(at + 0x18, 4)
    return at


case('aim_pose', 0xCFA8B0, 0xCFC697, 'src/core/pose_plan.cpp:79', {'self': 'AnimNodeAimOffset', 'mesh': 'SkeletalMeshComponent', 'skin': 'SkeletalMesh', 'pawn': 'TdBotPawn'},
     [F(f'child+{4 * k}', 'f', choices=[0]) for k in range(32)] + [F(f'poses+{260 * c + 8 + 4 * k}', 'f', choices=[0]) for c in range(2) for k in range(63)] +
     [F('self.Aim', 'f', -1.3, 1.3), F('self.Aim+4', 'f', -1.3, 1.3), F('self.AngleOffset', 'f', choices=[0]), F('self.AngleOffset+4', 'f', choices=[0]), F('self.bForceAimDir', 'b', choices=[0]), F('self.ForcedAimDir', 'y', choices=[4]),
      F('self.PassThroughAtOrAboveLOD', 'i', choices=[1000]), F('mesh.PredictedLODLevel', 'i', choices=[0]), F('zero', 'i', choices=[0]), F('kids+8', 'i', choices=[0]), F('need', 'i', choices=[0x03020100])] +
     [F(f'profile+{8 + 4 * k}', 'f', choices=[bits(0.), bits(s), bits(.5 * s)]) for k, s in enumerate((-1., 1., -1., 1.))] + [F(f'which+{4 * k}', 'i', choices=[c & 0xFFFFFFFF]) for k, c in enumerate((-1, 0, -1, 1))] + [F(f'bones+{72 * k + 56}', 'i', choices=[p]) for k, p in enumerate((0, 0, 1, 2))],
     [(f'atom+{32 * n + 4 * k}', 'f') for n in range(AIMED) for k in range(7)], args=['&atoms', '&wanted', '&root', '&flag'], host_args=[], refs={'self.SkelComponent': 'mesh', 'mesh.SkeletalMesh': 'skin'},
     blocks={'atoms': 12, 'atom': 128, 'wanted': 12, 'need': 4, 'flag': 4, 'root': 32, 'profile': 36, 'poses': 520, 'which': 16, 'bones': 288, 'kids': 64, 'space': 512},
     read_after=['root', 'flag', 'space'], lists={'atoms': ('atom', AIMED), 'wanted': ('need', AIMED), 'self.RequiredBones': ('need', AIMED), 'self.BoneToAimCpnt': ('which', AIMED), 'skin.RefSkeleton': ('bones', AIMED), 'self.Children': ('kids', 1)}, shape=aim_shape,
     code=[(0xCFEBC0, 0xCFEBE3), (0xCED670, 0xCED7BD), (0xCED630, 0xCED66C), (0x695C40, 0x695D3B), (0xCF05E0, 0xCF06E7), (0x545D60, 0x545D8A), (0x545E00, 0x545E37), (0x4814E0, 0x481621), (0x4465B0, 0x4466D0), (0x116F1C0, 0x116F400)],
     stubs={0xCF7DF0: Stub('the pose of this tick is known', 3, lambda *a: 0), 0xCEF3D0: Stub('the profile', 0, the_profile), 0xCEDCB0: Stub('the pose of the skeleton', 0, aim_children), 0xCF7E50: Stub('keep the pose', 3, lambda *a: 0), 0x40ADC0: Stub('make room', 3, lambda *a: 0), 0x44A940: Stub('inverse of a matrix', 1, inverse)},
     globals={0x2020740: 0, 0x1FFCE6C: 99}, pointers={0x1FFCE68: 'space'}, tables={0x1F659E4: bytes(32)}, same_estimate=True, turns=[f'atom+{32 * n}' for n in range(AIMED)], near={f'atom+{32 * n + 4 * k}': 3e-4 if k < 4 else 3e-3 for n in range(AIMED) for k in range(7)}, note='a turn so small that its w rounds to about 1 is lost or found again by that rounding: sin of half the angle is right to 3.5e-4, on the PC and here', title='UAnimNodeAimOffset::GetBoneAtoms')


# A blend of three children, the second of them a blend of two: how a change of animation looks while it plays.
# Bone 0 is the root of the clips, its movement goes apart. The pose is compared on the three others.
MIXED = 4
def shares(r, n):
    """The weights of the children of one blend: one alone, some in play, or a change that has just begun or is nearly over."""
    w = [r.random() if r.random() < .75 else 0. for _ in range(n)]
    if r.random() < .15:
        w = [1. if k == r.randrange(n) else r.choice([0., 2e-5, 5e-5, 3e-4]) for k in range(n)]
    total = sum(w)
    return [a / total for a in w] if total else [1.] + [0.] * (n - 1)


def mix_shape(v, r, blends=(('self', 3), ('inner', 2)), clips=4):
    for name, n in blends:
        v.update({f'{name}.Children[{k}].Weight': bits(a) for k, a in enumerate(shares(r, n))})
    for c in range(clips):
        v[f'clip{c}.RootBoneOption[1]'] = v[f'clip{c}.RootBoneOption[2]'] = v[f'clip{c}.RootBoneOption[0]']
    spread = r.choice([.1, .5, 1.2, 3.])  # how far the clips are from each other
    for b in range(MIXED):
        base = any_turn(r)
        for c in range(clips):
            angle, axis = r.uniform(-spread, spread), any_turn(r)[:3]
            size = math.sqrt(sum(a * a for a in axis)) or 1.
            q = quat_product(base, [a / size * math.sin(angle / 2) for a in axis] + [math.cos(angle / 2)])
            q = [-a for a in q] if r.random() < .3 else q
            v.update({f'pose+{128 * c + 32 * b + 4 * k}': bits(a) for k, a in enumerate(q + [r.uniform(-60, 60) for _ in range(3)])})


def quat_product(a, b):
    return [a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]]


def mix_clip(m, this, args):
    at = struct.unpack('<I', m.uc.mem_read(args[0], 4))[0]
    c, v = [m.objects[f'clip{n}'] for n in range(4)].index(this), m.log['values']
    m.allow(at, 128)
    m.uc.mem_write(at, struct.pack('<32I', *(v.get(f'pose+{128 * c + 4 * k}', bits(1.)) for k in range(32))))
    m.allow(args[2], 32), m.allow(args[3], 4)
    moves = v[f'clip{c}.RootBoneOption[0]'] == 2
    m.uc.mem_write(args[2], struct.pack('<4f3If', 0, 0, 0, 1, *(v[f'way+{12 * c + 4 * k}'] if moves else 0 for k in range(3)), 1))
    m.uc.mem_write(args[3], struct.pack('<I', moves))


def mix_room(m, this, args):
    used = m.log.get('used', 0)
    m.log['used'] = used + 128
    m.compare(m.spans_by_label['space'], 512), m.allow(m.spans_by_label['space'], 512)
    m.uc.mem_write(this, struct.pack('<Iii', m.spans_by_label['space'] + used, args[0], args[0]))
    return 0


def mix_memory(m):
    """The pose, and what a node keeps of each child: whether it moves the root, and how."""
    m.compare(m.spans_by_label['out'], 128), m.compare(m.spans_by_label['root'], 32), m.allow(m.spans_by_label['root'], 32)
    for name, n in (('self', 3), ('inner', 2)):
        at = struct.unpack('<I', m.uc.mem_read(m.objects[name] + 0xBC, 4))[0]
        for k in range(n):
            m.compare(at + 0x40 * k + 0x14, 0x24), m.allow(at + 0x40 * k + 0x14, 0x24)


def no_way(m):
    """Without a clip that moves the root, the PC leaves the place it was asked for as it was."""
    if not struct.unpack('<I', m.uc.mem_read(m.spans_by_label['flag'], 4))[0]:
        m.uc.mem_write(m.spans_by_label['root'], bytes(32))


MIX_OUT = [f'out+{32 * n + 4 * k}' for n in range(1, MIXED) for k in range(7)]
MIX_FREE = 0xCFE20F  # the space after the function, for the way back into the allocator
case('blend_pose', 0xCFD770, 0xCFE20F, 'src/core/animtree.cpp:5845', {'self': 'AnimNodeBlendList', 'inner': 'AnimNodeBlendList', 'mesh': 'TdSkeletalMeshComponent', 'skin': 'SkeletalMesh', 'pawn': 'TdBotPawn', **{f'clip{n}': 'TdAnimNodeSequence' for n in range(4)}},
     [F(f'pose+{128 * c + 32 * b + 4 * k}', 'f', choices=[0]) for c in range(4) for b in range(MIXED) for k in range(7)] + [F(f'clip{c}.RootBoneOption[{k}]', 'y', choices=[0, 2]) for c in range(4) for k in range(3)] +
     [F(f'way+{4 * k}', 'f', -9, 9, far=False) for k in range(12)] + [F('self.Children[0].Anim', 'r:clip0', choices=[1]), F('self.Children[1].Anim', 'r:inner', choices=[1]), F('self.Children[2].Anim', 'r:clip1', choices=[1]),
      F('inner.Children[0].Anim', 'r:clip2', choices=[1]), F('inner.Children[1].Anim', 'r:clip3', choices=[1])] + [F(f'{name}.Children[{k}].Weight', 'f', 0, 1) for name, n in (('self', 3), ('inner', 2)) for k in range(n)] +
     [F(f'{name}.Children[{k}].bMirrorSkeleton', 'b', choices=[0]) for name, n in (('self', 3), ('inner', 2)) for k in range(n)] + [F('need', 'i', choices=[0x03020100]), F('table+12', 'i', choices=[MIX_FREE])],
     [(k, 'f') for k in MIX_OUT] + [('flag', 'i')] + [(f'root+{16 + 4 * k}', 'f') for k in range(3)], args=['&atoms', '&wanted', '&root', '&flag'], host_args=[], refs={'self.SkelComponent': 'mesh', 'inner.SkelComponent': 'mesh', 'mesh.SkeletalMesh': 'skin', 'allocator+0': 'table'},
     arrays={'self.Children': 3, 'inner.Children': 2}, elements={'self.Children': CHILD, 'inner.Children': CHILD}, shape=mix_shape, edges=False, turns=[f'out+{32 * n}' for n in range(1, MIXED)],
     blocks={'atoms': 12, 'out': 128, 'wanted': 12, 'need': 4, 'root': 32, 'flag': 4, 'bones': MIXED * 0x48, 'space': 512, 'allocator': 4, 'table': 16, 'pose': 512, 'way': 48}, lists={'atoms': ('out', MIXED), 'wanted': ('need', MIXED), 'skin.RefSkeleton': ('bones', MIXED)},
     read_after=['space'], globals={0x1F78AA0: 0x1234, 0x2018708: 0}, tables={0x1F659E4: struct.pack('<8f', 0, 0, 0, 1, 0, 0, 0, 1)}, same_estimate=True,
     stubs={0xCF7DF0: Stub('the pose kept from before', 3, lambda *a: 0), 0xCF7E50: Stub('keep the pose', 3, lambda *a: 0), 0x40ADC0: Stub('make room', 3, mix_room), 0x1212590: Stub('the pose of the clip', 4, mix_clip),
            MIX_FREE: Stub('free', 1, lambda *a: 0), 0x404320: Stub('the allocator', 0, lambda m, t, a: m.set_global(0x2018708, m.spans_by_label['allocator']))},
     setup=mix_memory, after=no_way, note='the place of the root is compared apart, and no bone of ours has a size; ours divides a place by the weights that were counted, which leaves out a child of 0.00001',
     near={**{f'out+{32 * n + 4 * k}': 1e-6 if k < 4 else 1e-3 for n in range(1, MIXED) for k in range(7)}, **{f'root+{16 + 4 * k}': 2e-6 for k in range(3)}},
     title='UAnimNodeBlendBase::GetBoneAtoms')


# Two clips under a mask. Bone 0 is the root: its share decides which clip carries the body.
def mask_shape(v, r):
    mix_shape(v, r, (), 2)
    child2 = r.choice([0., 1., 5e-6, 2e-5, .99998, .999995]) if r.random() < .5 else r.random()
    v['self.Child2Weight'] = v['self.Children[1].Weight'] = bits(child2)
    v['self.Children[0].Weight'] = bits(1. - real(bits(child2)))
    for b in range(MIXED):
        v[f'self.Child2PerBoneWeight[{b}]'] = bits(r.choice([0., 1.]) if r.random() < .7 else r.random())


def mask_memory(m):
    m.compare(m.spans_by_label['out'], 128), m.compare(m.spans_by_label['root'], 32), m.allow(m.spans_by_label['root'], 32)


MASK_FREE = 0xCF9E94  # the space after the function, for the way back into the allocator
case('mask_pose', 0xCF8D40, 0xCF9E94, 'src/core/animtree.cpp:root_shares', {'self': 'AnimNodeBlendPerBone', 'mesh': 'TdSkeletalMeshComponent', 'skin': 'SkeletalMesh', 'pawn': 'TdBotPawn', 'clip0': 'TdAnimNodeSequence', 'clip1': 'TdAnimNodeSequence', 'clip2': 'TdAnimNodeSequence', 'clip3': 'TdAnimNodeSequence'},
     [F(f'pose+{128 * c + 32 * b + 4 * k}', 'f', choices=[0]) for c in range(2) for b in range(MIXED) for k in range(7)] + [F(f'clip{c}.RootBoneOption[{k}]', 'y', choices=[0, 2]) for c in range(2) for k in range(3)] +
     [F(f'way+{4 * k}', 'f', -9, 9, far=False) for k in range(6)] + [F(f'self.Children[{c}].Anim', f'r:clip{c}', choices=[1]) for c in range(2)] + [F(f'self.Children[{c}].Weight', 'f', 0, 1) for c in range(2)] +
     [F(f'self.Children[{c}].bMirrorSkeleton', 'b', choices=[0]) for c in range(2)] + [F('self.Child2Weight', 'f', 0, 1), F('self.bForceLocalSpaceBlend', 'b', choices=[1])] +
     [F(f'self.Child2PerBoneWeight[{b}]', 'f', 0, 1) for b in range(MIXED)] + [F('need', 'i', choices=[0x03020100]), F('table+12', 'i', choices=[MASK_FREE])],
     [(k, 'f') for k in MIX_OUT] + [('flag', 'i')] + [(f'root+{16 + 4 * k}', 'f') for k in range(3)], args=['&atoms', '&wanted', '&root', '&flag'], host_args=[], refs={'self.SkelComponent': 'mesh', 'mesh.SkeletalMesh': 'skin', 'allocator+0': 'table'},
     arrays={'self.Children': 2, 'self.Child2PerBoneWeight': MIXED, 'self.LocalToCompReqBones': 0}, elements={'self.Children': CHILD}, shape=mask_shape, edges=False, turns=[f'out+{32 * n}' for n in range(1, MIXED)],
     blocks={'atoms': 12, 'out': 128, 'wanted': 12, 'need': 4, 'root': 32, 'flag': 4, 'bones': MIXED * 0x48, 'space': 512, 'allocator': 4, 'table': 16, 'pose': 512, 'way': 48}, lists={'atoms': ('out', MIXED), 'wanted': ('need', MIXED), 'skin.RefSkeleton': ('bones', MIXED)},
     read_after=['space'], globals={0x1F78AA0: 0x1234, 0x2018708: 0}, tables={0x1F659E4: struct.pack('<8f', 0, 0, 0, 1, 0, 0, 0, 1)}, same_estimate=True, code=[(0x695C40, 0x695D40)],
     stubs={0xCF7DF0: Stub('the pose kept from before', 3, lambda *a: 0), 0xCF7E50: Stub('keep the pose', 3, lambda *a: 0), 0x40ADC0: Stub('make room', 3, mix_room), 0x1212590: Stub('the pose of the clip', 4, mix_clip),
            MASK_FREE: Stub('free', 1, lambda *a: 0), 0x404320: Stub('the allocator', 0, lambda m, t, a: m.set_global(0x2018708, m.spans_by_label['allocator']))},
     setup=mask_memory, after=no_way, note='the bones are mixed against their parent here, the edge in the space of the body has its unit case',
     near={**{f'out+{32 * n + 4 * k}': 1e-6 if k < 4 else 1e-3 for n in range(1, MIXED) for k in range(7)}, **{f'root+{16 + 4 * k}': 2e-6 for k in range(3)}},
     title='UAnimNodeBlendPerBone::GetBoneAtoms, with the movement of the root')


# The first bone of a clip, and the settings of its node. The clip has two keys, at its start and at its end.
def two_keys(m, this, args):
    m.allow(args[0], 32)
    key = 'bone' if args[1] else 'now' if m.log['values']['self.CurrentTime'] and args[2] else 'first'
    m.uc.mem_write(args[0], struct.pack('<8I', *(m.log['values'][f'{key}+{4 * k}'] for k in range(7)), bits(1.)))


def key_shape(v, r):
    for name, at in (('first', 0), ('now', 0), ('bone', 0), ('rest', 0xC)):
        v.update({f'{name}+{at + 4 * k}': bits(a) for k, a in enumerate([real(bits(a)) for a in any_turn(r)] + [r.uniform(-200, 200) for _ in range(3)])})
    v.update({f'self.RootBoneOption[{k}]': v['self.RootBoneOption[0]'] for k in (1, 2)})
    v.update({f'self.RootRotationOption[{k}]': v['self.RootRotationOption[0]'] for k in (1, 2)})


OPTIONS = [F(f'self.{o}[{k}]', 'y', choices=[0, 1]) for o in ('RootBoneOption', 'RootRotationOption') for k in range(3)]
case('clip_root', 0xD05080, 0xD05539, 'src/core/pose_plan.cpp:48', {'self': 'AnimNodeSequence', 'mesh': 'TdSkeletalMeshComponent', 'skin': 'SkeletalMesh', 'anim': 'AnimSequence', 'set': 'AnimSet', 'pawn': 'TdPlayerPawn'},
     [F(f'{name}+{at + 4 * k}', 'f', choices=[0]) for name, at in (('first', 0), ('now', 0), ('bone', 0), ('rest', 0xC)) for k in range(7)] +
     [F(f'self.{k}', 'b') for k in ('bIgnoreRootOffset', 'bZeroRootRotation', 'bZeroRootTranslation', 'bLooping')] + OPTIONS +
     [F('self.bUseLegRotationHack2', 'b', choices=[0]), F('self.CurrentTime', 'f', choices=[bits(0.), bits(2.)]), F('anim.bIgnoreInitialRootOffset', 'b', choices=[0]), F('anim.bNoLoopingInterpolation', 'b', choices=[0]),
      F('set.bAnimRotationOnly', 'b', choices=[0]), F('mesh.bUseRawData', 'b'), F('tracks+0', 'i', choices=[0, 0, 0, 0xFFFFFFFF])],
     [(f'out+{32 * n + 4 * k}', 'f') for n in range(2) for k in range(8)], args=['&anim', '&index', '&atoms', '&needed', '&moved', '&moves'], host_args=[],
     refs={'self.SkelComponent': 'mesh', 'mesh.SkeletalMesh': 'skin'}, blocks={'index': 4, 'atoms': 12, 'out': 64, 'needed': 12, 'bones': 4, 'links': 0x28, 'tracks': 8, 'rest': 0x48, 'moved': 32, 'moves': 4, 'turn': 64},
     lists={'atoms': ('out', 2), 'needed': ('bones', 2), 'set.LinkupCache': ('links', 1), 'links+16': ('tracks', 2), 'skin.RefSkeleton': ('rest', 1)}, words={'index+0': 0, 'bones+0': 0x100, 'tracks+4': 1},
     readable=['turn'], scratch={'moved': 32, 'moves': 4}, shape=key_shape, code=[(0xD03200, 0xD04460)],
     stubs={0xD08250: Stub('the set of the clip', 0, lambda m, this, args: m.objects['set']), 0xD09400: Stub('a track of the clip', 5, two_keys),
            0x4A0D70: Stub('the turn of the mesh', 1, lambda m, this, args: m.spans_by_label['turn']), 0x44A940: Stub('its inverse', 1, lambda *a: 0)},
     globals={**{0x1F659E4 + 4 * k: bits(1.) if k in (3, 7) else 0 for k in range(8)}, **{0x1F73520 + 4 * k: bits(float(k == 3)) for k in range(4)}},
     near={f'out+{32 * n + 4 * k}': 2e-7 for n in range(2) for k in range(4)},
     title='UAnimNodeSequence::GetAnimationPose, with the root bone', note='the three axes of an option are alike, as the scripts set them; ours makes each rotation of a clip a unit again')
