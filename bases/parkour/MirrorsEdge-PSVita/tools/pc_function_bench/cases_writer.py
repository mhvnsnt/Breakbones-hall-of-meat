"""Cases of me/writer-bench: the weapon and its red, the flinch of a policeman, the scripted sounds, the sound of a place, how far a guard fights."""
import math, struct
from bench import Case, F, bits, our_sines, real
from pcfn import BenchFailure, Stub
from cases import SINES, axes, path_cast

CASES = []


def case(*a, **k):
    CASES.append(Case(*a, **k))


# The weapon. The gun is a plain block here, because its list of impacts holds records.
WEAPON_TABLE, IMPACT = 30379728, 0x4C
WEAPON_EVENTS = {0x1000: 'PlayImpactEffects', 0x1001: 'InitLOIMtrlInstances'}


def find_weapon_event(m, this, args):
    # With parameters: the name, a zero, where they are, a zero. The PC leaves the last three for the call that follows.
    if args[0] not in WEAPON_EVENTS or args[1]:
        raise BenchFailure(f'looks for the script function {args[0]:x}, {args[1]}')
    return args[0]


def fire_weapon_event(m, this, args):
    name = WEAPON_EVENTS[args[0]]
    m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
    if name == 'PlayImpactEffects':
        m.log['order'] = m.log.get('order', 0) * 8 + struct.unpack('<I', m.uc.mem_read(args[1] + 0x44, 4))[0]


def remove_impact(m, this, args):
    n, count, size, _ = args
    data, num = struct.unpack('<Ii', m.uc.mem_read(this, 8))
    if count != 1 or size != IMPACT or not 0 <= n < num:
        raise BenchFailure(f'removes {count} records of {size} bytes at {n} of {num}')
    rest = bytes(m.uc.mem_read(data + (n + 1) * size, (3 - n - 1) * size))
    m.uc.mem_write(data + n * size, rest + bytes(size))
    m.uc.mem_write(this + 4, struct.pack('<i', num - 1))


def set_scalar(m, this, args):
    if this != m.objects['mat'] or args[:2] != (0x2222, 0):
        raise BenchFailure('sets another parameter')
    m.log['red'] = args[2]
    m.log['event.SetScalarParameterValue'] = m.log.get('event.SetScalarParameterValue', 0) + 1


def full_list(v, r):
    for n in range(v.get('gun+1384', 0), 3):
        v[f'list+{n * IMPACT}'] = v[f'list+{n * IMPACT + 0x48}'] = 0


def weapon(name, pc, end, first, title, code=(), impacts=()):
    fields = [F('gun+0', 'i', choices=[WEAPON_TABLE]), F('gun+1448', 'i', choices=[0x2222]), F('gun+1452', 'i', choices=[0]),
              F('gun+1432', 'i', choices=[0, 1, 2]), F('gun+1444', 'f', -.1, 2, edges=[0]), F('gun+1440', 'f', 0, 1, edges=[0, 1]),
              F('gun+1456', 'f', .3, 2), F('self.bDeleteMe', 'b', choices=[0])]
    case(name, pc, end, 'src/core/me_weapon_tick.cpp', {'self': 'TdWeapon', 'mat': 'MaterialInstanceConstant'}, [first, *fields, *impacts],
         [('gun+1444', 'f'), ('gun+1440', 'f'), ('red', 'f'), ('event.SetScalarParameterValue', 'i'), ('event.InitLOIMtrlInstances', 'i')] +
         ([('order', 'i'), ('event.PlayImpactEffects', 'i'), ('gun+1384', 'i')] + [(f.key, f.kind) for f in impacts[1:]] if impacts else []),
         title=title, this='gun', args=[first.key], blocks={'gun': 0x5B8, 'mats': 8, 'list': 3 * IMPACT}, readable=['mats', 'list'],
         refs={'gun+1428': 'mats', 'gun+1380': 'list', 'mats+0': 'mat', 'mats+4': 'mat'}, code=code, shape=full_list,
         stubs={0x11090D0: Stub('find a script function', 3, find_weapon_event),
                0xB8E5D0: Stub('run a script function', 3, fire_weapon_event), 0xE58650: Stub('set a parameter', 3, set_scalar),
                0x10DE6C0: Stub('remove a record', 4, remove_impact), 0x1311720: Stub('pow', 0, lambda x, y: math.pow(x, y), 'x87')},
         globals={0x20557FC: 0x1000, 0x2055800: 0, 0x20557F4: 0x1001, 0x20557F8: 0})


