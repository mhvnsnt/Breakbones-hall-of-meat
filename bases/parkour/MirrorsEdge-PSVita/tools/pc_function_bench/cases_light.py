"""The light effects on the whole screen: the haze toward the sun, the blur of speed, the effects of the HUD in one tick."""
import struct

import pcfn
from bench import F, bits, real
from bot_pawn import FREE as MALLOC, heap, of_class
from cases import ENVELOPES, PC_SINES, SINES, axes, case, envelope_fields, zero
from pcfn import BenchFailure, Stub
from unicorn import x86_const as ux

PLACES = [bits(x) for x in (0., -238896., 213328., 287136., 61503.9922)]


def into(label):
    return Stub('memory', 2, lambda m, this, args: m.spans_by_label[label])


def memory(m):
    heap(m)
    m.uc.mem_write(m.heap + 8, struct.pack('<I', MALLOC))  # second function of its table: give memory


MADE = [f'proxy+{12 + 4 * k}' for k in range(16)]
case('haze', 0x12CD960, 0x12CDA4B, 'src/core/me_screen_light.cpp MeHaze', {'self': 'TdDirectionalHazePostProcess'},
     [*[F(f'view+{0x8C + 4 * k}', 'f', 0, 3) for k in range(13)], F('view+192', 'i', choices=[0, 1, 1, 1]), *[F(f'view+{0xC4 + 4 * k}', 'f', choices=[*PLACES, *PLACES[:1] * 6]) for k in range(3)], *[F(k, 'f', choices=[0]) for k in MADE]],
     [('ret', 'b'), *[(k, 'f') for k in MADE]], title='UTdDirectionalHazePostProcess::vf_114, the values of the haze', host_args=[], args=['&view'], ret='b', blocks={'view': 0x100, 'proxy': 0x4C},
     scratch={'proxy': 0x4C, 0: 4}, globals={0x1F78AA0: 0, 0: 0, 0x2018708: 0}, once=memory, code=[(0x12CD7A0, 0x12CD95A)], stubs={0xE76BA0: Stub('the part of every proxy', 1, lambda m, this, args: this), MALLOC: into('proxy'), 0x404320: Stub('start the memory', 0, lambda m, this, args: m.set_global(0x2018708, m.heap))})

LAST, WAY, STRENGTH = ('@02057390', '@02057394', '@02057398'), ('@02057384', '@02057388', '@0205738c'), '@02057380'


def look(m, this, args):
    """The view matrix turned round: its third row is where the camera looks."""
    at, given = m.uc.reg_read(ux.UC_X86_REG_EAX), m.log['values']
    m.uc.mem_write(at, bytes(32) + struct.pack('<8I', *[given[f'ahead+{4 * k}'] for k in range(3)], 0, *[0] * 4))
    return at


def drawing(m, this, args):
    """The first call of the drawing: the numbers are ready, the run stops there."""
    m.uc.reg_write(ux.UC_X86_REG_ESP, pcfn.STACK + pcfn.STACK_SIZE - 0x1000)
    return 0


def run(v, r):
    """She runs: the eye is where it was, moved by her speed."""
    seconds = real(v['info.DeltaSeconds']) * real(v['info.TdTimeDilation'])
    speed = r.choice((0, 200, 390, 410, 600, 719, 730, 1500))
    way = [r.uniform(-1, 1) for _ in range(3)]
    size = sum(x * x for x in way) ** .5 or 1
    for k in range(3):
        v[f'view+{0x1D0 + 4 * k}'] = bits(real(v[LAST[k]]) + way[k] / size * speed * seconds)
    if r.random() < .6:
        for k in range(3):
            v[f'ahead+{4 * k}'] = bits(way[k] / size)


def screen(m):
    at = m.spans_by_label['view']
    m.uc.mem_write(at + 0x3C, struct.pack('<2i', 1280, 720))
    m.allow(at + 0x3C, 8)
    m.allow(at + 0x1DC, 4)


