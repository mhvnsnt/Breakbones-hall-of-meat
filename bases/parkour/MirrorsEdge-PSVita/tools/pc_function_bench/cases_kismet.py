"""The actions of the sequences. Addresses, field names and names of script functions only."""
import struct
from bench import Case, F, bits, real
from cases_nodes import ALLOCATOR, ROOM
from pcfn import BenchFailure, Stub

CASES = []
LABELS = ['pawn', 'pc', 'bot', 'ctrl', 'other', 'heli', 'pilot']  # as in host_kismet.cpp: 0 no variable, 1 an empty one
CLASSES = {'pawn': 'TdPlayerPawn', 'pc': 'TdPlayerController', 'bot': 'TdBotPawn', 'ctrl': 'TdAIController', 'other': 'TdPickup',
           'heli': 'TdVehicle_Helicopter', 'pilot': 'TdAIController'}
OUT, IN = 'Engine.SequenceOp.SeqOpOutputLink', 'Engine.SequenceOp.SeqOpInputLink'


def text(m, at):
    out = ''
    while (c := struct.unpack('<H', m.uc.mem_read(at, 2))[0]):
        out, at = out + chr(c), at + 2
    return out


def target(m, v):
    return 0 if v < 2 else m.objects[LABELS[v - 2]]


def object_vars(m, this, args):
    """USequenceOp::GetObjectVars (00e25e30): the places of the values, in the order of the links."""
    out, desc = args[0], text(m, args[1])
    row = [m.log['values'].get(f'link.{desc}.{n}', 0) for n in range(3)]
    used, room = m.log.get('vars', 0), m.spans_by_label['vars']
    at, places = room + 64 * used, []
    m.log['vars'] = used + 1
    for n, v in enumerate(x for x in row if x):
        m.uc.mem_write(at + 32 + 4 * n, struct.pack('<I', target(m, v)))
        m.uc.mem_write(at + 4 * n, struct.pack('<I', at + 32 + 4 * n))
        places.append(v)
    m.uc.mem_write(out, struct.pack('<3i', at if places else 0, len(places), len(places)))
    return 0


def is_one_of(*labels):
    return Stub('cast', 0, lambda m, this, args: next((m.objects[x] for x in labels if x in m.objects and
                m.objects[x] == struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ESP) + 4, 4))[0]), 0))


from unicorn.x86_const import UC_X86_REG_ESP as ESP
TO_PLAYER, TO_PC, TO_BOT, TO_HELI, TO_AI = 0x1211470, 0x410D50, 0x11F3660, 0x1232210, 0x1255060
CASTS = {TO_PLAYER: is_one_of('pawn'), TO_PC: is_one_of('pc'), TO_BOT: is_one_of('bot'), TO_HELI: is_one_of('heli'), TO_AI: is_one_of('ctrl', 'pilot')}
FIND, RUN_ACTOR, RUN = 0x11090D0, 0xB8E5D0, 0x114AB80


def events(names):
    """`names`: address of the name of a script function: (the function, its arguments, what it gives back)."""
    known = {0x5000 + n: spec for n, spec in enumerate(names.values())}

    def find(m, this, args):
        if args[0] not in known:
            raise BenchFailure(f'looks for the script function {args[0]:x}')
        return args[0]

    def run(m, this, args):
        name, parms, answer = known[args[0]]
        m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
        for n, p in enumerate(parms):
            m.log[f'event.{name}.{p}'] = struct.unpack('<I', m.uc.mem_read(args[1] + 4 * n, 4))[0]
        if answer:
            m.uc.mem_write(args[1] + 4 * len(parms), struct.pack('<I', m.log['values']['answer.' + name]))

    table = {}
    for n, at in enumerate(names):
        table[at], table[at + 4] = 0x5000 + n, 0
    out = []
    for name, parms, _ in names.values():
        out += [(f'event.{name}', 'i')] + [(f'event.{name}.{p}', 'i') for p in parms]
    return {FIND: Stub('find a script function', 3, find), RUN_ACTOR: Stub('run a script function', 3, run),
            RUN: Stub('run a script function', 3, run)}, table, out


FREE = {0x404320: Stub('give memory back', 1, lambda *a: 0), 0x4F5580: Stub('give an array back', 0, lambda *a: 0)}


def action(name, pc, end, cls, title, links, labels, inputs=(), outputs=(), names=None, refs=None, pins=2, outs=0, stubs=None, ours='src/core/kismet.cpp:run_native_activated',
           globals=None, blocks=None, arrays=None, elements=None, shape=None, only=(), **k):
    """`links`: name of a link and what it can hold."""
    answers, table, seen = events(names or {})
    fields = [F(f'link.{d}.{n}', 'i', choices=c) for d, choice in links.items() for n, c in enumerate(choice)]
    flags = [F(f'self.InputLinks[{n}].bHasImpulse', 'b') for n in range(pins)]

    def one_pin(v, r):
        if pins > 1:
            chosen = r.randrange(pins)
            for n in range(pins):
                v[f'self.InputLinks[{n}].bHasImpulse'] = int(n == chosen)
        if shape:
            shape(v, r)

    out = [F(f'self.OutputLinks[{n}].{b}', 'b', choices=[0, 0, 0, 1]) for n in range(outs) for b in ('bHasImpulse', 'bDisabled')]
    CASES.append(Case(name, pc, end, ours, {'self': cls, **{x: CLASSES[x] for x in labels}, **k.pop('more', {})}, [*fields, *flags, *out, *inputs],
                      [*outputs, *seen, *[(f'self.OutputLinks[{n}].bHasImpulse', 'b') for n in range(outs)]], title=title, refs=refs or {},
                      arrays={**({'self.InputLinks': pins} if pins else {}), **({'self.OutputLinks': outs} if outs else {}), **(arrays or {})},
                      elements={'self.InputLinks': IN, 'self.OutputLinks': OUT, **(elements or {})}, blocks={'vars': 256, **(blocks or {})}, readable=['vars', *k.pop('readable', ())],
                      stubs={0xE25E30: Stub('USequenceOp::GetObjectVars', 2, object_vars), 0xE12820: Stub('USequenceAction::Activated', 0, lambda *a: 0),
                             **CASTS, **answers, **FREE, **(stubs or {})},
                      globals={**ALLOCATOR['globals'], 0x2020740: 0, **table, **(globals or {})}, tables=ALLOCATOR['tables'], shape=one_pin, host=k.pop('host', 'action'), **k))


