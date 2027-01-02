"""SeqAct_CrossFadeMusicTracks: the volume of every track, tick by tick, in the PC program and in ours.

The unit test me_music_tracks_for_the_pc_bench writes random orders for the actions of two maps and the volumes of our
tracks (ME_MUSIC). Here the PC's own functions get the same orders: Activated 0x00fbb200, UpdateOp 0x00fba0d0, the bank
0x00fbb0d0, the new track 0x00fba8c0, "plays it already" 0x00fba810, FadeIn 0x00b6a300, FadeOut 0x00b6fe70, AdjustVolume
0x00b65e40, Stop 0x00b6f350 and the volume of a component, that is its clock 0x00b6f595, the three factors 0x00b6fac9 and
the end of a fade 0x00b6fcb4. We answer for the strings, the search of the linked variables, the creation of a component
and the three script functions of PlayerController, which only pass their values on.

    python music.py FILE    (environment as for graphs.py)
"""
import collections, pathlib, struct, sys

import graphs
from unicorn import UC_HOOK_CODE, x86_const as ux

ACTIVATED, UPDATE, TRACK, START, SAME = 0xFBB200, 0xFBA0D0, 0xFBB0D0, 0xFBA8C0, 0xFBA810
AT_ONCE, FADE_IN, FADE_OUT, ADJUST, STOP = 0xFBA980, 0xB6A300, 0xB6FE70, 0xB65E40, 0xB6F350
OUT_VOLUME, ADJUST_VOLUME = 0xB65B30, 0xB65C20
RUNS = {ACTIVATED: 'Activated', UPDATE: 'UpdateOp', TRACK: 'the track of a type', START: 'a new track', SAME: 'the same track',
        FADE_IN: 'FadeIn', FADE_OUT: 'FadeOut', ADJUST: 'AdjustVolume', STOP: 'Stop', OUT_VOLUME: 'its volume', ADJUST_VOLUME: 'its level'}
SKIPPED, DEAD, ROW = 0x20000, 0x20000000, 0x24
CROSSFADE_NAME, ADJUST_NAME, OPCODES = 0x1FF8C58, 0x1FF8C40, 0x20504E0