case('speed_blur', 0x12D42A0, 0x12D47D5, 'src/core/me_screen_light.cpp MeSpeedBlur::step', {'info': 'WorldInfo'},
     [*[F(k, 'f', -9000, 9000) for k in LAST], *[F(k, 'f', -.6, .6) for k in WAY], F(STRENGTH, 'f', 0, 1), *axes('ahead', -1, 1), *[F(f'view+{0x1D0 + 4 * k}', 'f', -9000, 9000) for k in range(3)],
      F('info.DeltaSeconds', 'f', .008, .06, edges=[0, .001]), F('info.TdTimeDilation', 'f', choices=[bits(x) for x in (1., 1., 1., .1, .5,)]), F('proxy+16', 'f', choices=[bits(x) for x in (400., 400., 0., 300., 700.,)]),
      F('proxy+28', 'i', choices=[0, 0, 0, 1]), *[F(f'proxy+{32 + 4 * k}', 'f', -1, 1) for k in range(3)]],
     [*[(k, 'f') for k in (*LAST, *WAY, STRENGTH)]], title='FTdMotionBlurProcessSceneProxy::Render, the strength and the direction', this='proxy', host_args=[], args=[0, '&view', 0], blocks={'proxy': 0x30, 'view': 0x250}, shape=run,
     scratch={0x20573A0: 4, 0x205739C: 4, 0: 4}, globals={0x1F78AA0: 0, 0: 0, 0x20573A0: 3, 0x205739C: 0, 0x1FFBCA4: 0x3000, 0x1FFCC1C: 1280, 0x1FFCC20: 720}, code=[(0x4250E0, 0x42519E)], setup=screen,
     stubs={0x44A940: Stub('the view turned round', 1, look), 0xB822C0: Stub('the world', 0, lambda m, this, args: m.objects['info']), 0xC3A6A0: Stub('the drawing', 0, drawing)}, note='the numbers only, nothing is drawn')


# One tick of every effect of the HUD.
WRITTEN = ('material', 'dying', 'health', 'slow')
SAID = {0x1D116F0: 0x51, 0x1D11708: 0x51, 0x1D11720: 0x52, 0x1D116E0: 0x52, 0x1D11760: 0x53}


def said(m, this, args):
    m.uc.mem_write(this, struct.pack('<2I', SAID[args[0]], 0))
    return this


def scalar(m, this, args):
    n = m.log.get('event.scalars', 0)
    m.log.update({'event.scalars': n + 1, f'scalar{n}.name': args[0], f'scalar{n}': args[2], f'scalar{n}.on': next(k for k, x in enumerate(WRITTEN) if m.objects[x] == this)})


def amount(m, this, args):
    m.uc.mem_write(args[2], struct.pack('<I', m.log['values']['death']))
    return 1


def timed(label, block, kind, name):
    """The settings and the state of a strength that goes up, holds and goes down."""
    timers, strengths = envelope_fields(kind)
    own = lambda k: k.replace('self', label, 1)
    fields = [own(k) for k in (*timers, *strengths)]
    return [F(f'{label}.{block}+0', 'i', choices=[name]), F(f'{label}.{block}+4', 'i', choices=[0]), *[F(f'{label}.{block}+{k}', 'f', 0, 2, edges=[0, .5]) for k in (8, 12, 16)],
            *[F(own(k), 'f', 0, 2, edges=[0, 0, 0, .01]) for k in timers], *[F(own(k), 'f', 0, 1, edges=[0, 1]) for k in strengths]], [(k, 'f') for k in fields]