PLAYER = [1, 2, 2, 2, 3, 3, 6]  # nothing, the pawn, the controller, something else
NONE = [0, 2, 2, 3, 6]
LIVE = F('pawn.bDeleteMe', 'b', choices=[0])  # an actor that is gone: ours asks, the PC never finds one

action('camera_fov', 0x125A100, 0x125A250, 'SeqAct_TdCameraFOV', 'USeqAct_TdCameraFOV::Activated', {'Target': [PLAYER, NONE]}, ['pawn', 'pc', 'other'],
       [F('self.NewFOV', 'f', 30, 120, edges=[90, 89.5, 90.5]), F('pc.myPawn', 'r:pawn', choices=[1, 1, 1, 0]), LIVE], [('self.PlayerPawn', 'r:pawn')],
       {0x20555C8: ('SetFOV', ['NewFOV', 'Rate'], 0)}, code=[(0x1255300, 0x1255352)], pins=1)
CONTROL = [f'{c}.{f}' for c in ('roll', 'pitch') for f in ('StrengthTarget', 'BlendTimeToGo', 'ControlStrength')]
action('camera_shake', 0x1259EE0, 0x125A0FE, 'SeqAct_TdCameraShake', 'USeqAct_TdCameraShake::Activated', {'Target': [PLAYER, NONE]}, ['pawn', 'pc', 'other'],
       [F('self.Amplitude', 'f', 0, 3000, far=False), F('self.Frequency', 'f', 0, 10), F('self.BlendIn', 'f', 0, 3), F('self.BlendOut', 'f', 0, 3),
        *[F(k, 'f', 0, 1) for k in CONTROL], F('pc.myPawn', 'r:pawn', choices=[1, 1, 1, 0]), F('pawn.CameraNoiseControlRoll1p', 'r:roll', choices=[1, 1, 1, 1, 0]),
        F('pawn.CameraNoiseControlPitch1p', 'r:pitch', choices=[1, 1, 1, 1, 0]), LIVE],
       [('self.PlayerPawn', 'r:pawn'), *[(k, 'f') for k in CONTROL], *[(f'{c}.{f}', k) for c in ('roll', 'pitch') for f, k in (('MinAngle', 'i'), ('MaxAngle', 'i'), ('Frequency', 'f'))]],
       code=[(0xD10650, 0xD106B5)], more={'roll': 'TdSkelControlRandom', 'pitch': 'TdSkelControlRandom'})
action('hair', 0x125AEF0, 0x125B002, 'SeqAct_TdHairPhysicsControl', 'USeqAct_TdHairPhysicsControl::Activated', {'Target': [PLAYER + [0], NONE]}, ['pawn', 'pc', 'other'],
       [F('pc.myPawn', 'r:pawn', choices=[1, 1, 1, 0])], [], {0x20554F8: ('EnableHairRagdoll', [], 0), 0x20554E0: ('DisableHairRagdoll', [], 0)},
       code=[(0x12552D0, 0x12552FE), (0x12552A0, 0x12552CE)])
action('blur_time', 0x1258D20, 0x1258D96, 'SeqAct_TdSetTdTimeDilation', 'USeqAct_TdSetTdTimeDilation::Activated', {}, [],
       [F('self.DesiredTimeDilation', 'f', -5, 1200, edges=[0, .1, 1, 1000]), F('info.TdTimeDilation', 'f', 0, 1), F('self.OutputLinks[0].bDisabled', 'b', choices=[0, 0, 0, 1]),
        F('self.OutputLinks[0].bHasImpulse', 'b', choices=[0])], [('info.TdTimeDilation', 'f')], pins=1, more={'info': 'WorldInfo'}, arrays={'self.OutputLinks': 1}, host='blur_time',
       globals={0x1FFBCA4: 0}, stubs={0xB822C0: Stub('GetWorldInfo', 0, lambda m, *a: m.objects['info'])}, ignored={'self.OutputLinks[0].bHasImpulse': 'the common end of an action gives it in ours'})
action('ropeburn', 0x125B010, 0x125B108, 'SeqAct_TdDisarmRopeburn', 'USeqAct_TdDisarmRopeburn::DeActivated', {'PlayerPawn': [PLAYER + [0], NONE]}, ['pawn', 'pc', 'other'],
       [F('pawn.Controller', 'r:pc', choices=[1, 1, 1, 0]), F('pc.bRopeburnDisarmSucceeded', 'b'), F('self.bAutoActivateOutputLinks', 'b', choices=[1])], outs=2, pins=1, code=[(0xE053B0, 0xE053D3)])
for name, pc, cls in (('float_add', 0xE17EA0, 'SeqAct_AddFloat'), ('float_subtract', 0xE18B50, 'SeqAct_SubtractFloat')):
    action(name, pc, pc + 0x3D, cls, f'U{cls}::Activated', {}, [],
           [*[F(f'self.Value{x}', 'f', -50, 50, edges=[0, .5, 1, 1.5, 2.5]) for x in 'AB'], F('self.OutputLinks[0].bHasImpulse', 'b', choices=[0])],
           [('self.FloatResult', 'f'), ('self.IntResult', 'i')], pins=1, arrays={'self.OutputLinks': 1},
           ignored={'self.OutputLinks[0].bHasImpulse': 'the common end of an action gives it in the port'})

