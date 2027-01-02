"""The head of a policeman: what he looks at, and when he blinks. Read at the end of cases.py."""
from cases import *

EYES, LIDS = ('EyeControl', 'LeftEyeControl', 'RightEyeControl'), [f'{s}{h}EyelidControl{n}' for n in ('', '2') for s in ('Left', 'Right') for h in ('Up', 'Low')]
STRENGTH = ('StrengthTarget', 'BlendTimeToGo', 'ControlStrength')
AIMED = ('HeadOffsetYawControl', 'HeadOffsetPitchControl', *LIDS)


def bone(m, this, args):
    """The turn of the chest: only the axis that is read."""
    m.uc.mem_write(args[0] + 0x20, struct.pack('<3I', *(m.log['values'][f'breast+{4 * k}'] for k in range(3))))
    return args[0]


def eye(m, this, args):
    m.uc.mem_write(args[0], struct.pack('<3I', *(m.log['values'][f'sight+{4 * k}'] for k in range(3))))
    return args[0]


def watches(v, r):
    """The eyes are above him and what he sees is around. Half of the time he already looks at it."""
    yaw, lean = r.uniform(-math.pi, math.pi), r.uniform(-.5, .5)
    for k, x in enumerate((math.cos(yaw) * math.cos(lean), math.sin(yaw) * math.cos(lean), math.sin(lean))):
        v[f'breast+{4 * k}'] = bits(x)
    at = [real(v[f'pawn.Location+{4 * k}']) for k in range(3)]
    for k, x in enumerate((r.uniform(-20, 20), r.uniform(-20, 20), r.uniform(20, 90))):
        v[f'sight+{4 * k}'] = bits(at[k] + x)
    turn, far = yaw + r.choice((r.uniform(-math.pi, math.pi), r.uniform(-.9, .9))), r.choice((80, 400, 3000))
    if r.random() < .8:
        for key in ('manager.PlayerViewLocation', 'actor.Location', 'self.PointOfInterest'):
            for k, x in enumerate((math.cos(turn) * far, math.sin(turn) * far, r.uniform(-300, 300))):
                v[f'{key}+{4 * k}'] = bits(at[k] + x)


case('head_focus', 0x1227270, 0x12275AB, 'src/core/me_training.cpp:head_focus',
     {'self': 'TdHeadFocusHandler', 'control': 'TdHeadControl', 'pawn': 'TdBotPawn', 'bot': 'TdAIController', 'manager': 'TdAIManager', 'template': 'AITemplate', 'her': 'TdPlayerPawn', 'player': 'TdPlayerController', 'camera': 'Camera',
      'actor': 'Actor', 'mesh': 'TdSkeletalMeshComponent', **{k: 'TdSkelControlHeadAim' for k in AIMED}, **{k: 'TdSkelControlLookAt' for k in EYES}},
     [F('pawn.bDeleteMe', 'b', choices=[0]), F('control.bInitialized', 'b', choices=[0, 1, 1, 1, 1, 1, 1]), F('self.bIsActivated', 'b', choices=[0, 1, 1, 1, 1]), F('self.FocusActor', 'r:actor', choices=[0, 0, 1]), F('self.FocusPlayer', 'r:her', choices=[0, 1, 1, 1]),
      F('her.Controller', 'r:player', choices=[0, 1, 1, 1, 1]), F('bot.AIManager', 'r:manager', choices=[0, 1, 1, 1, 1, 1, 1]), *axes('self.ActorOffset', -90, 90, far=False),
      *[x for k in ('actor.Location', 'manager.PlayerViewLocation', 'self.PointOfInterest', 'pawn.Location') for x in axes(k, -5000, 5000, far=False)], *axes('breast', -1, 1, far=False), *axes('sight', -5000, 5000, far=False),
      *[F(f'pawn.Rotation+{4 * k}', 'i', -70000, 70000, choices=c) for k, c in enumerate(([0, 0, 900], None, [0]))], *[F(f'self.HeadOffset+{4 * k}', 'i', -9000, 9000) for k in range(3)],
      F('pawn.MovementState', 'y', 0, 90, choices=[1, 1, 2, 41, 42, 45, 15, 0]), F('pawn.CurrentWalkingState', 'y', 0, 6), F('pawn.bHeadPitchAlwaysOk', 'b'),
      F('template.YawLimitActivate', 'f', 20, 90, far=False), F('template.YawLimitDrop', 'f', 40, 120, far=False), F('control.bHasEyelids', 'b'), F('control.bShouldUseEyelidControls', 'b'), F('control.bYawActivated', 'b'),
      *[F(f'{c}.{f}', 'f', choices=[bits(x) for x in xs]) for c in (*AIMED, *EYES) for f, xs in zip(STRENGTH, ((0., 1.), (0., .1, .3), (0., .4, 1.)))],
      *[x for c in EYES for x in axes(f'{c}.TargetLocation', -5000, 5000, far=False)]],
     [*[(f'{k}+{4 * n}', 'f') for k in ('self.PointOfInterest', *[f'{c}.TargetLocation' for c in EYES]) for n in range(3)], *[(f'self.HeadOffset+{4 * k}', 'i') for k in range(3)], ('control.bYawActivated', 'b'),
      *[(f'{c}.{f}', 'f') for c in (*AIMED, *EYES) for f in STRENGTH]],
     near={f'self.HeadOffset+{4 * k}': 1 for k in range(3)}, title='UTdHeadFocusHandler::UpdateFocus (our name), of 0x01227930', shape=watches, host_args=[],
     refs={'self.HeadControl': 'control', 'self.AiPawn': 'pawn', 'pawn.myController': 'bot', 'pawn.Mesh3p': 'mesh', 'bot.myTemplate': 'template', 'player.PlayerCamera': 'camera', **{f'control.{c}': c for c in (*AIMED, *EYES)}},
     code=[(0x1226440, 0x1226471), (0x1226570, 0x12265CB), (0x12266B0, 0x12267AD), (0x12267B0, 0x12267EB), (0x12267F0, 0x1226900), (0x1226900, 0x122691E), (0xEEDC30, 0xEEDC93), (0x116E670, 0x116E6CE), (0xD10650, 0xD106B5)],
     stubs={0xD19D90: Stub('a bone', 2, zero), 0xD19C70: Stub('its matrix', 2, bone), 0xD1A9D0: Stub('the eyes', 4, eye), 0x410D50: path_cast('PlayerController', 'player'), 0x415D60: Stub('the free camera', 1, zero)}, globals={a: 0 for a in (0x20562F4, 0x20562F0, 0x20562E4, 0x20562E0)},
     note='the free camera of the debug build is off')

