"""How many sounds of one cue play at once: the map of USoundCue, with slots in use and slots given back."""
import struct

from bench import Case, F
from pcfn import Stub

CASES = []
SLOTS = 24
SOUND = [0x7000 + 0x240 * i for i in range(SLOTS + 1)]  # the addresses of the components: only compared and hashed
STATE = [F('used', 'i', choices=[0, 1, 2, 3, 5, 8, 9, 12, 16, 17, 20, 21, 22, 23]), F('freed', 'i', choices=[0, 0, 1, 2, 3, 7, 11]), *[F(f'gone.{i}', 'i', choices=[0]) for i in range(12)],
         *[F(f'start.{i}', 'f', 0, 3, far=False) for i in range(SLOTS)]]


def hash_of(a, b=0):
    """00435EB0, the hash of a pointer."""
    w = 0xFFFFFFFF
    c = (a - b & w) ^ b >> 13
    x = (0x9E3779B9 - c - b & w) ^ (c << 8 & w)
    b = (b - x - c & w) ^ x >> 13
    c = (c - x - b & w) ^ b >> 12
    x = (x - c - b & w) ^ (c << 16 & w)
    b = (b - x - c & w) ^ x >> 5
    c = (c - x - b & w) ^ b >> 3
    x = (x - c - b & w) ^ (c << 10 & w)
    return (b - x - c & w) ^ x >> 15


def numbers(v, r):
    v['freed'] = min(v['freed'], v['used'])
    v['sound'] = v['sound'] % (v['used'] + 1)  # one that is there or was there, or the next new one
    for i, slot in enumerate(r.sample(range(v['used']), v['freed'])):
        v[f'gone.{i}'] = slot


def the_map(m):
    v, at = m.log['values'], m.objects['self'] + 0xBC
    slots, free, table = (m.spans_by_label[k] for k in ('slots', 'free', 'hash'))
    gone, heads = [v[f'gone.{i}'] for i in range(v['freed'])], [0xFFFFFFFF] * 64
    for i in range(v['used']):
        bucket = hash_of(SOUND[i]) & 63
        m.uc.mem_write(slots + 16 * i, struct.pack('<4I', SOUND[i], v[f'start.{i}'], heads[bucket], bucket))
        if i not in gone:
            heads[bucket] = i
    m.uc.mem_write(free, struct.pack(f'<{SLOTS + 1}i', *gone, *[-1] * (SLOTS + 1 - len(gone))))
    m.uc.mem_write(table, struct.pack('<64I', *heads))
    flags = sum(1 << i for i in range(v['used']) if i not in gone)
    m.uc.mem_write(at, struct.pack('<6I', slots, v['used'], SLOTS + 1, free, len(gone), SLOTS + 1))
    m.uc.mem_write(at + 0x18, struct.pack('<6I', 0, 0, 0, flags, 0, 0))  # the bits stand in the map itself
    m.uc.mem_write(at + 0x28, struct.pack('<5I', 0, v['used'], 128, table, 64))


def in_reach(m):
    for at, n in ((m.objects['self'] + 0xBC, 0x3C), (m.spans_by_label['slots'], 16 * (SLOTS + 1)), (m.spans_by_label['free'], 4 * (SLOTS + 1)), (m.spans_by_label['hash'], 256)):
        m.allow(at, n)
        m.compare(at, n)


def left(m):
    at = m.objects['self'] + 0xBC
    data, num, _, free, unused = struct.unpack('<5I', m.uc.mem_read(at, 20))
    gone = struct.unpack(f'<{unused}i', m.uc.mem_read(free, 4 * unused))
    m.log['event.playing'] = num - unused
    for i in range(SLOTS + 1):
        key, = struct.unpack('<I', m.uc.mem_read(data + 16 * i, 4))
        m.log[f'event.slot.{i}'] = SOUND.index(key) + 1 if i < num and i not in gone else 0


def pop(m, this, args):
    data, num, size = struct.unpack('<3I', m.uc.mem_read(this, 12))
    m.uc.mem_write(this + 4, struct.pack('<I', num - args[1]))
    return 0


def one_more_slot(m, this, args):
    num, = struct.unpack('<I', m.uc.mem_read(this + 4, 4))
    m.uc.mem_write(this + 4, struct.pack('<I', num + 1))
    return num


def one_more_bit(m, this, args):
    # The map keeps its bits at +0x24 of itself, and their number at +0x14 of the list of bits.
    num, = struct.unpack('<I', m.uc.mem_read(this + 0x14, 4))
    word = this + 0xC + 4 * (num // 32)
    old, = struct.unpack('<I', m.uc.mem_read(word, 4))
    m.uc.mem_write(word, struct.pack('<I', old | 1 << num % 32))
    m.uc.mem_write(this + 0x14, struct.pack('<I', num + 1))
    return num


def stopped(m, this, args):
    m.log['event.stopped'] = SOUND.index(this) + 1
    return 0


MAP = dict(shape=numbers, setup=the_map, once=in_reach, after=left, blocks={'slots': 16 * (SLOTS + 1), 'free': 4 * (SLOTS + 1), 'hash': 256}, globals={0x1F78AA0: 0})
LEFT = [('event.playing', 'i'), *[(f'event.slot.{i}', 'i') for i in range(SLOTS + 1)]]
CASES.append(Case('cue_limit', 0xB7DA60, 0xB7DB79, 'src/core/audio_limit.h:CueVoices::play', {'self': 'SoundCue'},
                  [*STATE, F('sound', 'i', 0, 100, far=False), F('now', 'f', 0, 4, far=False), F('self.MaxConcurrentPlayCount', 'i', choices=[0, 1, 4, 8, 16, 16, 32]),
                   F('self.timeToLive', 'f', 0, 2, far=False), F('self.AbsoluteMaxConcurrentPlayCount', 'i', choices=[1, 3, 4, 10, 20, 20, 40])], [('event.stopped', 'i'), *LEFT],
                  title='USoundCue::vf_118, a sound of the cue starts', args=[lambda m: SOUND[m.log['values']['sound']], 'now'], host_args=[],
                  code=[(0xB7D0A0, 0xB7D171), (0xB78160, 0xB781C1), (0xB78210, 0xB782AD), (0x435EB0, 0x435F23), (0x403600, 0x4036BC), (0x10F2F40, 0x10F2F65)],
                  stubs={0xB6F350: Stub('UAudioComponent::Stop', 0, stopped), 0x10DE6C0: Stub('take the last free slot', 4, pop), 0x40ADC0: Stub('a new slot', 3, one_more_slot),
                         0x10F3300: Stub('a new bit', 1, one_more_bit), 0xB7CB10: Stub('the hash table is large enough', 2, lambda *a: 0)}, **MAP))
CASES.append(Case('cue_sound_ends', 0xB7DB80, 0xB7DC42, 'src/core/audio_limit.h:CueVoices::end', {'self': 'SoundCue'}, [*STATE, F('sound', 'i', 0, 100, far=False), F('ends', 'i', choices=[1])], LEFT,
                  title='USoundCue::vf_11C, a sound of the cue ends', args=[lambda m: SOUND[m.log['values']['sound']]], host='cue_limit', host_args=[],
                  code=[(0xB7A6B0, 0xB7A71B), (0xB796E0, 0xB79739), (0xB78470, 0xB78550), (0x435EB0, 0x435F23), (0x10F2F40, 0x10F2F65)], **MAP))