# The guards.
ALIVE = F('bot.Health', 'i', choices=[100])
MIND = [F('bot.myController', 'r:ctrl', choices=[1, 1, 1, 0]), F('bot.bDeleteMe', 'b', choices=[0]), F('ctrl.bDeleteMe', 'b', choices=[0])]
action('mute', 0x12591F0, 0x1259356, 'SeqAct_TdMuteAI', 'USeqAct_TdMuteAI::Activated', {}, ['bot', 'ctrl', 'other', 'heli', 'pilot'],
       [*MIND, F('heli.Controller', 'r:pilot', choices=[1, 1, 0]), *[F(f'{x}.bDeleteMe', 'b', choices=[0]) for x in ('heli', 'pilot')], *[F(f'self.Targets[{n}]', k) for n, k in ((0, 'r:bot'), (1, 'r:heli'), (2, 'r:other'))]], [],
       {0x20559BC: ('OnMute', ['bMute'], 0)}, arrays={'self.Targets': 3}, host='action_targets')
# The class of the guard, for the code that walks the classes itself.
IS_BOT = {'blocks': {'class': 16}, 'lists': {'bot.Class': ('class', 0)}, 'globals': {0x205635C: lambda m: m.spans_by_label['class']}}


def no_start(v, r):
    if not v['self.bStartedAnimation']:
        v['self.InputLinks[0].bHasImpulse'] = 0  # the update starts it then: the case of Activated
    if not v['self.Targets[0]']:
        v['self.InputLinks[1].bHasImpulse'] = 0  # the PC ends the program


def controller_gone(v, r):
    if not v['bot.myController']:
        v['self.bAborted'] = 1  # 00e083c0, from the end of an actor


GRENADE = {0x205596C: ('IsThrowingKismetTriggeredGrenade', [], 1)}
action('grenade_wait', 0x1258C10, 0x1258C60, 'SeqAct_AIThrowGrenade', 'USeqAct_AIThrowGrenade::UpdateOp, then USeqAct_Latent::DeActivated', {}, ['bot', 'ctrl'],
       [*MIND, ALIVE, F('self.Targets[0]', 'r:bot', choices=[1]), F('self.bAborted', 'b'), F('answer.IsThrowingKismetTriggeredGrenade', 'i', choices=[0, 1])], [('ret', 'b'), ('self.bAborted', 'b')],
       GRENADE, arrays={'self.Targets': 1}, outs=2, pins=1, ret='i', args=[0], code=[(0x1254660, 0x12546A0), (0xE053B0, 0xE053D3), (0xE08420, 0xE0846E)], then=[0xE08420], host='update_targets', shape=controller_gone)
action('play_animation', 0x12596D0, 0x125990D, 'SeqAct_TdAIPlayAnimation', 'USeqAct_TdAIPlayAnimation::UpdateOp, then USeqAct_Latent::DeActivated', {}, ['bot', 'ctrl', 'other'],
       [*MIND, F('ctrl.myPawn', 'r:bot', choices=[1]), F('ctrl.bAnimationPlaybackInterrupted', 'b'), F('self.Targets[0]', 'r:bot', choices=[1, 1, 1, 0]), F('self.bAborted', 'b', choices=[0, 0, 0, 1]),
        F('self.bStartedAnimation', 'b', choices=[1]), F('self.bStoppedAnimation', 'b', choices=[0]), F('self.bDisableCollision', 'b', choices=[0]),
        F('answer.IsInAnimationPlaybackState', 'i', choices=[0, 1])], [('ret', 'b'), ('self.bAborted', 'b'), ('self.bStartedAnimation', 'b'), ('self.bStoppedAnimation', 'b')],
       {0x2055964: ('IsInAnimationPlaybackState', [], 1), 0x20559D4: ('OnStopCustomAnimation', [], 0)}, arrays={'self.Targets': 1}, outs=2, ret='i', args=[0],
       code=[(0x1258B80, 0x1258C0E), (0xE08420, 0xE0846E)], then=[0xE08420], host='update_targets', shape=no_start, **IS_BOT)


def place_of(label, near):
    return [F(f'{label}.Location+{4 * n}', 'f', -near, near) for n in range(3)]


def spoke(m):
    at, count = struct.unpack('<Ii', m.uc.mem_read(m.spans_by_label['list'], 8))
    who = struct.unpack('<I', m.uc.mem_read(at, 4))[0] if count else 0
    for label in ('guard1', 'guard2'):
        m.log[f'spoke.{label}'] = int(who == m.objects[label])