weapon('weapon_red', 0x120C630, 0x120C6EA, F('on', 'b'), 'ATdWeapon::LOINotify')
weapon('weapon_tick', 0x120C990, 0x120CA80, F('dt', 'f', .001, .1), 'ATdWeapon::TickSpecial', code=[(0x120C770, 0x120C827), (0x120C630, 0x120C6EA)],
       impacts=[F('gun+1384', 'i', choices=[0, 1, 2, 3])] +
       [x for n in range(3) for x in (F(f'list+{n * IMPACT}', 'f', -.02, .15, edges=[0]), F(f'list+{n * IMPACT + 0x48}', 'i', choices=[n + 1]))])

# The flinch of a policeman who is hit. The C library gives no number for the root of a negative base.
def power(x, y):
    return math.nan if x < 0 and y != int(y) else math.pow(x, y)


def flinch(v, r):
    """Hits around the height where he bends the other way, and a direction of length 1."""
    x, y, z = (r.gauss(0, 1) for _ in range(3))
    n = math.sqrt(x * x + y * y + z * z)
    for k, d in enumerate((x, y, z)):
        v[f'self.LastPhysHitInfo+{12 + 4 * k}'] = bits(d / n)
    v['self.LastPhysHitInfo+8'] = bits(real(v['self.Location+8']) + r.choice([30., 29.9, 30.1, r.uniform(-90, 90)]))


NODES2 = [f'{n}.Aim+{k}' for n in ('node', 'node2') for k in (0, 4)]
RELAYS = [f'self.HitReactionRelay{n}' for n in (1, 2)]
case('hit_reaction', 0x1236510, 0x123688C, 'src/core/me_sp01.cpp:643',
     {'self': 'TdBotPawn', 'node': 'TdAnimNodeAimOffset', 'node2': 'TdAnimNodeAimOffset'},
     [F('dt', 'f', .001, .2), *[F(f'self.Rotation+{4 * k}', 'i', -70000, 70000, far=False) for k in range(3)], F('self.Location+8', 'f', -3000, 3000, far=False),
      *axes('self.LastPhysHitInfo', -1, 1, far=False), *[F(f'self.LastPhysHitInfo+{k}', 'f', -1, 1, far=False) for k in (12, 16, 20)],
      F('self.PhysicsHitReactionBlendTimer', 'f', choices=[0, 0, bits(-.01), bits(.08), bits(.03)]),
      F('self.PhysicsHitReactionBlendOut', 'f', 0, 1, edges=[0, .25, .5, 1], far=False),
      F('self.PhysicsHitReactionBlendOutTime', 'f', choices=[bits(.6), bits(.6), bits(.25), 0]), F('self.PhysicsHitReactionScale', 'f', .25, 2, far=False)] +
     [F(k, 'f', -1, 1, far=False) for k in NODES2 + RELAYS],
     [(k, 'f') for k in NODES2 + RELAYS + ['self.PhysicsHitReactionBlendOut']], title='ATdBotPawn::UpdateHitReaction', args=['dt'],
     host='native:UpdateHitReaction', refs={'self.HitReactionNode': 'node', 'self.HitReactionNode2': 'node2'}, shape=flinch,
     code=[(0x4A0D70, 0x4A0F10), (0x1171B10, 0x1171B73)], tables={SINES: our_sines}, stubs={0x1311720: Stub('pow', 0, power, 'x87')})