HEALTH = ['PPHSSFadeInTimer', 'PPHSSFadeInStart', 'PPHSSPeakDurationTimer', 'PPHSSFadeOutTimer', 'PPHSSTargetStrength', 'PPHSSCurrentStrength']
BLUR = ['HitEffectBlurTimer', 'HitEffectBlurFadeInTimer', 'HitEffectBlurFadeInDuration', 'HitEffectBlurFadeInStart', 'HitEffectBlurFadeOutTimer', 'HitEffectBlurFadeOutDuration', 'HitEffectFocusDistance', 'HitEffectFocusDistanceStart', 'HitEffectMaxFarBlurAmount']
FLAGS = ['bEnableHitEffect', 'bEnableHitEffectPP', 'bEnableHitEffectBlur', 'bEnableSaturationEffect', 'bEnableReactionTimeEffect', 'bEnableHealthEffect', 'bEnableDeathEffect']
(a, x), (b, y), (c, z) = timed('impact', 'PPStrength', 'plain', 0x1101), timed('colour', 'PPStrength', 'plain', 0x1102), timed('charge', 'PPStrengthCharged', 'charged', 0x1103)
SCREENS = ('dead', 'ill', 'hurt', 'grey', 'late')
case('hud_effects', 0x1265490, 0x1265577, 'src/core/me_hud_effects.cpp me_step_hud_effects',
     {'hud': 'TdHUD', 'manager': 'TdHudEffectManager', 'pawn': 'TdPlayerPawn', 'info': 'WorldInfo', 'focus': 'DOFAndBloomEffect', 'plain': 'DOFAndBloomEffect', 'impact': 'TdHudEffect', 'colour': 'TdHudEffect_Saturation', 'charge': 'TdHudEffect_ReactionTime',
      **{k: 'MaterialEffect' for k in SCREENS}, **{k: 'MaterialInstanceConstant' for k in WRITTEN}},
     [F('dt', 'f', 0, .07), F('real', 'f', 0, .07), F('death', 'f', 0, 1), *a, *b, *c, *[F('manager.' + k, 'b', choices=[0, 1, 1, 1]) for k in FLAGS], F('manager.bEnableHitEffectParticles', 'b', choices=[0]), F('manager.bReactionTimeActivated', 'b'),
      *[F(f'{k}.{f}', 'b', choices=[0, 1, 1]) for k in ('impact', 'colour', 'charge') for f in ('bIsActive', 'bEnablePPEffect')], *[F(f'{k}.bShowInGame', 'b') for k in SCREENS],
      F('manager.SpazzElapse', 'f', 0, .2), F('manager.DeathEffectSpeed', 'f', 0, 1), F('manager.ThePlayerPawn', 'r:pawn', choices=[0, 1, 1, 1, 1]), F('pawn.Health', 'i', choices=[0xFFFFFFFB, 0, 1, 37, 84, 99, 100, 120]),
      F('manager.PPHealthSaturationSettings+0', 'i', choices=[0x1104]), F('manager.PPHealthSaturationSettings+4', 'i', choices=[0]), *[F(f'manager.PPHealthSaturationSettings+{k}', 'f', 0, 2, edges=[0]) for k in (8, 12, 16)],
      *[F('manager.' + k, 'f', 0, 1.5, edges=[0, 0, 0, 1]) for k in HEALTH + BLUR], F('plain.FocusDistance', 'f', choices=[bits(1600.)]),
      *[F('focus.' + k, 'f', 0, 1) for k in ('MaxNearBlurAmount', 'MaxFarBlurAmount', 'FocusDistance')], F('info.TimeDilation', 'f', choices=[bits(v) for v in (1., .3, .55, 0., 1.4)]), F('hud.TargetingMaxDistance', 'f', choices=[bits(5000.)]),
      F('charge.UsedTargetingDistance', 'f', -1, 1), F('charge.NormalizedTargetingDistance', 'f', 0, 1), F('charge.TargetingDistanceFilter', 'f', 0, 1), F('charge.PPStrength+0', 'i', choices=[0x1105]), F('charge.PPStrength+4', 'i', choices=[0]), F('charge.PPCurrentStrength', 'f', 0, 1),
      *[F('charge.' + k, 'f', 0, 1) for k in ('DOFMaxNearBlurAmount', 'DOFMaxFarBlurAmount', 'MaxNearBlurAmountBackUp', 'MaxFarBlurAmountBackUp')]],
     [*x, *y, *z, *[(f'{k}.bIsActive', 'b') for k in ('impact', 'colour', 'charge')], *[(f'{k}.bShowInGame', 'b') for k in SCREENS], ('manager.SpazzElapse', 'f'), *[('manager.' + k, 'f') for k in HEALTH + BLUR],
      *[('focus.' + k, 'f') for k in ('MaxNearBlurAmount', 'MaxFarBlurAmount', 'FocusDistance')], ('charge.UsedTargetingDistance', 'f'), ('charge.PPCurrentStrength', 'f'), ('charge.MaxNearBlurAmountBackUp', 'f'), ('charge.MaxFarBlurAmountBackUp', 'f'),
      ('event.scalars', 'i'), *[k for n in range(7) for k in ((f'scalar{n}.name', 'i'), (f'scalar{n}.on', 'i'), (f'scalar{n}', 'f'))]],
     title='UTdHudEffectManager, one tick of every effect (0x01265490)', this='manager', host_args=[], args=['dt', 'real'], arrays={'manager.HudImpactEffects': 1},
     refs={'hud.EffectManager': 'manager', 'manager.TheHUD': 'hud', 'manager.DOFAndBloomPP': 'focus', 'manager.SaturationEffect': 'colour', 'manager.ReactionTimeEffect': 'charge', 'manager.HudImpactEffects[0]': 'impact', 'manager.DeathEffect': 'dead', 'manager.HealthEffect': 'ill',
           'manager.DeathEffectMaterialInstance': 'dying', 'manager.HealthEffectMaterialInstance': 'health', 'pawn.WorldInfo': 'info', 'impact.Effect': 'hurt', 'colour.Effect': 'grey', 'charge.Effect': 'late',
           'impact.MaterialInstance': 'material', 'colour.MaterialInstance': 'material', 'charge.MaterialInstance': 'slow'},
     code=[(0xD0FD90, 0xD0FE26), (0x1262080, 0x1262177), (0x1261E00, 0x126202C), (0x1262030, 0x1262076), (0x1261BE0, 0x1261DF7), (0x1264300, 0x126440F), (0x1262CA0, 0x1262DAB), (0x1262AB0, 0x1262C93), (0x1263760, 0x1263898), (0x1262DB0, 0x1262F7E)],
     stubs={0xE58650: Stub('write into the material', 3, scalar), 'MaterialInstanceConstant+0x120': Stub('read from the material', 3, amount), 0x1117920: Stub('a name', 3, said), 0xADA210: Stub('a class', 0, zero), 0x10FC960: Stub('the default object', 1, lambda m, this, args: m.objects['plain'])},
     note='the sparks of a hit (0x01262260) are a case of their own, sparks_follow')