class Pc(graphs.Pc):
    def __init__(self):
        super().__init__()
        self.entered = collections.Counter()
        for at in RUNS:
            self.uc.hook_add(UC_HOOK_CODE, lambda uc, at, size, _: self.entered.update([at]), begin=at, end=at)
        self.words, self.cues, self.ops, self.parts, self.floats, self.wanted = {}, {}, [], [], [], 0
        self.answer(0x40AEB0, 2, lambda a: self.this(), 4)                  # a string from a text
        self.answer(0x4036D0, 1, lambda a: 0, 0)                            # its end
        self.answer(0xFBA250, 2, lambda a: self.wanted, 0)                  # the linked string
        self.answer(0xFBAC20, 2, lambda a: 0, 0)                            # no bank is linked
        self.answer(0xFBAD20, 1, lambda a: self.banks[self.read(a[0], '<I')], 0)  # the bank of a name
        self.answer(0x1117920, 3, self.make_name, 12)
        self.answer(0x1104A10, 2, self.path, 8)                             # the path of a cue
        self.answer(0x4098E0, 1, lambda a: int(self.read(self.this(), '<I') == self.read(a[0], '<I')), 4)
        self.answer(0xE1BE20, 2, self.linked, 8)                            # the linked floats
        self.answer(0x11090D0, 3, lambda a: a[0], 12)                       # a script function by its name
        self.answer(0xFB95B0, 3, self.fade_script, 12)
        self.answer(0xB6B550, 6, self.component, 0)
        for at, words in ((0xB6F130, 1), (0xB371B0, 1), (0xB64DD0, 1)):     # what Stop tells the device and the script
            self.answer(at, words, lambda a: 0, 4 if at != 0xB6F130 else 0)
        self.write(CROSSFADE_NAME, '<II', 0x111, 0)
        self.write(ADJUST_NAME, '<II', 0x222, 0)
        self.player = self.alloc(0x400)
        table = self.alloc(0x400)
        self.write(self.player, '<I', table)
        self.write(table + 0x2C4, '<I', self.thunk(1, lambda a: self.player, 0))
        self.write(table + 0xF4, '<I', self.thunk(3, self.script_call, 12))
        self.write(self.info + 0xCE0, '<I', self.player)
        self.write(self.world + 0x40, '<I', 0)
        self.sound = self.alloc(0x400)  # the functions of a cue that are told about a start and an end
        for slot, words in ((0x118, 2), (0x11C, 1)):
            self.write(self.sound + slot, '<I', self.thunk(words, lambda a: 0, 4 * words))
        self.operand = self.thunk(2, self.number, 8)
        self.node = self.new('<4I', 0, 0, 0, 0)
        self.group = self.alloc(0x200)
        self.write(self.group + 0x15C, '<f', 1.)
        self.later = []

    def word(self, text):
        return self.words.setdefault(text, len(self.words) + 1)

    def make_name(self, a):
        text = self.text(a[0])
        self.write(self.this(), '<II', self.word(text) if text and text != 'None' else 0, 0)
        return self.this()

    def path(self, a):
        self.write(a[0], '<III', self.this(), 1, 1)
        return a[0]

    def linked(self, a):
        value = self.floats.pop(0)
        self.write(a[0], '<III', self.new('<I', self.new('<I', value)), 1, 1)
        return 0

    def script_call(self, a):
        """ClientCrossFadeMusicTrack and ClientAdjustMusicTrackVolume run after the native function that calls them."""
        if a[0] == 0x111:
            self.later.append((AT_ONCE, self.read(a[1], '<I'), self.new('<9I', *self.read(a[1] + 4, '<9I'))))
        else:
            op, time, level = self.read(a[1], '<III')
            self.later.append((ADJUST, op, time, level))
        return 0

    def fade_script(self, a):
        self.later.append((FADE_OUT, a[0], a[1], a[2]))
        return 0

    def number(self, a):
        self.write(a[1], '<I', self.queue.pop(0))
        return 0

    def component(self, a):
        at, kind = self.make('AudioComponent')
        self.write(at + 0x58, '<I', a[0])
        for field, value in (('FadeInStopTime', -1.), ('FadeOutStopTime', -1.), ('AdjustVolumeStopTime', -1.), ('FadeInTargetVolume', 1.),
                             ('FadeOutTargetVolume', 1.), ('AdjustVolumeTargetVolume', 1.), ('CurrAdjustVolumeTargetVolume', 1.)):
            self.put(at, kind, field, '<f', value)
        self.write(at + 0x194, '<f', 1.)
        self.parts.append(at)
        return at

    def run(self, address, this, *args):
        answer = self.call(address, this, *args)
        while self.later:
            what, op, *rest = self.later.pop(0)
            if what == AT_ONCE:
                self.call(AT_ONCE, op, *rest)
                continue
            part = self.read(op + 0xFC, '<I')
            if not part:
                continue
            if what == FADE_OUT:
                self.call(FADE_OUT, part, *rest)
                self.write(op + 0xF4, '<II', 0, 0)
            else:
                self.queue = list(rest)
                code = self.new('<4B', 0x1E, 0x1E, 0x16, 0)
                keep = self.read(OPCODES + 4 * 0x1E, '<I')
                self.write(OPCODES + 4 * 0x1E, '<I', self.operand)
                self.call(ADJUST, part, self.new('<4I', 0, 0, 0, code), 0)
                self.write(OPCODES + 4 * 0x1E, '<I', keep)
        return answer

    def piece(self, first, last, part, dt):
        """A part of 0x00b6f570, from one address to one of the others."""
        uc, frame = self.uc, graphs.program.STACK + 0xE0000
        for r, v in (('ESI', part), ('EBP', frame), ('ESP', frame - 0x400), ('EDI', self.scratch), ('EBX', 0), ('EAX', 0)):
            uc.reg_write(getattr(ux, 'UC_X86_REG_' + r), v)
        self.write(frame + 8, '<I', self.group)
        self.write(frame + 0x14, '<f', dt)
        uc.reg_write(ux.UC_X86_REG_FPSW, 0)
        uc.reg_write(ux.UC_X86_REG_FPTAG, 0xFFFF)
        uc.reg_write(ux.UC_X86_REG_FPCW, 0x027F)
        uc.reg_write(ux.UC_X86_REG_MXCSR, 0x1F80)
        found = []
        hooks = [uc.hook_add(UC_HOOK_CODE, lambda uc, at, size, _: (found.append(at), uc.emu_stop()), begin=at, end=at) for at in last]
        uc.emu_start(first, graphs.program.STOP, count=2000)
        for hook in hooks:
            uc.hook_del(hook)
        return found[0]

    def volume(self, part, dt):
        """One update of a component. None: it does not play any more."""
        self.piece(0xB6F595, [0xB6F5BE], part, dt)
        self.piece(0xB6FAC9, [0xB6FB6C], part, dt)
        volume = self.read(part + 0x184, '<f')
        if self.piece(0xB6FCB4, [0xB6FCDA, 0xB6FCF1], part, dt) == 0xB6FCF1:
            self.call(STOP, part)
            return None
        return volume