# The scripted sounds.
RAMP = [('PlaybackTime', 0, 20), ('AdjustVolumeStartTime', 0, 20), ('AdjustVolumeStopTime', 0, 20)]
LEVELS = [0, bits(.3), bits(.3), bits(1.), bits(.65), bits(2.5)]
case('sound_ramp', 0xB65C20, 0xB65D19, 'src/core/scripted_sound.cpp', {'self': 'AudioComponent'},
     [F(f'self.{k}', 'f', a, b) for k, a, b in RAMP] +
     [F(f'self.{k}', 'f', choices=LEVELS) for k in ('AdjustVolumeTargetVolume', 'CurrAdjustVolumeTargetVolume')],
     [('ret', 'f'), ('self.CurrAdjustVolumeTargetVolume', 'f')], title='UAudioComponent, the value of AdjustVolume', ret='f')


def line_of_sound(m, this, args):
    _, source, end, start, flags, _, light = args
    if flags != 0x2286 or light or end != m.spans_by_label['listener'] or source or start != m.objects['self'] + 0x164:
        raise BenchFailure(f'another line: {flags:x}')
    return m.log['values']['clear']


def sound_event(m, this, args):
    m.log['event.OcclusionChanged'] = m.log.get('event.OcclusionChanged', 0) + 1
    m.log['changed_to'] = args[0]


def near_interval(v, r):
    if r.random() < .3:
        v['now'] = bits(real(v['self.LastOcclusionCheckTime']) + real(v['self.OcclusionCheckInterval']))


case('sound_occlusion', 0xB65860, 0xB659A6, 'src/core/scripted_sound.cpp', {'self': 'AudioComponent', 'cue': 'SoundCue'},
     [F('now', 'f', 0, 600), F('clear', 'b'), F('self.OcclusionCheckInterval', 'f', choices=[0, bits(.2), bits(1.), bits(2.), bits(-1.)]),
      F('self.LastOcclusionCheckTime', 'f', 0, 600), F('self.bWasOccluded', 'b'), F('self.Owner', 'r:cue', choices=[0]),
      F('cue.MaxAudibleDistance', 'f', choices=[bits(524288.), bits(8000.), bits(524287.), 0])],
     [('self.LastOcclusionCheckTime', 'f'), ('self.bWasOccluded', 'b'), ('event.OcclusionChanged', 'i'), ('changed_to', 'i')],
     title='UAudioComponent, the test for a wall', args=['&listener'], blocks={'listener': 12}, refs={'self.SoundCue': 'cue'}, shape=near_interval,
     globals={0x1FFBCA4: 0x3000}, stubs={0xB83190: Stub('the clock', 0, lambda m, t, a: real(m.log['values']['now']), 'f'),
                                         0xC14910: Stub('a line', 7, line_of_sound), 0xB64E20: Stub('OcclusionChanged', 1, sound_event)})


# The list that the walk keeps on the heap: always the same block here.
def list_add(m, this, args):
    data, num, size = struct.unpack('<Iii', m.uc.mem_read(this, 12))
    m.compare(m.spans_by_label['heap'], 256)
    m.uc.mem_write(this, struct.pack('<Iii', m.spans_by_label['heap'], num + args[0], 64))
    return num


def list_cut(m, this, args):
    data, num, size = struct.unpack('<Iii', m.uc.mem_read(this, 12))
    if args[0] != num - args[1]:
        raise BenchFailure('removes from the middle')
    m.uc.mem_write(this + 4, struct.pack('<i', num - args[1]))


