"""Compares the lists and the scroll bars of the interface with the PC game, bit for bit, on random cases.

    python list.py [--rows N] [--seed S]

UI_LIST_HOST is the command of our side, ui_list_host. The PC runs on a UIList with its presenter, its columns and its
elements; the layout of one string (0xCAD8A0) and its drawing (0xCAFEA0) are answered here, they have their own bench.
"""
import argparse, os, random, re, subprocess, struct, sys
from pc import Pc, f32, THUNKS
from unicorn import x86_const as ux

LIST, PRESENTER, SORTER = 29670840, 29677568, 29675584
NAMES = {'L': 'columns 0xC94570, 0xC873D0, rows 0xC876E0, 0xC98650, 0xC94BB0, visible 0xC906F0, choice 0xC8B620, 0xC89A70, '
              'top 0xC89750, keys 0xC89800, draw 0xC86830, 0xC98790, 0xC98A10, 0xC950D0, room 0xC86800, 0xC90970, 0xC90A60, 0xC90E20',
         'S': 'sort 0xC9D7C0, 0xC9A630, 0xC95980, 0xC9CD40', 'T': 'sort of the time trials 0x1293A90, 0x12877F0', 'R': 'choice after a sort 0xC89E20', 'B': 'scroll bar 0xC76180, 0xC760C0, 0xC76310, 0xC789C0'}


def bits(v):
    return '%08x' % f32(v)


def token(s):
    return 'x' + ''.join('%04x' % ord(c) for c in s)