def main(path):
    pc = Pc()
    pc.scratch = pc.alloc(0x40)
    rows = [row.split('\t') for row in pathlib.Path(path).read_text().splitlines()]
    pc.banks, banks, count = {}, [], 0
    for n in range(2):
        op, kind = pc.make('SeqAct_CrossFadeMusicTracks')
        bank = pc.alloc(0x100)
        links = pc.alloc(4 * graphs.IN)
        pc.put(op, kind, 'InputLinks', '<III', links, 4, 4)
        pc.put(op, kind, 'TrackBankName', '<II', pc.word(f'bank {n}'), 0)
        pc.write(op + 0x94, '<I', pc.alloc(0x40))  # the first output
        pc.write(op + 0x108, '<f', 0.)
        pc.banks[pc.word(f'bank {n}')] = bank
        banks.append(bank)
        pc.ops.append(op)
    cues, tables, starts, playing, values, bad, first, active, ours, step, last = {}, [{}, {}], 0, {}, 0, collections.Counter(), {}, set(), {}, 0, []

    def check(what, line, a, b):
        nonlocal values
        values += 1
        if a != b and not (isinstance(a, float) and isinstance(b, float) and abs(a - b) <= 2e-6 * max(1, abs(b))):
            bad[what] += 1
            first.setdefault(what, f'    line {line}: ours {a}, PC {b}, after {last[-4:]}')

    def cue(n):
        if n not in cues:
            cues[n] = pc.alloc(0x100)
            pc.write(cues[n], '<I', pc.sound)
            pc.write(cues[n] + 0x44, '<I', pc.node)
            pc.write(cues[n] + 0x88, '<f', 1.)
        return cues[n]

    def set_input(op, which):
        links = pc.read(op + 0x88, '<I')
        for i in range(4):
            pc.write(links + graphs.IN * i + 0xC, '<I', int(i == which))

    def update(n):
        if pc.run(UPDATE, pc.ops[n], 0):
            active.discard(n)

    def order(n, which):
        set_input(pc.ops[n], which)
        active.add(n)
        pc.run(ACTIVATED, pc.ops[n])
        update(n)

    pending, mine = [], []
    for line, (kind, *v) in enumerate(rows, 1):
        if kind in ('play', 'fade', 'level', 'collect'):
            last.append(' '.join([kind, *v]))
        if kind == 'track':
            n, name, number, *values_ = v
            tables[int(n)][name] = (*map(int, values_), pc.word(name), 0, cue(int(number)), 0)
            table = list(tables[int(n)].values())
            data = pc.new('<%dI' % (9 * len(table)), *(x for row in table for x in row))
            pc.write(banks[int(n)] + 0x9C, '<III', data, len(table), len(table))
        elif kind == 'play':
            text = pc.alloc(0x100)
            pc.write(text + 0x8C, '<III', *pc.string(v[1]))
            pc.wanted = text
            order(int(v[0]), 0)
        elif kind == 'fade':
            order(int(v[0]), 2)
        elif kind == 'level':
            pc.floats = [int(v[1]), int(v[2])]
            order(int(v[0]), 3)
        elif kind == 'collect':
            for op in pc.ops:
                part = pc.read(op + 0xFC, '<I')
                if part and pc.read(part + 0xC, '<I') & DEAD:
                    pc.write(op + 0xFC, '<I', 0)
        elif kind == 'start':
            mine.append(int(v[1]))
        elif kind == 'end':  # the sound of ours came to its end: that of the PC too
            pending.append(int(v[0]))
        elif kind == 'tick':
            step += 1
            dt, now = (struct.unpack('<f', struct.pack('<I', int(x)))[0] for x in v)
            pc.write(pc.info + 0xC34, '<f', now)
            for n in sorted(active):
                update(n)
            ours = {}
        elif kind == 'is':
            ours[int(v[0])] = struct.unpack('<f', struct.pack('<I', int(v[1])))[0]
        elif kind == 'action':
            n = int(v[0])
            if n == 0:  # all volumes of this tick are known
                check('the tracks that start', line, mine, [next(k for k, at in cues.items() if at == pc.read(p + 0x58, '<I')) for p in pc.parts])
                for number, part in enumerate(pc.parts):
                    if not pc.read(part + 0x5C, '<I'):
                        check('a track that has ended', line, ours.get(number), None)
                        continue
                    volume = pc.volume(part, dt)
                    if number in pending:
                        if pc.read(part + 0x5C, '<I'):
                            pc.call(STOP, part)
                        continue
                    if volume is not None:
                        volume = max(volume, 2. ** -126)
                    check('the volume of a track', line, ours.get(number), volume)
                pending = []
            op = pc.ops[n]
            name = pc.read(op + 0xF4, '<I')
            check('CurrTrackType', line, v[1], next((k for k, w in pc.words.items() if w == name), 'None'))
            check('NextTrackToPlayAt', line, struct.unpack('<f', struct.pack('<I', int(v[2])))[0], pc.read(op + 0x108, '<f'))
            check('the action waits', line, int(v[3]), int(n in active))
    print(f'{pathlib.Path(path).name}: {step} ticks, {len(pc.parts)} tracks, {values} values, {sum(bad.values())} differ')
    for what, many in bad.most_common():
        print(f'  {what}: {many}\n{first[what]}')
    print('  the PC ran: ' + ', '.join(f'{name} {pc.entered[at]}' for at, name in RUNS.items()))
    return bool(bad) or not all(pc.entered[at] for at in RUNS)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1]))