CASES.append(Case('speaker', 0x1259A60, 0x1259C53, 'src/core/audio_runtime.cpp:me_sound_speaker',
    {'self': 'SeqAct_TdPlaySoundOnRandomAI', 'info': 'WorldInfo', 'pc': 'TdPlayerController', 'ai1': 'TdAIController', 'ai2': 'TdAIController', 'faith': 'TdPlayerPawn', 'guard1': 'TdBotPawn', 'guard2': 'TdBotPawn'},
    [F('self.MinDistanceToPlayer', 'f', 0, 1000), F('self.MaxDistanceToPlayer', 'f', 500, 5000), *place_of('faith', 2000), *place_of('guard1', 3000), *place_of('guard2', 3000),
     F('info.ControllerList', 'r:ai1', choices=[1]), F('ai1.NextController', 'r:pc', choices=[1]), F('pc.NextController', 'r:ai2', choices=[1, 1, 0]), F('ai2.NextController', 'r:ai1', choices=[0]),
     F('pc.Pawn', 'r:faith', choices=[1]), F('ai1.Pawn', 'r:guard1', choices=[1]), F('ai2.Pawn', 'r:guard2', choices=[1])],
    [('spoke.guard1', 'i'), ('spoke.guard2', 'i')], title='USeqAct_TdPlaySoundOnRandomAI::vf_188, who speaks', args=[lambda m: 0, lambda m: m.spans_by_label['list']], host_args=[], after=spoke,
    blocks={'list': 12, 'room': 64, 'player class': 64, 'guard class': 64}, readable=['list', 'room', 'player class', 'guard class'], scratch={'list': 12, 'room': 64},
    lists={'pc.Class': ('player class', 0), 'ai1.Class': ('guard class', 0), 'ai2.Class': ('guard class', 0)},
    globals={**ALLOCATOR['globals'], 0x1FFBCA4: 0, 0x2055E30: lambda m: m.spans_by_label['player class'], 0x205605C: lambda m: m.spans_by_label['guard class']}, tables=ALLOCATOR['tables'],
    stubs={0xB822C0: Stub('GetWorldInfo', 0, lambda m, *a: m.objects['info']), 0xE06650: Stub('USequenceObject::GetWorldInfo', 0, lambda m, *a: m.objects['info']),
           0xBA4980: Stub('the player of a controller', 0, lambda m, this, args: this), 0xB5F780: Stub('the player of a guard', 0, lambda *a: 0), 0x10DC290: Stub('room for an array', 1, lambda *a: 8),
           0x404330: Stub('more room', 3, lambda m, *a: m.spans_by_label['room']), 0x404320: Stub('give memory back', 1, lambda *a: 0)}))


def rand(m, this, args):
    seed = m.log['rand'] = (m.log.get('rand', m.log['values']['seed']) * 214013 + 2531011) & 0xFFFFFFFF
    return seed >> 16 & 32767


CROWD = ['walker0', 'walker1', 'walker2']
action('crowd_damping', 0x125AD60, 0x125AEE2, 'SeqAct_TdSetCrowdVelDamping', 'USeqAct_TdSetCrowdVelDamping::Activated', {'Target': [[1, 6, 6, 6], [0, 0, 6]]}, ['other'],
       [F('seed', 'i', 0, 2000000000), F('self.MinDamping', 'f', 0, 1), F('self.MaxDamping', 'f', 0, 2), F('other.Spawner', 'r:spawner', choices=[1, 1, 1, 0]),
        *[F(f'spawner.SpawnedList[{n}]', f'r:{x}', choices=[1, 1, 0]) for n, x in enumerate(CROWD)]],
       [('spawner.MinVelDamping', 'f'), ('spawner.MaxVelDamping', 'f'), *[(f'{x}.VelDamping', 'f') for x in CROWD]], pins=1, arrays={'spawner.SpawnedList': 3},
       more={'other': 'CrowdAgent', 'spawner': 'SeqAct_CrowdSpawner', **{x: 'CrowdAgent' for x in CROWD}}, stubs={0xFBE4A0: is_one_of('other'), 0x131173E: Stub('rand', 0, rand)}, globals={0x1A8B7C8: 0x131173E})
ENDS = dict(outs=1, pins=1, ret='i', args=[0], then=[0xE07F60], host='step')
ALONE = F('self.ParentSequence', 'r:seq', choices=[1])
STATE = [F('self.bLatentExecution', 'b', choices=[1]), F('self.bActive', 'b', choices=[0]), F('self.ActivateCount', 'i', choices=[0])]  # of the engine
AUTO = F('self.bAutoActivateOutputLinks', 'b', choices=[1])
action('used_step', 0x1254E00, 0x1254E0E, 'SeqEvent_TdUsed', 'USeqEvent_TdUsed::UpdateOp', {}, [], [F('self.bInteract', 'b')], [('ret', 'b')], outs=0, pins=0, ret='i', args=[0], host='step')
CASES.append(Case('fade_step', 0x1258DA0, 0x1258DE8, 'src/core/me_fade.cpp:me_fade_node_ended', {'self': 'SeqAct_TdFadeEffect', 'pawn': 'TdPlayerPawn', 'hud': 'TdHUD'},
    [F('self.PlayerPawn', 'r:pawn', choices=[1, 1, 0]), F('self.TargetDisplay', 'r:hud', choices=[1, 1, 0]), F('self.bFadeCompleted', 'b'), F('self.OutputLinks[0].bHasImpulse', 'b'), F('self.OutputLinks[0].bDisabled', 'b', choices=[1])],
    [('ret', 'b')], title='USeqAct_TdFadeEffect::UpdateOp', args=[0], ret='i', host_args=[], arrays={'self.OutputLinks': 1}, elements={'self.OutputLinks': OUT}))
action('tutorial_message', 0x125EC40, 0x125EC8F, 'SeqAct_TdTutorialMessage', 'USeqAct_TdTutorialMessage::UpdateOp', {}, [], [F('info.Pauser', 'r:rep', choices=[0]), F('self.bAutoActivateOutputLinks', 'b', choices=[0]), *STATE], [('ret', 'b')],
       more={'info': 'WorldInfo', 'rep': 'PlayerReplicationInfo', 'seq': 'Sequence'}, stubs={0xB822C0: Stub('GetWorldInfo', 0, lambda m, *a: m.objects['info']), FIND: Stub('find', 3, lambda *a: 1), RUN: Stub('BeginShowTutorialMessage', 3, lambda *a: 0)},
       globals={0x1FFBCA4: 0, 0x2055B4C: 0, 0x2055B50: 0}, code=[(0xE07F60, 0xE07FC0)], note='outputs only: the HUD of the port shows the message when the action starts', **ENDS)
