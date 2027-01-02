"""Compares the pictures, the styles and the markup of the interface with the PC game, bit for bit, on random cases.

    python image.py [--rows N] [--seed S]

UI_IMAGE_HOST is the command of our side, ui_image_host. The calls to the canvas (0xC3D0F0) are what is compared.
"""
import argparse, os, pathlib, random, re, subprocess, sys
from pc import Pc, f32

NAMES = {'I': 'picture 0xC250C0, 0xC1FA70, 0xC24A90, 0xC24510', 'F': 'fade 0xC8F4B0',
         'T': 'own settings of a text 0xC8D870', 'P': 'own settings of a picture 0xC8D5C0',
         'K': 'markup of a text 0xCAAF90, 0xC87350',
         'G': 'draw of a slider 0xC5C480, option button 0x0126A7F0, image 0xC5B4F0, button 0xC5B630, label 0xC5B350, label button 0xC5B7A0, panel 0xE99050, scroll bar 0xC5BED0',
         'V': 'value of a slider 0xC57100, 0xC5C3B0, its keys 0xC849E0', 'N': 'choice of an option button 0x0126C1F0, C220, C260, C2C0, the choice it takes 0x01273210, the state of its arrows 0x0126AAD0',
         'O': 'keys of an option button 0x0126E060, its arrows 0x012681C0, its rows 0x0126AA10, its value 0x0126C330',
         'A': 'a colour, an opacity or an alignment given by a script 0xC8DAC0, 0xC92500, 0xC8DAF0, 0xC92530, 0xC8DC10',
         'E': 'slow start and end 0x011B3B80'}
LOCAL = pathlib.Path('E:/PSVita/Mirrors-Edge/MirrorsEdge-Data/game/TdGame/Localization')
# UICombinedStyleData and the two UIStyleOverride: offset, kind of value. f float, i 32 bits, b byte.
STYLE = [(0, 'ffffffffffff'), (0x30, 'i'), (0x38, 'ffff'), (0x48, 'ibbbb'), (0x5C, 'bb'), (0x6C, 'bb'), (0x70, 'fb'), (0x78, 'ffff')]
OWN = [(0, 'fffffffi')]
TEXT = OWN + [(0x20, 'iibbbbfb'), (0x34, 'ffff'), (0x44, 'i')]
PICTURE = OWN + [(0x20, 'ffff'), (0x3C, 'bb'), (0x4C, 'bb'), (0x50, 'i')]
STEP = {'f': 4, 'i': 4, 'b': 1}


def token(s):
    return 'x' + ''.join('%04x' % ord(c) for c in s)


def bits(v):
    return '%08x' % f32(v)