# The sparks of a hit before the camera: where one stands, and the four of them in one tick.
def whole_inverse(m, this, args):
    """D3DXMatrixInverse, the place included."""
    import numpy as np
    of = np.array(struct.unpack('<16f', m.uc.mem_read(args[2], 64)), dtype=np.float64).reshape(4, 4)
    m.uc.mem_write(args[0], struct.pack('<16f', *np.linalg.inv(of).ravel()))
    return args[0]


TURNED = [(0x4A0D70, 0x4A0F10)]
case('spark_place', 0x1262180, 0x1262251, 'src/core/me_hud_sparks.cpp me_spark_place', {'self': 'TdHudEffectManager'},
     [*[F(f'origin+{4 * k}', 'f', -60, 60, edges=[0, 23, 40]) for k in range(3)], *[F(f'camera+{4 * k}', 'i', 0, 65535, edges=[0, 16384, 32768]) for k in range(3)], F('side', 'f', 0, 1, edges=[0, .25, .5, .75, 1])],
     [(f'out+{4 * k}', 'f') for k in range(3)], title='UTdHudEffectManager::GetRelativeHitPos (0x01262180)', args=['&out', *[f'origin+{4 * k}' for k in range(3)], *[f'camera+{4 * k}' for k in range(3)], 'side'], host_args=[],
     blocks={'out': 12, 'origin': 12, 'camera': 12}, code=TURNED, tables={SINES: PC_SINES})
SLOT = 'manager.DirectionalParticleSystemSlots'
case('sparks_follow', 0x1262260, 0x12624D1, 'src/core/me_hud_sparks.cpp me_step_hit_sparks', {'manager': 'TdHudEffectManager', 'pawn': 'TdPlayerPawn', 'emitter': 'TdEmitter', 'sparks': 'ParticleSystemComponent'},
     [F(SLOT + '.Direction', 'f', 0, 1, edges=[0, .5, 1], far=False), *[F(f'{SLOT}.EmitterOrigin+{4 * k}', 'f', -60, 60, edges=[23, 40], far=False) for k in range(3)], *[F(f'manager.CamLoc+{4 * k}', 'f', -30000, 30000, far=False) for k in range(3)],
      *[F(f'manager.CamRot+{4 * k}', 'i', 0, 65535) for k in range(3)], F('emitter.ParticleSystemComponent', 'r:sparks', choices=[0, 1, 1, 1]), *[F(f'pawn.Location+{4 * k}', 'f', -30000, 30000, far=False) for k in range(3)],
      *[F(f'pawn.Rotation+{4 * k}', 'i', 0, 65535, far=False) for k in range(3)], F('pawn.DrawScale', 'f', choices=[bits(1.)]), *[F(f'pawn.DrawScale3D+{4 * k}', 'f', choices=[bits(1.)]) for k in range(3)], *[F(f'pawn.PrePivot+{4 * k}', 'f', choices=[0]) for k in range(3)]],
     [*[(f'sparks.Translation+{4 * k}', 'f') for k in range(3)], *[(f'sparks.Rotation+{4 * k}', 'i') for k in range(3)]], title='UTdHudEffectManager, the sparks stay before the camera (0x01262260)', this='manager', args=[0], host_args=[],
     refs={SLOT + '.EffectEmitter': 'emitter', 'manager.ThePlayerPawn': 'pawn'}, empty=[f'{SLOT}+{4 + 20 * k}' for k in (1, 2, 3)], code=[*TURNED, (0xB5F1F0, 0xB5F57A), (0x44A940, 0x44A95F)],
     stubs={0x148E49C: Stub('D3DXMatrixInverse', 3, whole_inverse)}, tables={SINES: PC_SINES}, near={f'sparks.Translation+{4 * k}': .02 for k in range(3)})