action('tutorial_completed', 0x125EB50, 0x125EB59, 'SeqAct_TdTutorialCompleted', 'USeqAct_TdTutorialCompleted::UpdateOp', {}, [], [F('self.bFinished', 'b'), F('self.bAutoActivateOutputLinks', 'b'), ALONE, *STATE], [('ret', 'b')],
       more={'seq': 'Sequence'}, code=[(0xE07F60, 0xE07FC0)], ours='src/core/kismet.cpp:run_native_update', note='with the end of an action, which raises its outputs', **ENDS)
action('throw_grenade', 0x1254EC0, 0x1254F04, 'SeqAct_AIThrowGrenade', 'USeqAct_AIThrowGrenade::Activated', {}, ['bot'],
       [F('self.GrenadeTargetArea', 'r:area', choices=[1, 1, 0]), ALONE, AUTO, *STATE], [], {0x2055A94: ('ThrowGrenade', [], 0)}, pins=1,
       arrays={'self.Targets': 0}, more={'area': 'TdGrenadeTargetArea', 'seq': 'Sequence'}, host='start_targets')


# What a level takes with it. The PC destroys an actor through 00c14120; a guard that goes leaves the list of the team.
def destroy(m, this, args):
    actor = args[0]
    label = next((k for k, v in m.objects.items() if v == actor), None)
    if not actor:
        return 1
    m.log[f'gone.{label}'] = 1
    if label in ('guard0', 'guard1', 'guard2') and 'team' in m.objects:
        at, count, room = struct.unpack('<3i', m.uc.mem_read(m.objects['team'] + 0x1C8, 12))
        mine = m.objects['mind' + label[-1]]
        left = [x for x in struct.unpack(f'<{count}I', m.uc.mem_read(at & 0xFFFFFFFF, 4 * count)) if x != mine] if count else []
        m.uc.mem_write(at & 0xFFFFFFFF, struct.pack(f'<{len(left)}I', *left))
        m.uc.mem_write(m.objects['team'] + 0x1CC, struct.pack('<i', len(left)))
    return 1


def drop_list(m, this, args):  # FArray::Remove of an array of pointers
    at, count, room = struct.unpack('<Iii', m.uc.mem_read(this, 12))
    rows = list(struct.unpack(f'<{count}I', m.uc.mem_read(at, 4 * count)))
    del rows[args[0]:args[0] + args[1]]
    m.uc.mem_write(at, struct.pack(f'<{len(rows)}I', *rows))
    m.uc.mem_write(this + 4, struct.pack('<i', len(rows)))
    return 0


def refill(owner, offset, labels):
    """The list as it was, for the next row: the stubs wrote it behind the back of the machine."""
    def after(m):
        at = struct.unpack('<I', m.uc.mem_read(m.objects[owner] + offset, 4))[0]
        m.uc.mem_write(m.objects[owner] + offset + 4, struct.pack('<i', 3))
        if owner == 'team':
            m.uc.mem_write(at, struct.pack('<3I', *(m.objects[x] for x in labels)))
    return after


GONE = ('bDeleteMe', 'bStatic', 'bNoDelete')
GUARDS = ['guard0', 'guard1', 'guard2']
TEAM = {'team': 'AITeam', **{x: 'TdBotPawn' for x in GUARDS}, **{f'mind{n}': 'TdAIController' for n in range(3)}}
LEAVES = {0xC14120: Stub('UWorld::DestroyActor', 3, destroy)}
for name, pc, end, cls, title in (('factory_leaves', 0x1254E30, 0x1254E64, 'SeqAct_TdActorFactory', 'USeqAct_TdActorFactory::CleanUp (vf_14C)'), ('team_leaves', 0x1254E70, 0x1254E9A, 'SeqVar_AITeam', 'USeqVar_AITeam::CleanUp (vf_14C)')):
    CASES.append(Case(name, pc, end, 'src/core/kismet.cpp:clean_up_level', {'self': cls, 'seq': 'Sequence', 'info': 'WorldInfo', **TEAM},
        [F('self.Team', 'r:team', choices=[1, 1, 1, 0]), *[F(f'team.Members[{n}]', f'r:mind{n}', choices=[1]) for n in range(3)], *[F(f'mind{n}.Pawn', f'r:{x}', choices=[1]) for n, x in enumerate(GUARDS)],
         *[F(f'{x}.{k}', 'b', choices=[0]) for x in ('team', *GUARDS) for k in GONE], *[F(f'mind{n}.bDeleteMe', 'b', choices=[0]) for n in range(3)], *([F('self.DeferState', 'i', choices=[0])] if 'Factory' in cls else [])],
        [(f'gone.{x}', 'i') for x in ('team', *GUARDS)] + ([('self.Team', 'r:team')] if 'Factory' in cls else []), title=title, args=[], host_args=[], host='level_leaves', outer={'seq': 'info'}, arrays={'team.Members': 3}, after=refill('team', 0x1C8, ['mind0', 'mind1', 'mind2']),
        stubs=LEAVES, code=[(0x122C4B0, 0x122C4F2)], globals={0x1FFBCA4: 0}, scratch={}))
CASES.append(Case('choppers_leave', 0x1259170, 0x12591E6, 'src/core/kismet.cpp:clean_up_level', {'self': 'SeqAct_TdHelicopterFactory', 'seq': 'Sequence', 'info': 'WorldInfo', **{x: 'TdVehicle_Helicopter' for x in GUARDS}},
    [F(f'self.SpawnedChoppers[{n}]', f'r:{x}', choices=[1, 1, 1, 0]) for n, x in enumerate(GUARDS)] + [F(f'{x}.{k}', 'b', choices=[0]) for x in GUARDS for k in GONE], [(f'gone.{x}', 'i') for x in GUARDS], title='USeqAct_TdHelicopterFactory::CleanUp (vf_14C)', args=[], host_args=[],
    host='level_leaves', outer={'seq': 'info'}, arrays={'self.SpawnedChoppers': 3}, after=refill('self', 0x11C, ()), stubs={**LEAVES, 0x10DE6C0: Stub('FArray::Remove', 4, drop_list)}, globals={0x1FFBCA4: 0}))