FREE = 0x125C025  # the space after the function, for the way back into the allocator
SOUNDS = {'cue': 'SoundCue', 'mix': 'SoundNodeMixer', 'delay': 'SoundNodeDelay', **{f'wave{n}': 'SoundNodeWave' for n in range(3)}}
case('longest_wave', 0x125BE60, 0x125C025, 'src/core/scripted_sound.cpp', SOUNDS,
     [F('cue.FirstNode', 'r:mix', choices=[1]), F('mix.ChildNodes[0]', 'r:delay'), F('mix.ChildNodes[1]', 'r:wave0'), F('mix.ChildNodes[2]', 'r:wave1'),
      F('delay.ChildNodes[0]', 'r:wave2'), F('delay.ChildNodes[1]', 'r:wave0')] + [F(f'wave{n}.Duration', 'f', 0, 60, edges=[0]) for n in range(3)] +
     [F('table+12', 'i', choices=[FREE])],
     [('ret', 'f')], title='the longest wave of a cue', args=['&mix'], ret='xmm0',
     arrays={'mix.ChildNodes': 3, 'delay.ChildNodes': 2, **{f'wave{n}.ChildNodes': 0 for n in range(3)}}, blocks={'heap': 256, 'allocator': 4, 'table': 16}, refs={'allocator+0': 'table'},
     globals={0x1F78AA0: 0x1234, 0x2018708: 0}, stubs={FREE: Stub('free', 1, lambda m, t, a: 0),
                                         0x404320: Stub('the allocator', 0, lambda m, t, a: m.set_global(0x2018708, m.spans_by_label['allocator'])),
                                         0x4DF380: path_cast('SoundNodeWave', 'wave0', 'wave1', 'wave2'), 0x40ADC0: Stub('add', 3, list_add),
                                         0x10DE6C0: Stub('cut', 4, list_cut)})

# How far a cue carries, and whether she is near enough for it to start.
NEAR = {'self': 'SoundCue', 'mix': 'SoundNodeMixer', 'near': 'SoundNodeAttenuation', 'loop': 'SoundNodeLooping', 'far': 'TdSoundNodeAttenuation', 'wave': 'SoundNodeWave'}


def radius_of(m, this, args):
    return real(m.log['values'][f"radius+{4 * [m.objects[n] + 0x6C for n in ('near', 'far')].index(this)}"])


def at_the_edge(values, r):
    """Half of the places lie within a few units of a radius."""
    values['self.MaxAudibleDistance'] = 0
    if r.random() < .5:
        way = [r.gauss(0, 1) for _ in range(3)]
        size = math.sqrt(sum(a * a for a in way)) or 1.
        far = max(real(values['radius+0']), real(values['radius+4'])) + r.choice([0, r.uniform(-3, 3)])
        for k in range(3):
            values[f'ears+{4 * k}'] = bits(real(values[f'from+{4 * k}']) + way[k] / size * far)


case('sound_near', 0xB76D90, 0xB76F0C, 'src/core/audio_data.cpp', NEAR,
     [F('self.FirstNode', 'r:mix', choices=[1, 1, 1, 1, 0]), F('mix.ChildNodes[0]', 'r:near'), F('mix.ChildNodes[1]', 'r:loop', choices=[0, 0, 0, 1]), F('mix.ChildNodes[2]', 'r:far'), F('near.ChildNodes[0]', 'r:wave'),
      F('self.MaxAudibleDistance', 'f', choices=[0]), *[F(f'radius+{4 * k}', 'f', choices=[bits(a) for a in (0., 400., 1500., 2500.5, 8000., 26000.)]) for k in range(2)],
      *axes('from', -30000, 30000, far=False), *axes('ears', -30000, 30000, far=False)],
     [('ret', 'b'), ('reach', 'f')], title='USoundCue::IsAudible and CalculateMaxAudibleDistance', args=['&from', '&ears', 0, '&hidden', 0], ret='i',
     arrays={'mix.ChildNodes': 3, 'near.ChildNodes': 1, 'loop.ChildNodes': 0, 'far.ChildNodes': 0, 'wave.ChildNodes': 0}, shape=at_the_edge,
     blocks={'heap': 256, 'allocator': 4, 'table': 16, 'from': 12, 'ears': 12, 'hidden': 4, 'radius': 8, 'reach': 4}, refs={'allocator+0': 'table'}, words={'table+12': FREE}, read_after=['hidden'],
     code=[(0xB76C80, 0xB76D87), (0xB772F0, 0xB7735A), (0xB78AF0, 0xB78AF4), (0x868490, 0x868496), (0x870FD0, 0x870FD3), (0x868470, 0x868477), (0xB79860, 0xB798A9), (0xB79CA0, 0xB79CA9)],
     after=lambda m: m.uc.mem_write(m.spans_by_label['reach'], bytes(m.uc.mem_read(m.objects['self'] + 0x84, 4))), scratch={0: 4}, ignored={'self.MaxAudibleDistance': 'ours keeps it beside the cue'},
     globals={0x1F78AA0: 0x1234, 0x2018708: 0, 0x1FFBCA4: 0x3000},
     stubs={FREE: Stub('free', 1, lambda m, t, a: 0), 0x404320: Stub('the allocator', 0, lambda m, t, a: m.set_global(0x2018708, m.spans_by_label['allocator'])), 0x40ADC0: Stub('add', 3, list_add),
            0x1169EB0: Stub('a radius', 2, radius_of, 'f'), 0xB822C0: Stub('GetWorldInfo', 0, lambda m, t, a: 0x3000),
            0xC10A70: Stub('the way through a portal', 3, lambda m, t, a: m.uc.mem_write(a[0], bytes(m.uc.mem_read(a[1], 12))) or a[0])},
     note='the game has no portal volume and tests no wall here')