class Bench:
    def __init__(self):
        pc = self.pc = Pc()
        self.log = []
        self.world = pc.alloc(64)  # the numbers that small pieces of code load
        w = self.world
        load = b'\xd9\x05' + struct.pack('<I', w)
        self.code(0xC54C50, load + b'\xc3')                                                          # width of the viewport
        self.code(0xC54F40, b'\x8b\x44\x24\x04\xd9\x04\x85' + struct.pack('<I', w + 4) + b'\xc2\x0c\x00')  # GetBounds
        self.code(0xCAD4D0, b'\xd9\x81\x00\x02\x00\x00\xc2\x04\x00')  # the line of a string
        # Answers with the object: a call that the code around it makes with ecx in front.
        self.method(0xCAD8A0, 2, self.on_format)
        self.method(0xCAFEA0, 2, self.on_text)
        self.method(0xC87D60, 1, lambda t, a: self.enabled[a[0]] if a[0] < len(self.enabled) else 0)
        self.method(0xC90680, 2, self.on_state)
        self.method(0xC5F0B0, 0, lambda t, a: 0)
        self.method(0xC868E0, 0, lambda t, a: 0)
        self.method(0xC85CD0, 0, lambda t, a: 1)
        self.method(0x11090D0, 3, lambda t, a: 7)
        self.lists = self.table(LIST, 0x320, {0x0F4: (3, self.on_script), 0x1DC: (0, lambda t, a: 0), 0x190: (4, lambda t, a: 0),
                                              0x300: (2, lambda t, a: 0), 0x2AC: (1, lambda t, a: -1), 0x308: (0, lambda t, a: 0),
                                              0x17C: (0, lambda t, a: self.scene), 0x1C4: (0, lambda t, a: 4)})
        self.method(0xC560D0, 1, lambda t, a: 0)  # the super class has its own bench
        self.scene = 0
        self.presenters = self.table(PRESENTER, 0x180, {0x140: (0, lambda t, a: 0)})
        self.overlays = self.table(None, 0x200, {0x11C: (2, self.on_overlay)})
        # A scroll bar: the place of each of its parts, on the x87 stack.
        self.bars = self.table(None, 0x300, {0x178: (0, lambda t, a: 0), 0x1C8: (1, lambda t, a: 1), 0x1C4: (0, lambda t, a: 0),
                                             0x190: (4, lambda t, a: 0)})
        self.bar_part = pc.new('<I', self.bars)
        self.method(0xC59870, 3, lambda t, a: 0)
        at, stub = self.thunk(4, self.on_place), pc.alloc(64)
        # call the answer with the same words, then load what it left
        self.code(stub, b'\xff\x74\x24\x10' * 4 + b'\xe8' + struct.pack('<i', at - stub - 21) + b'\xd9\x05' +
                  struct.pack('<I', w + 24) + b'\xc2\x10\x00')
        self.code(0xC73DB0, b'\xe9' + struct.pack('<i', stub - 0xC73DB0 - 5))
        self.method(0xCA9790, 2, self.on_value)
        pc.write(pc.imports['_wtoi'], '<I', pc.thunk(1, lambda a: int(re.match(r'\s*[+-]?\d+|', pc.text(a[0]))[0] or 0), 0))
        real, stub = pc.thunk(1, self.on_real, 0), pc.alloc(64)
        self.code(stub, b'\xff\x74\x24\x04\xe8' + struct.pack('<i', real - stub - 9) + b'\x83\xc4\x04\xdd\x05' +
                  struct.pack('<I', w + 16) + b'\xc3')
        pc.write(pc.imports['_wtof'], '<I', stub)
        pc.mark()

    def on_place(self, o, a):  # UIScreenObject.GetPosition
        self.pc.write(self.world + 24, '<f', self.places[o])
        return 0

    def on_real(self, a):
        found = re.match(r'\s*[+-]?(\d+\.?\d*|\.\d+)|', self.pc.text(a[0]))[0]
        self.pc.write(self.world + 16, '<d', float(found or 0))
        return 0

    def on_value(self, string, a):  # UUIString::GetValue
        self.pc.write(a[0], '<3I', *self.pc.string(self.texts[string]))
        return a[0]

    def code(self, at, data):
        self.pc.uc.mem_write(at, data)

    def thunk(self, words, answer):
        """An answer that hears the object too."""
        pc = self.pc
        return pc.thunk(words, lambda a: answer(pc.uc.reg_read(ux.UC_X86_REG_ECX), a), 4 * words)

    def method(self, at, words, answer):
        self.code(at, b'\xe9' + struct.pack('<i', self.thunk(words, answer) - at - 5))

    def table(self, base, size, changes):
        at = self.pc.alloc(size)
        if base:
            self.code(at, bytes(self.pc.uc.mem_read(base, size)))
        for slot, (words, answer) in changes.items():
            self.pc.write(at + slot, '<I', self.thunk(words, answer))
        return at

    # ---- what the PC calls ----
    def on_format(self, string, a):
        pc = self.pc
        box = pc.read(a[0], '<4f')
        if box[0] != box[0]:
            raise ValueError('no box')
        self.log.append(' '.join(map(bits, box)))
        natural, tall = pc.read(string + 0x204, '<2f')
        clip = pc.read(string + 0x96, '<B')
        pc.write(string + 0xD4, '<2f', min(natural, box[2]) if clip else natural, struct.unpack('<f', struct.pack('<f', tall))[0] * 1.25)
        return 0

    def on_text(self, string, a):
        self.log.append(' '.join(map(bits, self.pc.read(a[1], '<4f'))))
        return 0

    def on_overlay(self, picture, a):
        self.log.append('o%d %s' % (0, ' '.join(map(bits, self.pc.read(a[1], '<4f')))))
        return 0

    def on_state(self, presenter, a):
        if a[0] < self.rows:
            self.pc.write(self.items + 0x24 * a[0] + 0x20, '<B', a[1])
        return 1

    def on_script(self, o, a):
        self.pc.write(a[1], '<I', 1)
        return 0

    # ---- one case ----
    def string(self, c):
        pc, at = self.pc, self.pc.alloc(0x220)
        w, h, px, py, scale, line, clip, auto = c
        pc.write(at + 0x68, '<2f', px, py)
        pc.write(at + 0x96, '<B', clip)
        pc.write(at + 0xBC, '<B', auto)
        pc.write(at + 0xC0, '<2f', scale, scale)
        pc.write(at + 0xD4, '<2f', w, h)
        pc.write(at + 0x200, '<3f', line, w, line)
        return at

    def run_list(self, c):
        pc = self.pc
        edges, extents, bar, height_of, modes, index, top, any_, every, columns, rows, steps = c
        self.log, self.enabled, self.rows = [], [r[0] for r in rows], len(rows)
        o, p = pc.alloc(0x700), pc.alloc(0x200)
        pc.write(self.world, '<3f', height_of, edges[2] - edges[0], edges[3] - edges[1])
        pc.write(o, '<I', self.lists)
        pc.write(o + 0x200, '<4f', *edges)
        row_height, column_width, minimum, spacing, padding, around = extents
        for k, v in ((0x3E0, row_height), (0x3E8, minimum), (0x3F0, column_width), (0x3F8, around), (0x408, spacing), (0x410, padding)):
            pc.write(o + k, '<f', v)
        pc.write(o + 0x418, '<5i4BI', index, top, 0, 1, 4, modes[0], modes[1], 2, modes[2], 8 if any_ else 0)
        if bar:
            b = pc.alloc(0x500)
            pc.write(b + 0x460, '<f', bar)
            pc.write(o + 0x434, '<I', b)
        n = len(columns)
        cells, self.items, numbers = pc.alloc(0xAC * n), pc.alloc(0x24 * len(rows)), pc.alloc(4 * len(rows) + 4)
        for i, (size, header) in enumerate(columns):
            pc.write(cells + 0xAC * i + 8, '<I', self.string(header))
            pc.write(cells + 0xAC * i + SIZE, '<f', size)
        for i, row in enumerate(rows):
            texts = pc.alloc(0x8C * n)
            for k, one in enumerate(row[1:]):
                pc.write(texts + 0x8C * k, '<I', i)
                pc.write(texts + 0x8C * k + 8, '<I', self.string(one))
            pc.write(self.items + 0x24 * i + 0x10, '<4I', 100 + i, texts, n, n)
            pc.write(numbers + 4 * i, '<I', 100 + i)
        pc.write(o + 0x5FC, '<3I', numbers, len(rows), len(rows))
        pc.write(o + 0x618, '<I', p)
        pc.write(p, '<I', self.presenters)
        pc.write(p + 0x28, '<I', o)
        pc.write(p + 0x4C, '<6I', cells, n, n, self.items, len(rows), len(rows))
        pc.write(p + 0x64, '<I', 12 if every else 4)
        pc.write(o + 0x5C, '<I', 2)
        picture = pc.new('<I', self.overlays)
        pc.write(p + 0x74, '<4I', *[picture] * 4)
        pc.call(0xC86800, o, 0)  # nothing asks for the scroll bar
        out = self.log
        for i in range(n):
            out.append('%08x %08x' % (pc.read(cells + 0xAC * i + SIZE, '<I'), pc.read(cells + 0xAC * i + 0xA8, '<I')))
        out.append('%d %d %d |' % pc.read(o + 0x418, '<3i'))
        for what, a, b, d in steps:
            done = pc.call((0xC8B620, 0xC89750, 0xC89800)[what], o, *((a, b, 0) if what == 0 else (a, b) if what == 1 else (a, b, d)))
            chosen = pc.read(o + 0x608, '<2I')
            out.append('%d %d %d ' % (done, *pc.read(o + 0x418, '<2i')) +
                       ''.join(str(pc.read(self.items + 0x24 * i + 0x20, '<B')) for i in range(len(rows))) +
                       ''.join(',%d' % pc.read(chosen[0] + 4 * i, '<i') for i in range(chosen[1])) + ' |')
        pc.call(0xC86830, o, 0)
        return re.sub(r'\bo\d+ ', 'o ', ' '.join(out))


    def run_sort(self, c):
        pc = self.pc
        primary, secondary, reverse, exact, rows = c
        self.texts, n = {}, 2
        o, p, sorter = pc.alloc(0x700), pc.alloc(0x200), pc.alloc(0x100)
        items = pc.alloc(0x24 * len(rows))
        for i, row in enumerate(rows):
            texts = pc.alloc(0x8C * n)
            for k, one in enumerate(row):
                string = pc.alloc(16)
                self.texts[string] = one
                pc.write(texts + 0x8C * k + 8, '<I', string)
            pc.write(items + 0x24 * i + 0x10, '<4I', i, texts, n, n)
        pc.write(o, '<I', self.lists)
        pc.write(o + 0x42C, '<4B', 1, 2, 2, 0)
        pc.write(o + 0x5FC, '<3I', pc.alloc(4 * len(rows)), len(rows), len(rows))
        pc.write(o + 0x618, '<I', p)
        pc.write(p + 0x28, '<I', o)
        pc.write(p + 0x4C, '<6I', pc.alloc(0xAC * n), n, n, items, len(rows), len(rows))
        pc.write(sorter, '<I', SORTER)
        pc.write(sorter + 0x28, '<I', o)
        pc.write(sorter + 0x48, '<I4i', 1 | reverse[0] << 1 | reverse[1] << 2, -1, -1, primary, secondary)
        assert pc.call(0xC9D7C0, sorter, exact) == 1
        return ' '.join(str(pc.read(items + 0x24 * i + 0x10, '<I')) for i in range(len(rows)))

    def run_stretches(self, rows):
        pc, self.texts = self.pc, {}
        items = pc.alloc(0x24 * len(rows))
        for i, row in enumerate(rows):
            texts = pc.alloc(0x8C * 2)
            for k, one in enumerate(row):
                string = pc.alloc(16)
                self.texts[string] = one
                pc.write(texts + 0x8C * k + 8, '<I', string)
            pc.write(items + 0x24 * i + 0x10, '<4I', i, texts, 2, 2)
        pc.call(0x1293A90, 0, items, len(rows))
        return ' '.join(str(pc.read(items + 0x24 * i + 0x10, '<I')) for i in range(len(rows)))

    def run_sorted(self, c):
        pc = self.pc
        shown, any_, index, top, visible, enabled, order, chosen = c
        m = len(order)
        self.log, self.enabled, self.rows = [], enabled, m
        o, p = pc.alloc(0x700), pc.alloc(0x200)
        self.scene = pc.alloc(0x400) if shown is not None else 0
        if shown:
            pc.write(self.scene + 0x1E4, '<I', 0x40)
        self.items, numbers = pc.alloc(0x24 * m), pc.alloc(4 * m + 4)
        for i, one in enumerate(order):
            pc.write(numbers + 4 * i, '<I', 100 + i)
            pc.write(self.items + 0x24 * i + 0x10, '<4I', 100 + one, pc.alloc(0x8C), 1, 1)
            pc.write(self.items + 0x24 * i + 0x20, '<B', 2 if 100 + one in chosen else 0)
        picks = pc.alloc(4 * len(chosen) + 4)
        for i, one in enumerate(chosen):
            pc.write(picks + 4 * i, '<I', one)
        pc.write(o, '<I', self.lists)
        pc.write(o + 0x418, '<5i4BI', index, top, visible, 1, 4, 0, 0, 2, 0, 8 if any_ else 0)
        pc.write(o + 0x5FC, '<6I', numbers, m, m, picks, len(chosen), len(chosen))
        pc.write(o + 0x618, '<I', p)
        pc.write(p, '<I', self.presenters)
        pc.write(p + 0x28, '<I', o)
        pc.write(p + 0x58, '<3I', self.items, m, m)
        pc.call(0xC89E20, o)
        self.scene = 0
        at, count = pc.read(o + 0x5FC, '<2I')
        chosen = pc.read(o + 0x608, '<2I')
        return ('%d %d ' % pc.read(o + 0x418, '<2i') + ''.join(str(pc.read(self.items + 0x24 * i + 0x20, '<B')) for i in range(m)) +
                ''.join(',%d' % pc.read(chosen[0] + 4 * i, '<i') for i in range(chosen[1])) +
                ''.join(' %d' % pc.read(at + 4 * i, '<i') for i in range(count)))

    def run_bar(self, c):
        pc = self.pc
        start, end, part, least, place, bar = c
        out = []
        for value in part, place:  # SetMarkerSize on a bar that is laid out: only the number is read
            o = pc.alloc(0x500)
            pc.write(o, '<I', self.bars)
            pc.write(o + 0x3E0, '<2I', self.bar_part, self.bar_part)
            pc.write(o + 0x45C, '<f', part)
            pc.write(o + 0x47C, '<I', 2)
            pc.call(0xC789C0, o, value)
            out.append(pc.read(o + 0x45C, '<I'))
        o = pc.alloc(0x500)
        pc.write(o, '<I', self.bars)
        pc.write(o + 0x478, '<B', 1)
        pc.write(o + 0x468, '<f', least)
        pc.write(o + 0x454, '<3f', part, place, part)
        parts = [pc.alloc(0x200) for _ in range(3)]
        for i, at in enumerate(parts):
            pc.write(o + 0x3E0 + 4 * i, '<I', at)
            pc.write(at, '<I', self.bars)
        self.places = {parts[1]: start, parts[0]: end, o: bar, parts[2]: -1.0}
        pc.call(0xC76180, o)
        length = pc.read(parts[2] + 0x3C + 12, '<f')
        self.places[parts[2]] = length
        pc.call(0xC760C0, o)
        pc.call(0xC76310, o)
        return '%s %08x %08x %d %08x' % (bits(length), pc.read(parts[2] + 0x3C + 4, '<I'), pc.read(o + 0x44C, '<I'), out[1] != out[0], out[1])