action('factory_ends', 0x1254E10, 0x1254E28, 'SeqAct_TdActorFactory', 'USeqAct_TdActorFactory::DeActivated', {}, [], [F('self.bIsSpawning', 'b'), F('self.SpawnedCount', 'i', 0, 9), F('self.DeathCount', 'i', 0, 9)],
       [('self.bIsSpawning', 'b'), ('self.SpawnedCount', 'i'), ('self.DeathCount', 'i')], pins=0, host='factory_ends', code=[(0xE06BA0, 0xE06BA8)])
action('everyone_died', 0x1258A60, 0x1258A86, 'SeqAct_TdActorFactory', 'USeqAct_TdActorFactory::EveryoneDied', {}, [], pins=0, outs=3, host='everyone_died')
action('cutscene_actors', 0x1259DA0, 0x1259ED4, 'SeqAct_TdIntoCutscene', 'USeqAct_TdIntoCutscene::Activated', {'Destination': [[1, 3, 6, 6], [0, 2, 6]], 'Target': [PLAYER, NONE]}, ['pawn', 'pc', 'other'],
       [F(f'{x}.bDeleteMe', 'b', choices=[0]) for x in ('pawn', 'pc', 'other')], [('self.DestinationActor', 'r:other'), ('self.PlayerPawn', 'r:pawn')], pins=0, host='cutscene_actors', stubs={0x42DB40: is_one_of('pawn', 'pc', 'other'), 0x404330: Stub('empty an array', 3, lambda *a: 0)})
LANGUAGES = ['int', 'fra', 'deu', 'esn', 'ita']


def same_text(m, this, args):
    a, b = struct.unpack('<2I', m.uc.mem_read(m.uc.reg_read(ESP) + 4, 8))
    return int(LANGUAGES[a - 0x7000] != {0x1D0DAEC: 'int', 0x1D0DAF4: 'fra'}[b])


action('case_language', 0x1258DF0, 0x1258E72, 'SeqCond_TdCaseLanguage', 'USeqCond_TdCaseLanguage::Activated', {}, [], [F('language', 'i', choices=[0, 1, 2, 3, 4])], pins=0, outs=3, host='case_language',
       stubs={0x1101AD0: Stub('the language of the game', 0, lambda m, *a: 0x7000 + m.log['values']['language']), 0x1311750: Stub('compare texts', 0, same_text)}, globals={0x1A8B850: 0x1311750})
STARTS = ['PlayRate', 'BlendInTime', 'BlendOutTime', 'bUseRootMotion', 'bUseRootRotation', 'bLoopAnimation', 'FinalAnimationState', 'OverrideAll']


def starts(m, this, args):
    for name, v in zip(STARTS, args[2:]):
        m.log[f'event.OnStartCustomAnimation.{name}'] = v
    m.log['event.OnStartCustomAnimation'] = m.log.get('event.OnStartCustomAnimation', 0) + 1
    return 0


def turned(m, this, args):  # UWorld::MoveActor without a move: the new rotation is taken
    m.uc.mem_write(args[0] + 0xF4, bytes(m.uc.mem_read(args[2], 12)))
    return 1


TURN = [f'{f}+{4 * n}' for f in ('Rotation', 'DesiredRotation') for n in range(3)]
action('animation_starts', 0x1259360, 0x12596C1, 'SeqAct_TdAIPlayAnimation', 'USeqAct_TdAIPlayAnimation::Activated, the start of the guards', {}, ['bot', 'ctrl'],
       [F('bot.myController', 'r:ctrl', choices=[1, 1, 1, 0]), *MIND[1:], F('ctrl.myPawn', 'r:bot', choices=[1]), F('self.Targets[0]', 'r:bot', choices=[1]), F('bot.Mesh', 'r:mesh', choices=[1]),
        *[F(f'self.AnimationName+{n}', 'i', choices=[0]) for n in (0, 4)], F('self.PlayRate', 'f', .1, 3), F('self.BlendInTime', 'f', 0, 1), F('self.BlendOutTime', 'f', 0, 1), F('self.FinalAnimationState', 'y', 0, 5),
        *[F(f'self.{k}', 'b') for k in ('bUseRootMotion', 'bUseRootRotation', 'bLoopAnimation', 'bOverrideRotation', 'bForcePlay', 'bStartedAnimation', 'bStoppedAnimation')],
        *[F(f'self.{k}', 'b', choices=[0]) for k in ('bDisableCollision', 'bOverridePosition')], *[F(f'self.PawnRotation+{4 * n}', 'i', -32768, 65535) for n in range(3)], *[F(f'bot.{k}', 'i', -32768, 65535) for k in (*TURN, 'LegRotation')]],
       [('self.bStartedAnimation', 'b'), ('self.bStoppedAnimation', 'b'), *[(f'bot.{k}', 'i') for k in (*TURN, 'LegRotation')], ('event.OnStartCustomAnimation', 'i'),
        *[(f'event.OnStartCustomAnimation.{k}', 'i') for k in STARTS]], pins=0, arrays={'self.Targets': 1, 'self.AdditionalAnimSets': 0}, more={'mesh': 'TdSkeletalMeshComponent'}, host='animation_starts', ours='src/core/me_training.cpp:start_me_action_anim',
       stubs={0xD18FA0: Stub('update the animations', 0, lambda *a: 0), 0xC12050: Stub('UWorld::MoveActor', 5, turned), 0x12553D0: Stub('OnStartCustomAnimation', 10, starts)}, note='not compared: a new place and the collision of the guard', blocks=IS_BOT['blocks'], lists=IS_BOT['lists'], globals={**IS_BOT['globals'], 0x1FFBCA4: 0})