def drawn(m, this, args):
    n = m.log['drawn'] = m.log.get('drawn', -1) + 1
    return m.log['values'][f'draw{n}'] / 32767.


def just_now(v, r):
    now = real(v['level.TimeSeconds'])
    for k in ('BlinkStartTime', 'ClosingTimeStamp', 'OpeningTimeStamp'):
        if r.random() < .7:
            v['self.' + k] = bits(now + r.uniform(-.15, .05))


LID = {f'lid{n}': k for n, k in enumerate(LIDS)}
case('eyelids_blink', 0x1226E10, 0x122708B, 'src/core/me_training.cpp:blink', {'self': 'TdHeadControl', 'pawn': 'TdBotPawn', 'bot': 'TdAIController', 'template': 'AITemplate', 'level': 'WorldInfo', **{k: 'TdSkelControlHeadAim' for k in LID}},
     [F('level.TimeSeconds', 'f', 1, 30, far=False), F('template.ShouldBlink', 'b', choices=[1]), F('self.bHasEyelids', 'b', choices=[1]), F('self.bShouldUseEyelidControls', 'b', choices=[1]), F('self.BlinkTime', 'f', choices=[bits(.05), bits(.1)]),
      F('self.BlinkingState', 'y', 0, 3), *[F(f'self.{k}', 'f', 0, 31, far=False) for k in ('BlinkStartTime', 'ClosingTimeStamp', 'OpeningTimeStamp')], F('self.ClosedFrames', 'i', 0, 3), *[F(f'draw{n}', 'i', choices=[*range(0, 32768, 431), 32767]) for n in range(2)],
      F('self.EyelidOffsetLower', 'f', choices=[0]), F('self.EyelidOffsetUpper', 'f', choices=[0]), *[F(f'template.ClosedEyeOffset{k}', 'f', choices=[0]) for k in ('Upper', 'Lower')], *[F(f'{k}.BoneTranslation+4', 'f', choices=[0]) for k in LID]],
     [('self.BlinkingState', 'y'), *[(f'self.{k}', 'f') for k in ('BlinkStartTime', 'ClosingTimeStamp', 'OpeningTimeStamp')], ('self.ClosedFrames', 'i')],
     title='UTdHeadControl::Blink (our name), of 0x01227930', args=[0], host_args=[], near={'self.BlinkStartTime': 1e-5}, shape=just_now,
     refs={'self.myPawn': 'pawn', 'pawn.myController': 'bot', 'bot.myTemplate': 'template', 'pawn.WorldInfo': 'level', **{f'self.{k}': n for n, k in LID.items()}}, code=[(0x409400, 0x409426), (0x409430, 0x409456)],
     stubs={0x421670: Stub('a random number', 0, drawn, 'f'), 0x1226630: Stub('how far the lids are shut', 2, zero)}, note='how far the lids are shut is not compared here')