# The background sound of a place. Three addresses that the case never runs stand for the virtual functions.
DEVICE, SET_VOLUME, SET_FILTER = 0xFE1040, 0xFE10C0, 0xF7F0B0


def rows_of_groups(m):
    rows = [struct.unpack('<3f', m.uc.mem_read(m.spans_by_label['groups'] + 0x30 * n, 12)) for n in range(4)]
    if any(r[0] != r[2] for r in rows) or len({r[0] for r in rows[1:]}) != 1:
        raise BenchFailure('two levels in one place')
    return bits(rows[0][0]), bits(rows[1][0])


def zone_levels(m, this, args):
    m.log['event.levels'] = m.log.get('event.levels', 0) + 1
    m.log['indoor'], m.log['outdoor'] = rows_of_groups(m)


def mix_group(m, this, args):
    group, level, seconds, last = args
    if level != rows_of_groups(m)[group - 7] or last:
        raise BenchFailure('another level for the group of the mix')
    m.log['levels_seconds'] = seconds


def zone_fade(way):
    def answer(m, this, args):
        key = way + ('_V' if this == m.objects['sound'] else '_C')
        m.log['event.' + key] = m.log.get('event.' + key, 0) + 1
        m.log[way + '_seconds'] = args[0]
        if way == 'in':
            m.log['in_level'] = args[1]
        elif args[1]:
            raise BenchFailure('fades to another level')
    return Stub(way, 2, answer)


def heard_before(v, r):
    if v['found'] and v['self.CurrentReverbVolume']:
        v['last.AmbientSoundComponent'] = 1