SIZE = 0xA0  # CellSize in a cell of the schema


def number(r, top):
    return struct.unpack('<f', struct.pack('<f', r.choice((r.uniform(0, top), float(r.randrange(int(top) + 1))))))[0]


def cell(r):
    return (number(r, 300), r.choice((0.0, number(r, 40))), r.choice((0.0, number(r, 8))), r.choice((0.0, number(r, 8))),
            r.choice((1.0, number(r, 2))), number(r, 30) + 1, r.randrange(4), r.choice((0, 0, 1, 2, 3)))


def list_case(r):
    x, y = number(r, 400), number(r, 300)
    f = lambda v: struct.unpack('<f', struct.pack('<f', v))[0]
    edges = (x, y, f(x + number(r, 700) + 30), f(y + number(r, 500) + 30))
    extents = (number(r, 60) + 5, number(r, 200), number(r, 20), r.choice((0.0, number(r, 10))), r.choice((0.0, 5.0, 10.0, number(r, 12))),
               r.choice((0.0, number(r, 9))))
    n, m = r.randrange(1, 4), r.randrange(0, 14)
    rows = [[int(r.random() < 0.8)] + [cell(r) for _ in range(n)] for _ in range(m)]
    steps = [(r.randrange(3), r.randrange(-2, 15), r.randrange(2), r.randrange(2)) for _ in range(12)]
    steps = [(w, a if w < 2 else a & 1, b, d) for w, a, b, d in steps]
    return (edges, extents, r.choice((0.0, 16.0)), 1280.0, (r.choice((0, 1)), r.choice((0, 2, 2)), r.choice((0, 2))), r.randrange(-1, max(m, 1)),
            r.randrange(-1, max(m, 1)), r.randrange(2), r.randrange(2), [(number(r, 300), cell(r)) for _ in range(n)], rows, steps)