def sign_store(m, this, args):
    """The map of the subtitles that run: takes the record with its lines, one more place is kept for the end."""
    room, lines = m.spans_by_label['shown'], m.spans_by_label['lines']
    m.uc.mem_write(room, bytes(m.uc.mem_read(args[1], 0xC)) + struct.pack('<3iI', lines, m.log['lines'], 8, 0))
    m.log['event.shown'] = 1
    return room


def sign_copy(m, this, args):
    at, count, _ = struct.unpack('<Iii', m.uc.mem_read(args[0], 12))
    m.log['lines'], lines = count, m.spans_by_label['lines']
    m.uc.mem_write(lines, bytes(m.uc.mem_read(at, 16 * count)))
    m.uc.mem_write(this, struct.pack('<Iii', lines, count, count))
    return this


def sign_end(m, this, args):
    m.uc.mem_write(this + 4, struct.pack('<i', m.log['lines'] + 1))
    return m.log['lines']


def sign_shown(m):
    if not m.log.get('event.shown'):
        return
    _, m.log['event.priority'], wrap, _, count, _, m.log['event.translation'] = struct.unpack('<7I', m.uc.mem_read(m.spans_by_label['shown'], 28))
    m.log['event.wrap'] = wrap & 1
    for n in range(count):
        m.log[f'event.time.{n}'] = struct.unpack('<I', m.uc.mem_read(m.spans_by_label['lines'] + 16 * n + 12, 4))[0]


def in_order(v, r):
    times = sorted((v[f'self.Subtitles[{n}].Time'] for n in range(3)), key=lambda x: real(x))
    for n, t in enumerate(times):
        v[f'self.Subtitles[{n}].Time'] = t if n else 0


action('sign_subtitle', 0x125F060, 0x125F319, 'SeqAct_TdTriggerSubtitle', 'USeqAct_TdTriggerSubtitle::Activated', {}, [],
       [F('language', 'i', choices=[0, 1]), F('engine.bSubtitlesEnabled', 'b'), F('engine.bSubtitlesForcedOff', 'b', choices=[0]), F('self.Priority', 'f', .1, 5, edges=[0], far=False),
        F('self.Duration', 'f', .5, 9, edges=[0], far=False), F('self.bManualWordWrap', 'b'), *[F(f'self.Subtitles[{n}].Time', 'f', 0, 8, edges=[0], far=False) for n in range(3)]],
       [('event.shown', 'i'), ('event.priority', 'f'), ('event.wrap', 'i'), ('event.translation', 'i'), *[(f'event.time.{n}', 'f') for n in range(4)]], pins=0, arrays={'self.Subtitles': 3}, near={'event.time.2': 1e-6, 'event.time.3': 1e-6},
       elements={'self.Subtitles': 'Engine.SoundNodeWave.SubtitleCue'}, more={'engine': 'GameEngine'}, blocks={'manager': 64, 'shown': 64, 'lines': 128}, readable=['shown', 'lines'], scratch={'shown': 64, 'lines': 128, 0: 4}, code=[(0xF94E60, 0xF95016)], after=sign_shown, shape=in_order,
       globals={0x1FF8B20: lambda m: m.objects['engine'], 0x1FFBCA4: 0, 0x1A8B850: 0x1311750}, host='sign_subtitle', ours='src/core/kismet.cpp:trigger_subtitle',
       stubs={0xF95CA0: Stub('the subtitles', 0, lambda m, *a: m.spans_by_label['manager']), 0xCAAF90: Stub('read the name of a text', 2, lambda *a: 0), 0xCA9030: Stub('forget it', 0, lambda *a: 0),
              0x1101AD0: Stub('the language of the game', 0, lambda m, *a: 0x7000 + m.log['values']['language']), 0x1311750: Stub('compare texts', 0, lambda m, *a: int(m.log['values']['language'] != 0)),
              0xF93A00: Stub('copy the lines', 1, sign_copy), 0x86BCF0: Stub('forget the lines', 0, lambda *a: 0), 0xB83190: Stub('the time of the world', 0, lambda *a: 0., 'f'), 0xF94D10: Stub('keep it', 2, sign_store),
              0x40ADC0: Stub('one more line', 3, sign_end), 0x412520: Stub('make a text', 1, lambda m, this, a: m.uc.mem_write(this, bytes(12)) or this), 0x44D910: Stub('take a text', 1, lambda *a: 0)},
       note='the texts and the clock are not compared, a line that has no time is; the first line is at 0 as in the 36 signs of the game')


def next_room(m, this=0, args=()):
    if args and args[0]:
        return args[0]
    at = m.log['room'] = m.log.get('room', m.spans_by_label['room'] - 64) + 64
    return at


MORE = {**ROOM, 0x10DC290: Stub('room for an array', 1, lambda *a: 16), 0x404330: Stub('more room', 3, next_room)}