class Bench:
    def __init__(self):
        pc = self.pc = Pc()
        self.log = []
        table = pc.alloc(0x200)
        self.size = pc.alloc(16)
        for slot, k in ((0x114, 0), (0x118, 4)):  # width and height of a surface
            at = pc.alloc(16)
            pc.uc.mem_write(at, b'\xd9\x05' + (self.size + k).to_bytes(4, 'little') + b'\xc3')
            pc.write(table + slot, '<I', at)
        self.texture = pc.alloc(0x200)
        pc.write(self.texture, '<I', table)
        pc.write(self.texture + 0xB4, '<I', 1)
        pc.answer(0x4DF440, 1, lambda a: a[0], 0)  # the cast to a texture
        pc.answer(0x4DF150, 1, lambda a: 0, 0)     # the cast to a material
        pc.answer(0xC3D0F0, 12, self.on_tile, 0)
        # _copysign of the C library, called by its slot
        code = pc.alloc(64)
        pc.uc.mem_write(code, bytes.fromhex('dd442404d9e1f644241380 7402d9e0c3'))
        pc.write(0x1A8B60C, '<I', code)
        self.world = pc.alloc(0xD00)
        pc.answer(0xB822C0, 0, lambda a: self.world, 0)
        pc.answer(0xB371B0, 1, lambda a: 1, 4)
        pc.answer(0xC8CEE0, 1, self.on_done, 4)
        self.widgets()
        pc.mark()

    # A widget whose components log what they are asked to draw.
    def widgets(self):
        pc = self.pc
        self.value = pc.alloc(16)
        load = b'\xd9\x05' + self.value.to_bytes(4, 'little')
        pc.uc.mem_write(0xC54CF0, load + b'\xc3')           # the height of the viewport, not used by pictures
        pc.uc.mem_write(0xC73DB0, load + b'\xc2\x10\x00')  # GetPosition of the left arrow
        table = pc.alloc(0x200)
        pc.write(table + 0x118, '<I', pc.thunk(23, self.on_box, 0x5C))
        self.component = pc.new('<I', table)
        pc.answer(0xC93600, 1, lambda a: self.log.append('text') or 0, 4)
        pc.answer(0xC39220, 1, self.on_push, 4)
        pc.answer(0xC3A080, 0, lambda a: self.log.append('pop') or 0, 0)
        pc.answer(0xC8FF20, 3, lambda a: self.log.append('%08x' % a[1]) or 0, 12)
        table = pc.alloc(0x300)
        pc.write(table + 0x2D4, '<I', pc.thunk(1, lambda a: self.log.append(str(a[0])) or 0, 4))
        pc.write(table + 0x218, '<I', pc.thunk(2, lambda a: self.log.append('changed') or 0, 8))
        self.table = table
        pc.answer(0x126BE30, 0, lambda a: self.count, 0)
        pc.answer(0xC553D0, 3, lambda a: self.log.append('up' if a[0] == 11 else 'down') or 0, 0)
        pc.write(0x1FFC7A4, '<4I', 71, 0, 72, 0)  # the aliases IncrementSliderValue, DecrementSliderValue
        pc.write(0x1FFC74C, '<II', 73, 0)

    def on_box(self, a):
        self.log += ['%08x' % v for v in a[1:5] + a[9:11]]
        assert tuple(a[5:7]) == (0x3F800000, 0x3F800000) and not any(a[11:17]) and a[8] & 0xFFFF == 0x303
        return 0

    def on_push(self, a):
        m = self.pc.read(a[0], '<16I')
        assert [v for i, v in enumerate(m) if i != 13] == [0x3F800000 if i % 5 == 0 else 0 for i in range(16) if i != 13]
        self.log.append('%08x' % m[13])
        return 0

    def run_widget(self, c):
        pc = self.pc
        kind, which, more, edges, sizes, spread, whole, value = c
        self.log, at = [], pc.alloc(0x600)
        pc.write(at, '<I', self.table)
        pc.write(at + 0x200, '<4f', *edges)
        pc.write(at + 0x420, '<4fI', *spread, whole)
        pc.write(at + 0x454, '<4I', 11, 0, 12, 0)  # the sounds
        if kind == 'V':
            # GetValue leaves its answer in the coprocessor: a few bytes of code around it store it.
            code, out, read = pc.alloc(32), pc.alloc(4), ''
            pc.uc.mem_write(code, b'\xff\x74\x24\x04\xe8' + (0xC57100 - code - 9 & 0xFFFFFFFF).to_bytes(4, 'little') +
                            b'\xd9\x1d' + out.to_bytes(4, 'little') + b'\xc2\x04\x00')
            for part in 0, 1:
                pc.call(code, at, part)
                read += '%08x ' % pc.read(out, '<I')
            if which:
                return read + '%d %08x' % (pc.call(0xC5C3B0, at, f32(value), more), pc.read(at + 0x420, '<I'))
            event = pc.alloc(0x40)
            pc.write(event + 0x20, '<I', 71 if more else 72)
            assert pc.call(0xC849E0, at, event) == 1
            assert self.log in ([], ['up' if more else 'down', 'changed'])
            return read + '%d %08x' % (len(self.log) > 0, pc.read(at + 0x420, '<I'))
        pc.write(self.value, '<f', value)
        slots, address, last = [([0x3E0, 0x3E4, 0x3E8], 0xC5C480, []), ([0x44C, 0x450], 0x126A7F0, []), ([0x410], 0xC5B4F0, []),
                                ([0x3DC], 0xC5B630, []), ([0x418, 0x414], 0xC5B350, ['text']), ([0x3DC, 0x41C], 0xC5B7A0, ['text']),
                                ([0x3E0], 0xE99050, []), ([0x3DC], 0xC5BED0, [])][which]
        for k in slots:
            pc.write(at + k, '<I', self.component)
        if which == 0:
            pc.write(at + 0x438, '<I', more)
            for k, v in zip((0x43C, 0x444, 0x44C), sizes):
                pc.write(at + k, '<f', v)
        pc.call(address, at, 0)
        if which == 1:
            assert self.log[-2:] == ['text', 'pop']
            return ' '.join(self.log[:-2])
        assert [v for v in self.log if v == 'text'] == last and (not last or self.log[-1] == 'text'), (which, self.log)
        return ' '.join(v for v in self.log if v != 'text')

    # An option button with a list of its own. What it calls is logged, and answered here.
    def run_option(self, c):
        pc = self.pc
        _, key, event, focused, more, now, until, height, count, all_rows, enabled, index = c
        if not hasattr(self, 'option'):
            say = lambda *w: self.log.append(w) or 0
            table = self.option = pc.alloc(0x400)
            for slot, words, answer in ((0x160, 2, lambda a: say('focus')), (0x2BC, 0, lambda a: self.more), (0x2C0, 0, lambda a: self.more)):
                pc.write(table + slot, '<I', pc.thunk(words, answer, 4 * words))
            for address, words, answer in ((0x126BEE0, 2, lambda a: say('state', *a[:2])), (0xC5A110, 2, lambda a: self.focused),
                                           (0x734850, 0, lambda a: 55), (0x1267CA0, 1, lambda a: say('left')),
                                           (0x1267C60, 1, lambda a: say('right')), (0xC83B10, 1, lambda a: say('above')),
                                           (0xC56070, 6, lambda a: say('dock', *a[:6]))):
                pc.answer(address, words, answer, 4 * words)
            self.value = pc.alloc(16)
            load = b'\xd9\x05' + self.value.to_bytes(4, 'little')
            pc.uc.mem_write(0xB831A0, b'\xdd\x05' + (self.value + 8).to_bytes(4, 'little') + b'\xc3')
            pc.uc.mem_write(0xC54F40, load + b'\xc2\x0c\x00')
            pc.write(0x1FFC704, '<II', 81, 0), pc.write(0x1FFC70C, '<II', 82, 0), pc.write(0x1FFC74C, '<II', 73, 0)
            lists = pc.alloc(0x40)
            pc.write(lists + 0x10, '<I', pc.thunk(3, self.on_rows, 12))
            pc.write(lists + 0x18, '<I', pc.thunk(3, lambda a: self.enabled >> (a[2] - 10) & 1, 12))
            self.rows = pc.new('<I', lists)
            pc.mark()
        self.log, self.focused, self.more, self.count, self.enabled = [], focused, more, count, enabled
        at, input = pc.alloc(0x600), pc.alloc(0x40)
        pc.write(at, '<I', self.option)
        pc.write(at + 0x3F0, '<II', pc.alloc(0x400), pc.alloc(0x400))
        pc.write(at + 0x448, '<I', all_rows)
        pc.write(at + 0x4A0, '<II', self.rows, self.rows)
        pc.write(at + 0x4B0, '<f', until)
        pc.write(input + 0x10, '<I', event)
        pc.write(input + 0x20, '<I', (99, 73, 81, 82)[key])
        pc.write(self.value + 8, '<d', now)
        pc.call(0x126E060, at, input)
        assert self.log[:2] == [('state', 0, 0), ('state', 0, 1)]
        done = [w for w in self.log[2:] if w[0] != 'state']
        moved = (('left',) in done) or (('right',) in done)
        assert not moved or ('state', 55, key - 2) in self.log and ((('left',) in done) == (key == 2))
        out = '%d %d %d ' % (('focus',) in done, moved, ('above',) in done)
        self.log = []
        pc.write(self.value, '<f', height)
        pc.call(0x12681C0, at)
        for _, face, target, side, padding, unit, _ in self.log:
            assert target == at and not unit
            out += '%d %d %08x ' % (face, side, padding)
        pc.write(at + 0x454, '<i', index)
        value = pc.call(0x126C330, at)
        out += '%d ' % (value - (value >> 31 << 32))
        rows = pc.alloc(16)
        pc.call(0x126AA10, at, 0, 0, rows, all_rows)
        data, n = pc.read(rows, '<2I')
        return (out + ' '.join(str(pc.read(data + 4 * i, '<I')) for i in range(n))).strip()

    def on_rows(self, a):
        data = self.pc.alloc(64)
        self.pc.write(data, '<16I', *range(10, 26))
        self.pc.write(a[2], '<3I', data, self.count, 16)
        return 1

    def run_choice(self, c):
        pc = self.pc
        _, index, self.count, wrap, new, players, focused = c
        self.log, at = [], pc.alloc(0x600)
        pc.write(at, '<I', self.table)
        pc.write(at + 0x448, '<I', wrap * 2)
        pc.write(at + 0x454, '<i', index)
        pc.write(at + 0x4A0, '<II', 1, 1)
        out = [str(pc.call(a, at)) for a in (0x126C1F0, 0x126C220)]
        for a in (0x126C260, 0x126C2C0):
            self.log = []
            pc.call(a, at)
            out.append(self.log[0] if self.log else '-1')
        self.log, self.focused = [], focused
        if not hasattr(self, 'states'):
            pc.answer(0x1273020, 2, lambda a: self.log.append(f'{a[0] - (a[0] >> 31 << 32)} {a[1]}') or 0, 8)
            pc.answer(0xC5A110, 2, lambda a: self.focused, 8)
            pc.answer(0x734820, 0, lambda a: 2, 0)
            pc.write(self.table + 0x2BC, '<2I', 0x126C1F0, 0x126C220)
            pc.write(0x1FFC674, '<2I', 1, 0x1000)  # the classes: enabled, disabled
            self.states = {1: '1', 0x1000: '0', 2: '2'}
        pc.write(at + 0xAC, '<B', players)
        pc.call(0x1273210, at, new)
        out += [self.log[0] if self.log else '- -', str(pc.read(at + 0x454, '<i'))]
        pc.write(at + 0x454, '<i', index)
        out += [self.states[pc.call(0x126AAD0, at, side)] for side in (0, 1)]
        return ' '.join(out)

    def on_tile(self, a):
        self.log += ['%08x' % v for v in a[1:9]]
        return 0

    def on_done(self, a):
        self.done = 1
        return 0

    def put(self, at, layout, values):
        values = iter(values)
        for offset, kinds in layout:
            for k in kinds:
                self.pc.write(at + offset, {'f': '<f', 'i': '<I', 'b': '<B'}[k], next(values))
                offset += STEP[k]

    def get(self, at, layout):
        for offset, kinds in layout:
            for k in kinds:
                v = self.pc.read(at + offset, '<B' if k == 'b' else '<I')
                yield '%08x' % v if k == 'f' else str(v)
                offset += STEP[k]

    def run(self, c):
        pc = self.pc
        pc.reset()
        if c[0] in 'GV':
            return self.run_widget(c)
        if c[0] == 'N':
            return self.run_choice(c)
        if c[0] == 'O':
            return self.run_option(c)
        if c[0] == 'A':
            _, which, picture, own, new, down, align = c
            if not hasattr(self, 'custom'):
                self.custom = True
                for a in (0xC8D960, 0xC8F770):  # the component takes its style again
                    pc.answer(a, 0, lambda a: self.log.append('1') or 0, 0)
            self.log, at = [], pc.alloc(0x200)
            place = at + (0x80 if picture else 0xF4)
            pc.write(place, '<4ff', *own[:5])
            pc.write(place + 0x1C, '<I', own[5])
            pc.write(place + 0x28, '<2B', *own[6:8])
            pc.write(place + 0x44, '<I', own[8])
            if which == 0:
                pc.call(0xC92500 if picture else 0xC8DAC0, at, *new)
            elif which == 1:
                pc.call(0xC92530 if picture else 0xC8DAF0, at, new[0])
            else:
                pc.call(0xC8DC10, at, down, align)
            return ' '.join([str(len(self.log)), *['%08x' % v for v in pc.read(place, '<5I')], *[str(pc.read(place + o, k)) for o, k in ((0x1C, '<I'), (0x28, '<B'), (0x29, '<B'), (0x44, '<I'))]])
        if c[0] == 'E':
            # The values of the script come one by one from the reader of a code byte.
            frame, out, left = pc.alloc(0x40), pc.alloc(16), list(c[1:])
            pc.write(frame + 0xC, '<I', pc.alloc(16))
            pc.write(0x20504E0, '<I', pc.thunk(2, lambda a: pc.write(a[1], '<f', left.pop(0)) or 0, 8))
            pc.call(0x11B3B80, 0, frame, out)
            return '%08x' % pc.read(out, '<I')
        if c[0] == 'K':
            _, plain, text = c
            string, list_ = pc.new('<3I', *pc.string(text)), pc.alloc(32)
            out = [str(pc.call(0xC87350, 0, string, plain))]
            pc.call(0xCAAF90, list_, string, plain)
            words = lambda at: token(pc.text(pc.read(at, '<I'))) if pc.read(at, '<I') else 'x'
            data, n = pc.read(list_ + 4, '<II')
            for i in range(n):
                chunk = pc.read(data + 4 * i, '<I')
                out.append(words(chunk + 4))
                if pc.read(chunk, '<I') == 0x1C4EBCC:
                    out += [words(chunk + 0x10), words(chunk + 0x1C), str(pc.call(0xCA9560, chunk, pc.alloc(12), pc.alloc(12)))]
            return ' '.join(out)
        if c[0] in 'TP':
            at, style = pc.alloc(0x200), pc.alloc(0x90)
            self.put(style, STYLE, c[1])
            self.put(at + (0xF4 if c[0] == 'T' else 0x80), TEXT if c[0] == 'T' else PICTURE, c[2])
            pc.call(0xC8D870 if c[0] == 'T' else 0xC8D5C0, at, style)
            return ' '.join(self.get(style, STYLE))
        self.log, self.done = [], 0
        if c[0] == 'F':
            _, kind, (alpha, target, left, last, rate), clock, dilation = c
            at, out = pc.alloc(0x100), pc.alloc(16)
            pc.write(at + 0x48, '<B3x5f', kind, alpha, target, left, last, rate)
            pc.write(self.world + 0xC34, '<f', clock)
            pc.write(self.world + 0xC2C, '<f', dilation)
            on = pc.call(0xC8F4B0, at, out)
            return ' '.join(['%d %d %d' % (on, pc.read(at + 0x48, '<B'), self.done),
                             '%08x' % pc.read(out, '<I'), '%08x' % pc.read(at + 0x4C, '<I'), '%08x' % pc.read(at + 0x54, '<I'), '%08x' % pc.read(at + 0x58, '<I')])
        _, adjust, align, whole, own, size, padding, style, box, extent, coordinates = c
        pc.write(self.size, '<ff', *size)
        at, params = pc.alloc(0x200), pc.alloc(0x58)
        pc.write(at + 0xC4, '<II', 1, self.texture if own else 0)
        pc.write(at + 0x70, '<I4f', self.texture, *style)
        pc.write(at + 0x64, '<ff', *padding)
        for i in range(2):
            pc.write(at + 0x98 + 16 * i, '<BB', adjust[i], align[i])
        pc.write(params, '<4f', *box)
        pc.write(params + 0x20, '<ff', *extent)
        pc.write(params + 0x28, '<4f', *coordinates)
        pc.write(params + 0x44, '<I', whole)
        pc.call(0xC250C0, at, 0, params)
        return ' '.join(self.log)