def list_line(c):
    edges, extents, bar, height_of, modes, index, top, any_, every, columns, rows, steps = c
    say = lambda one: ' '.join(map(bits, (one[0], one[1], one[2], one[3], one[4], one[5]))) + ' %d %d' % one[6:]
    height = struct.unpack('<f', struct.pack('<f', 1280.0 * struct.unpack('<f', struct.pack('<I', 0x3F0FFFFF))[0]))[0]
    parts = [' '.join(map(bits, edges + extents + (bar, height))), '%d %d %d %d %d %d %d' % (*modes, index, top, any_, every),
             '%d %d' % (len(columns), len(rows))]
    parts += [bits(size) + ' ' + say(header) for size, header in columns]
    parts += ['%d ' % row[0] + ' '.join(map(say, row[1:])) for row in rows]
    parts += [str(len(steps))] + ['%d %d %d %d' % s for s in steps]
    return 'L ' + ' '.join(parts)


def sort_case(r):
    kinds = (lambda: r.choice(('', 'a', 'B', 'Zz', 'zz', 'ab', 'Ab', 'aC', 'level %d' % r.randrange(5))), lambda: str(r.randrange(-9, 30)),
             lambda: '%d/%d' % (r.randrange(4), r.randrange(4)), lambda: '%.2f' % r.uniform(-3, 30), lambda: r.choice(('1.5', 'x', '3', '-', '+2', '1.2.3')))
    a, b = r.choice(kinds), r.choice(kinds)
    primary = r.randrange(2)
    return (primary, r.choice((-1, 1 - primary)), (r.randrange(2), r.randrange(2)), r.randrange(2), [(a(), b()) for _ in range(r.randrange(1, 40))])