case('zone', 0x12C3E60, 0x12C4647, 'src/core/zone_ambience.cpp',
     {'self': 'TdPlayerPawn', 'zone': 'TdReverbVolume', 'last': 'TdReverbVolume', 'sound': 'AudioComponent', 'old': 'AudioComponent', 'cue': 'SoundCue'},
     [F('dt', 'f', .001, .1), F('found', 'b', choices=[1, 1, 0]), F('same_name', 'b', choices=[0, 0, 0, 1]), F('self.CurrentReverbVolume', 'r:last', choices=[1, 1, 0]),
      F('self.IndoorSoundGroupIndex', 'i', choices=[0, 0, 0, 0, 0xFFFFFFFF]), F('group', 'i', choices=[0]),
      *[F(f'self.OutdoorSoundGroupIndexes[{n}]', 'i', choices=[n + 1]) for n in range(3)], F('self.IndoorMixGroupIndex', 'i', choices=[7]),
      F('self.OutdoorMixGroupIndex', 'i', choices=[8]), F('self.ReverbVolumeTimer', 'f', .3, .6), F('self.ReverbVolumePollTime', 'f', choices=[bits(.4)]),
      F('self.OcclusionDuckLevel', 'f', 0, 1, edges=[.15]), F('self.OcclusionDuckFadeTime', 'f', 0, 2, edges=[.6]),
      F('zone.vType', 'y', 0, 2), F('last.vType', 'y', 0, 2), F('last.bDeleteMe', 'b', choices=[0]), F('zone.Brush', 'r:cue', choices=[0]), F('last.Brush', 'r:cue', choices=[0]), F('sound.SoundCue', 'r:cue'), F('last.AmbientSoundComponent', 'r:old'),
      F('zone.StereoAmbient', 'r:cue'), F('zone.StereoAmbient+4', 'f', 0, 1), F('zone.StereoAmbient+8', 'f', 0, 5), F('last.StereoAmbient+12', 'f', 0, 5)],
     [('self.ReverbVolumeTimer', 'f'), ('self.CurrentReverbVolume=zone', 'b'), ('self.CurrentReverbVolume=last', 'b'), ('sound.SoundCue', 'r:cue')] +
     [('event.' + k, 'i') for k in ('levels', 'in_V', 'in_C', 'out_V', 'out_C')] +
     [(k, 'f') for k in ('indoor', 'outdoor', 'levels_seconds', 'in_seconds', 'in_level', 'out_seconds')],
     title="ATdPlayerPawn, the background sound of each place", args=['dt'], shape=lambda v, r: (heard_before(v, r), v.update(group=v['self.IndoorSoundGroupIndex'])),
     refs={'zone.AmbientSoundComponent': 'sound', 'engine+696': 'client', 'client+0': 'client_table', 'device+352': 'mix', 'mix+0': 'mix_table', 'device+284': 'groups'},
     arrays={'self.OutdoorSoundGroupIndexes': 3}, code=[(0x12279B0, 0x1227A02), (0x1227990, 0x12279AE)],
     blocks={'engine': 0x2C0, 'client': 4, 'client_table': 0x130, 'device': 0x170, 'mix': 4, 'mix_table': 0x24, 'groups': 0xC0},
     ignored={**{f'device+{n}': 'the time of the fade' for n in (328, 332, 336, 340)}, **{f'groups+{0x30 * n + k}': 'read by the stand-in' for n in range(4) for k in (0, 8)}},
     words={'client_table+300': DEVICE, 'mix_table+16': SET_VOLUME, 'mix_table+32': SET_FILTER},
     globals={0x1F78AA0: 0x1234, 0x1FFBCA4: 0x3000}, pointers={0x1FF8B20: 'engine'},
     stubs={0xB82C60: Stub('the world', 0, lambda m, t, a: 0), 0x410D50: Stub('a cast', 0, lambda m, t, a: 0), 0xB822C0: Stub('the world', 0, lambda m, t, a: 0x3000),
            0xC0F170: Stub('the first place', 1, lambda m, t, a: m.objects['zone'] if m.log['values']['found'] else 0), 0x1229240: path_cast('TdReverbVolume', 'zone'),
            0x42E730: Stub('a name', 1, lambda m, t, a: a[0]), 0x45ADD0: Stub('other names', 1, lambda m, t, a: int(not m.log['values']['same_name'])),
            0x4036D0: Stub('free a text', 0, lambda m, t, a: 0), 0x4083A0: Stub('the clock', 0, lambda m, t, a: 1., 'f'),
            0xB6D260: Stub('copy the levels', 1, lambda m, t, a: 0), 0xB6C1E0: Stub('copy the levels', 1, lambda m, t, a: 0), 0xB6DB90: Stub('new levels', 0, zone_levels),
            DEVICE: Stub('the device', 0, lambda m, t, a: m.spans_by_label['device']), SET_VOLUME: Stub('mix volume', 4, mix_group), SET_FILTER: Stub('mix filter', 4, mix_group),
            0xB6A300: zone_fade('in'), 0xB6FE70: zone_fade('out')})