def cases(rows, seed):
    r = random.Random(seed)
    span = lambda a, b: r.choice([r.uniform(a, b), float(r.randint(int(a), int(b))), r.randint(int(a), int(b)) + .5])
    zero = [0., 0., 0., 0.]
    part = lambda s: r.choice([zero, zero, [span(-2, 64), span(-2, 64), span(1, s[0]), span(1, s[1])], [0., 0., -s[0], s[1]], [span(-1, 2), 0., 0., span(-64, 64)]])
    fill = lambda layout: [r.uniform(-2, 90) if k == 'f' else r.randint(0, 4) if k == 'b' else r.choice([0, r.randint(1, 1 << 20)]) for _, kinds in layout for k in kinds]
    lines = [t for f in ('INT', 'FRA', 'JPN') for p in sorted((LOCAL / f).glob('*')) for t in re.findall(r'="?([^"\r\n]*<[^"\r\n]*)', p.read_text('utf-16', 'replace') if p.read_bytes()[:2] == b'\xff\xfe' else p.read_text('latin-1'))]
    for i in range(rows // 2):
        kind = r.choice('GGGVVVN')
        if kind == 'N':
            count = r.randint(0, 6)
            yield 'N', r.randint(-1, max(count, 1)), count, r.randint(0, 1), r.randint(-2, 7), r.randint(0, 255), r.randint(0, 1)
            continue
        x, y = span(-20, 900), span(-20, 500)
        low = r.choice([0., 0., span(-10, 10)])
        high = low + r.choice([1., 10., span(0, 100), 0.])
        spread = [r.choice([r.uniform(low, high), low, high]), low, high, r.choice([0., 0., .1, 1., span(0, 9)])]
        yield (kind, r.randint(0, 7) if kind == 'G' else r.randint(0, 1), r.randint(0, 1), [x, y, x + span(1, 500), y + span(1, 90)],
               [span(1, 40) for _ in 'abc'], spread, r.randint(0, 1), span(-20, 900) if kind == 'G' else r.uniform(low - 1, high + 1))
    for i in range(rows):
        if i % 20 == 10:
            now = float(round(span(0, 99) * 64)) / 64  # the same number in a float and in a double
            yield ('O', r.randint(0, 3), r.choice([0, 0, 1, 2, 2]), r.randint(0, 1), r.randint(0, 1), now, r.choice([now, span(0, 99)]),
                   span(1, 90), r.randint(0, 12), r.randint(0, 1), r.getrandbits(12), r.randint(-2, 13))
            continue
        if i % 40 == 0:
            own = [r.choice([0., .5, 1.]) for _ in range(5)] + [r.randint(0, 7), r.randint(0, 3), r.randint(0, 3), r.randint(0, 255)]
            which = r.randint(0, 2)
            new = [r.choice([0., .5, 1.]) for _ in 'rgba'] if r.randint(0, 1) else own[:4] if which == 0 else [own[4]] * 4
            yield 'A', which, r.randint(0, 1) if which < 2 else 0, own, new, r.randint(0, 2), r.randint(0, 5)
            continue
        if i % 10 == 0:
            yield 'E', span(-2, 2), span(-2, 2), r.choice([0., 1., r.uniform(-.1, 1.1)])
            continue
        if i % 5 == 2:
            text = r.choice(lines)[:400] if lines and i % 2 else ''.join(r.choice('<<<>>>::\\ab/;\x02\x03\x02\x03') for _ in range(r.randint(1, 24)))
            yield 'K', r.choice([0, 0, 1]), text
            continue
        if i % 5 == 3:
            kind = r.choice('TP')
            own = fill(TEXT if kind == 'T' else PICTURE)
            own[7] = r.randint(0, 7)
            own[-1] = r.randint(0, 255 if kind == 'T' else 3)
            yield kind, fill(STYLE), own
            continue
        if i % 5 == 4:
            kind = r.choice([0, 1, 1, 1, 2, 2, 2])
            left = r.choice([0., r.uniform(0, 1), r.uniform(0, .05)]) if kind < 2 else r.uniform(0, 60)
            last = r.uniform(0, 3000)
            yield 'F', kind, (r.uniform(-.2, 1.3), r.uniform(-.2, 1.3), left, last, r.uniform(0, 6)), last + r.uniform(0, .07), r.choice([1., 1., .3])
            continue
        size = [float(r.choice([1, 8, 16, 32, 64, 128, 256, 512, 1024])) for _ in 'ab']
        yield ('I', [r.choice([0, 1, 2, 3, 4, 4]) for _ in 'ab'], [r.randint(0, 3) for _ in 'ab'], r.randint(0, 1), r.randint(0, 1), size,
               r.choice([[0., 0.], [span(-20, 9), span(-20, 9)]]), part(size), [span(-50, 900), span(-50, 500), span(1, 960), span(1, 544)],
               r.choice([[0., 0.], [span(1, 500), 0.], [span(1, 500), span(1, 500)]]), part(size))


def line(c):
    if c[0] == 'N':
        return ' '.join(map(str, c))
    if c[0] == 'O':
        return ' '.join(['O', *map(str, c[1:5]), *map(bits, c[5:8]), *map(str, c[8:])])
    if c[0] == 'A':
        _, which, picture, own, new, down, align = c
        return ' '.join(['A', str(which), str(picture), *map(bits, own[:5]), *map(str, own[5:]), *map(bits, new), str(down), str(align)])
    if c[0] == 'E':
        return ' '.join(['E', *map(bits, c[1:])])
    if c[0] in 'GV':
        kind, which, more, edges, sizes, spread, whole, value = c
        return ' '.join([kind, str(which), str(more), *map(bits, [*edges, *sizes, *spread]), str(whole), bits(value)])
    if c[0] == 'K':
        return f'K {c[1]} {token(c[2])}'
    if c[0] in 'TP':
        layouts = STYLE, TEXT if c[0] == 'T' else PICTURE
        return ' '.join([c[0]] + [bits(v) if k == 'f' else str(v) for layout, values in zip(layouts, c[1:]) for k, v in zip(''.join(x for _, x in layout), values)])
    if c[0] == 'F':
        return ' '.join(['F', str(c[1]), *map(bits, c[2]), bits(c[3]), bits(c[4])])
    _, adjust, align, whole, own, size, padding, style, box, extent, coordinates = c
    return ' '.join(['I', *map(str, [*adjust, *align, whole, own]), *map(bits, [*size, *padding, *style, *box, *extent, *coordinates])])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rows', type=int, default=3000)
    ap.add_argument('--seed', type=int, default=20261224)
    a = ap.parse_args()
    bench, rows = Bench(), list(cases(a.rows, a.seed))
    got = subprocess.run(os.environ['UI_IMAGE_HOST'].split(), input='\n'.join(map(line, rows)).encode() + b'\n', capture_output=True, check=True)
    ours = [v.strip() for v in got.stdout.decode().splitlines()]
    assert len(ours) == len(rows)
    bad = 0
    for kind, name in NAMES.items():
        n = same = 0
        first = None
        for c, o in zip(rows, ours):
            if c[0] != kind:
                continue
            n += 1
            try:
                p = bench.run(c)
            except RuntimeError as e:
                p = f'the PC function stopped: {e}'
            if p and p == o:
                same += 1
            else:
                first = first or (c, p, o)
        bad += n - same
        print(f'{name}: {n} cases, {same} the same bit for bit, {n - same} not')
        if first:
            print(f'  {first[0]}\n  PC   {first[1]}\n  ours {first[2]}')
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