def sort_line(c):
    primary, secondary, reverse, exact, rows = c
    return 'S %d %d %d %d %d %d ' % (primary, secondary, *reverse, exact, len(rows)) + ' '.join(token(t) for row in rows for t in row)


def stretch_case(r):
    return [(r.choice(('one', 'two')), r.choice(('', 'A', 'B', 'b', 'BB', 'AB'))) for _ in range(r.randrange(1, 40))]


def stretch_line(rows):
    return 'T %d ' % len(rows) + ' '.join(token(t) for row in rows for t in row)


def sorted_case(r):
    m = r.randrange(1, 14)
    order = r.sample(range(m), m)
    chosen = r.sample(range(100, 102 + m), r.randrange(0, 4) if m > 2 else 1)
    return (r.choice((None, 0, 1, 1)), r.randrange(2), r.randrange(-1, m), r.randrange(-1, m), r.randrange(0, 7),
            [int(r.random() < 0.8) for _ in range(m)], order, chosen)


def sorted_line(c):
    shown, any_, index, top, visible, enabled, order, chosen = c
    return 'R ' + ' '.join(map(str, (shown or 0, any_, index, top, visible, len(order), *enabled, *order, len(chosen), *chosen)))


def bar_case(r):
    start = number(r, 400)
    return (start, number(r, 700), number(r, 1), number(r, 60), number(r, 1), number(r, 300))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rows', type=int, default=300)
    ap.add_argument('--seed', type=int, default=1)
    a = ap.parse_args()
    r, bench = random.Random(a.seed), Bench()
    cases = [(k, make(r)) for k, make in (('L', list_case), ('S', sort_case), ('T', stretch_case), ('R', sorted_case), ('B', bar_case)) for _ in range(a.rows)]
    lines = [{'L': list_line, 'S': sort_line, 'T': stretch_line, 'R': sorted_line, 'B': lambda c: 'B ' + ' '.join(map(bits, c))}[k](c) for k, c in cases]
    done = subprocess.run(os.environ['UI_LIST_HOST'].split(), input='\n'.join(lines) + '\n', capture_output=True, text=True, check=True)
    ours = done.stdout.splitlines()
    wrong = {}
    for i, ((kind, c), mine) in enumerate(zip(cases, ours)):
        bench.pc.reset()
        try:
            theirs = {'L': bench.run_list, 'S': bench.run_sort, 'T': bench.run_stretches, 'R': bench.run_sorted, 'B': bench.run_bar}[kind](c)
        except (RuntimeError, ValueError) as e:
            theirs = 'PC: %s' % e
        mine = re.sub(r'\bo\d+ ', 'o ', mine)
        if theirs.split() != mine.split():
            wrong.setdefault(kind, []).append((i, theirs.split(), mine.split()))
    for kind, name in NAMES.items():
        n = sum(k == kind for k, _ in cases)
        print(f'{name}: {n} cases, {len(wrong.get(kind, []))} different')
        for i, theirs, mine in wrong.get(kind, [])[:3]:
            at = next((k for k, (x, y) in enumerate(zip(theirs, mine)) if x != y), min(len(theirs), len(mine)))
            print('  case', i, 'at', at, 'PC', ' '.join(theirs[max(at - 4, 0):at + 6]), '| ours', ' '.join(mine[max(at - 4, 0):at + 6]))
    return bool(wrong)


if __name__ == '__main__':
    sys.exit(main())