# How far a guard fights, and the times of his bursts. The weapon asks its owner if he chases her.
ARMED = {'self': 'TdBotPawn', 'weapon': 'TdWeapon', 'owner': 'TdBotPawn', 'bot': 'TdAIController'}
ARMED_CASTS = {0x11F3660: path_cast('TdBotPawn', 'self', 'owner')}
OF_WEAPON = [F('weapon.Owner', 'r:owner'), F('owner.bChaseAI', 'b'), F('self.bChaseAI', 'b')]
RANGES = [(0x120C890, 0x120C8BC), (0x120C8C0, 0x120C8EC)]


def fight_distance(name, title, lo, hi, kinds, temporary=True, weapon='r:weapon', **k):
    more = [F('self.bUseTemporaryCombatRange', 'b'), F('self.TemporaryCombatRange', 'f', 0, 3000)] if temporary else []
    for kind in kinds:
        more += [F(f'self.bForceCombatRange_{kind}', 'b'), F(f'self.ForcedCombatRange_{kind}', 'f', 0, 3000)]
        more += [F(f'weapon.CombatRange_{kind}{c}', 'f', 0, 3000) for c in ('', '_CHASE')]
    case(name, lo, hi, 'src/core/me_player.cpp:1187', ARMED, more + OF_WEAPON + k.pop('fields', []) + [F('self.MyWeapon', weapon)],
         [('ret', 'f')], title=f'ATdBotPawn::{title}', ret='f', host=f'native:{title}', code=RANGES + k.pop('code', []), stubs=ARMED_CASTS, **k)


fight_distance('fight_most', 'GetMaxCombatDistance', 0x12362E0, 0x123633D, ['Max'])
fight_distance('fight_most_own', 'GetMaxCombatDistance_Internal', 0x1232F40, 0x1232F79, ['Max'], temporary=False)
fight_distance('fight_preferred', 'GetPreferredCombatDistance', 0x1236890, 0x12368E8, ['Preferred'])
fight_distance('fight_preferred_own', 'GetPreferredCombatDistance_Internal', 0x1233490, 0x12334C9, ['Preferred'], temporary=False)


def armed(v, r):
    """The PC reads the weapon in his hand without a test once he owns one."""
    if v['self.Weapon']:
        v['self.MyWeapon'] = 1


FIRING = [F('squared', 'f', 0, 9e6, edges=[240000]), F('weapon.CombatRange_Max', 'f', 0, 3000), F('weapon.CombatRange_Max_CHASE', 'f', 0, 3000),
          *OF_WEAPON]
case('firing_range', 0x1236340, 0x1236375, 'src/core/me_player.cpp:1240', ARMED, FIRING + [F('self.MyWeapon', 'r:weapon', choices=[1])],
     [('ret', 'y')], title='ATdBotPawn::ClassifyAIFiringRange', args=['squared'], ret='b', host='native:ClassifyAIFiringRange',
     code=RANGES, stubs=ARMED_CASTS)
BURSTS = [f'weapon.AimedBurst_{n}{c}+{k}' for n in ('Near', 'Mid', 'Far') for c in ('', '_CHASE') for k in (0, 4, 8, 12)]
case('firing_state', 0x1236380, 0x1236449, 'src/core/me_player.cpp:1258', ARMED,
     [F('mood', 'y', 0, 1), *FIRING, F('self.Weapon', 'r:weapon'), F('self.MyWeapon', 'r:weapon'), F('self.Controller', 'r:bot'),
      F('self.FiringMood', 'y', 0, 1), F('self.FiringRange', 'y', 0, 2),
      *[F(b, 'i', 1, 20) if b[-2:] in ('+0', '+4') else F(b, 'f', 0, 5) for b in BURSTS]],
     [('self.FiringMood', 'y'), ('self.FiringRange', 'y'), ('self.CurrentBurstMin', 'i'), ('self.CurrentBurstMax', 'i'),
      ('self.BurstDelayMin', 'f'), ('self.BurstDelayMax', 'f')],
     title='ATdBotPawn::SetAIFiringState', args=['mood', 'squared'], host='native:SetAIFiringState', shape=armed,
     code=[*RANGES, (0x120C8F0, 0x120C97A)], stubs=ARMED_CASTS)