# 0125c030 as a whole: the clock of the action from the cue. What it tells the controller is the case sound_places and a unit case.
WAVES = [f'wave{n}' for n in range(3)]
PLAYED = ['FadeInTime', 'VolumeMultiplier', 'PitchMultiplier', 'LowPassMultiplier', 'OcclusionCheckInterval', 'OcclusionVolumeDuckLevel', 'OcclusionFilterDuckLevel', 'OcclusionFadeTime']
action('play_sound', 0x125C030, 0x125C6FA, 'SeqAct_TdPlaySound', 'USeqAct_TdPlaySound::Activated, how long it lasts', {'Target': [PLAYER, NONE]}, ['pawn', 'pc', 'other'],
       [F('self.PlaySound', 'r:cue', choices=[1]), F('self.ExtraDelay', 'f', 0, 5, edges=[0], far=False), F('self.SoundDuration', 'f', 0, 9), F('self.bSuppressSubtitles', 'b'), F('self.bStopped', 'b'), *[F(f'self.{k}', 'f', 0, 2) for k in PLAYED], F('level.TimeDilation', 'f', .05, 1, edges=[1], far=False),
        F('cue.FirstNode', 'r:mixer', choices=[1, 1, 1, 0]), *[F(f'mixer.ChildNodes[{n}]', f'r:{w}', choices=[1, 1, 0]) for n, w in enumerate(WAVES)], *[F(f'{w}.Duration', 'f', 0, 60, far=False) for w in WAVES],
        F('pc.myPawn', 'r:pawn', choices=[1, 1, 0]), F('pc.Pawn', 'r:pawn', choices=[1, 1, 0]), F('level.ControllerList', 'r:pc', choices=[1, 1, 0]), F('pc.NextController', 'r:pc', choices=[0]), LIVE], [('self.SoundDuration', 'f'), ('self.bStopped', 'b')], outs=1, pins=1,
       arrays={'mixer.ChildNodes': 3, **{f'{w}.ChildNodes': 0 for w in WAVES}}, more={'cue': 'SoundCue', 'mixer': 'SoundNodeMixer', 'level': 'WorldInfo', **{w: 'SoundNodeWave' for w in WAVES}}, shape=lambda v, r: v.update({'self.InputLinks[0].bHasImpulse': 1}), host='play_sound', ignored={'self.InputLinks[0].bHasImpulse': 'the sequence clears the inputs of an action in ours'}, ours='src/core/kismet.cpp:td_play_sound_activated',
       code=[(0x125BE60, 0x125C025), (0x1259910, 0x1259A34), (0x1259A40, 0x1259A56)], blocks={'pc class': 64, 'actor class': 64, 'room': 512}, readable=['room', 'pc class', 'actor class'], lists={'pc.Class': ('pc class', 0), 'pawn.Class': ('actor class', 0), 'other.Class': ('actor class', 0)}, scratch={'room': 512, 0: 4},
       globals={0x1FFBCA4: 0, 0x2055570: 1, 0x2055574: 0, 0x1FFBE4C: lambda m: m.spans_by_label['pc class']},
       stubs={0xB822C0: Stub('GetWorldInfo', 0, lambda m, *a: m.objects['level']), 0xE1BFA0: Stub('USequenceOp::GetVectorVars', 2, lambda *a: 0), 0x42DB40: Stub('cast to an actor', 0, lambda m, this, a: struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ESP) + 4, 4))[0]),
              0xB5F780: Stub('its player controller', 0, lambda *a: 0), 0xBA4980: Stub('its player controller', 0, lambda m, this, a: this), FIND: Stub('find a script function', 3, lambda *a: 1), RUN_ACTOR: Stub('run a script function', 3, lambda *a: 0),
              **MORE, 0x4DF380: Stub('cast to a wave', 0, lambda m, this, a: next((m.objects[w] for w in WAVES if m.objects[w] == struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ESP) + 4, 4))[0]), 0)), 0x10DE6C0: Stub('FArray::Remove', 4, drop_list)})


def sound_list(m):
    """GetObjectVars gives the place of each value: here the places in the list of the action."""
    at = struct.unpack('<I', m.uc.mem_read(m.objects['self'] + m.layout.fields('SeqAct_TdPlaySound')['Targets'][0], 4))[0]
    room = m.spans_by_label['places']
    m.uc.mem_write(room, struct.pack('<Iii3I', room + 12, 3, 3, *[at + 4 * n for n in range(3)]))
    m.uc.mem_write(m.spans_by_label['list'], bytes(12))


def sound_places(m):
    at, count, _ = struct.unpack('<Iii', m.uc.mem_read(m.spans_by_label['list'], 12))
    found = [x for x in struct.unpack(f'<{count}I', m.uc.mem_read(at, 4 * count)) if x]  # the caller leaves out what is not an actor
    for n in range(3):
        m.log[f'place.{n}'] = next((i + 1 for i, label in enumerate(('pawn', 'pc', 'ctrl', 'other')) if n < len(found) and m.objects[label] == found[n]), 0)


CASES.append(Case('sound_places', 0x1259A40, 0x1259A56, 'src/core/audio_runtime.cpp:sound_targets', {'self': 'SeqAct_TdPlaySound', 'pawn': 'TdPlayerPawn', 'pc': 'TdPlayerController', 'ctrl': 'TdAIController', 'other': 'TdPickup'},
    [F(f'self.Targets[{n}]', f'r:{x}', choices=[1, 1, 1, 0]) for n, x in enumerate(('pc', 'ctrl', 'other'))] + [F('pc.Pawn', 'r:pawn', choices=[1, 0]), F('ctrl.Pawn', 'r:pawn', choices=[1, 0])], [(f'place.{n}', 'i') for n in range(3)],
    title='USeqAct_TdPlaySound::vf_188, on whom the sound is', args=[lambda m: m.spans_by_label['places'], lambda m: m.spans_by_label['list']], host_args=[], setup=sound_list, after=sound_places, code=[(0x1259910, 0x1259A34)],
    arrays={'self.Targets': 3}, blocks={'places': 24, 'list': 12, 'room': 256, 'controller class': 64, 'actor class': 64}, readable=['places', 'list', 'room', 'controller class', 'actor class'], scratch={'list': 12, 'room': 256},
    lists={'pc.Class': ('controller class', 0), 'ctrl.Class': ('controller class', 0), 'other.Class': ('actor class', 0)}, stubs=MORE, tables=ALLOCATOR['tables'],
    globals={**ALLOCATOR['globals'], 0x1FFBE4C: lambda m: m.spans_by_label['controller class']}))
