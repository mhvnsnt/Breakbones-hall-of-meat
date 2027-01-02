"""Compares the layout of texts with the PC game, bit for bit, on the fonts and the texts of the player's files.

    python bench.py PACKAGES [--rows N] [--seed S] [--only MWCTDL]

PACKAGES holds UI_Fonts_Final.upk, UI_Fonts_PS3.upk and EngineFonts.upk without compression (tools/me_unpack.py).
UI_TEXT_HOST is the command of our side, ui_text_host.
"""
import argparse, os, pathlib, random, re, struct, subprocess, sys
import fonts as reader
from pc import Pc, f32, real, STRING, WRAPPED_NODE, TEXT_NODE

LOCAL = pathlib.Path('E:/PSVita/Mirrors-Edge/MirrorsEdge-Data/game/TdGame/Localization')
WIDTHS = [960, 1280, 640, 1920, 1024, 480, 1366]
NAMES = {'M': 'measure 0xCAC1F0', 'W': 'wrap 0xCAC9F0', 'C': 'clip 0xCAC530', 'T': 'format 0xCAD8A0, render 0xCAFEA0', 'D': 'draw 0xC3D510',
         'L': 'text over the film of a load 0xC3DAF0',
         'B': 'box of a widget 0xC92B00, 0xC8FB30', 'A': 'size from the text 0xC931A0', 'K': 'order of the faces 0xC92790',
         'P': 'point of a widget with a ZDepth 0xC39E20, within 0.01 pixel', 'S': 'shadow 0x0127BAC0',
         'O': 'place of a text in its widget 0xC93600'}


def text_height(width):
    return real(f32(width * real(0x3F0FFFFF)))  # the constant of the game, 0x01C1B728


def token(s):
    return 'x' + ''.join('%04x' % ord(c) for c in s)


def h(*v):
    return ' '.join('%08x' % f32(x) for x in v)


class Bench:
    def __init__(self, packages, language=None):
        pc = self.pc = Pc()
        self.fonts = reader.read(packages, language)
        self.at = [pc.font(v) for v in self.fonts]
        for v, at in zip(self.fonts, self.at):
            slots = pc.read(at + 0x48, '<I')
            for i, t in enumerate(v['Textures']):
                if t:
                    texture = pc.alloc(0x100)
                    pc.write(texture + 0xB4, '<I', 1)
                    pc.write(texture + 0xC4, '<ii', *(t if isinstance(t, tuple) else (256, 256)))
                    pc.write(slots + 4 * i, '<I', texture)
        # The viewport, as the measure of a text asks for it.
        self.width = 960
        view = pc.alloc(64)
        pc.write(view + 8, '<I', pc.thunk(0, lambda a: self.width, 0))
        pc.write(view + 12, '<I', pc.thunk(0, lambda a: self.width * 9 // 16, 0))
        client = pc.alloc(0x100)
        target = pc.new('<I', view)
        pc.write(client + 0x44, '<I', target)
        engine = pc.alloc(0x300)
        pc.write(engine + 0x2C8, '<I', client)
        pc.write(0x1FF8B20, '<I', engine)
        self.owner = pc.alloc(0x200)
        pc.write(self.owner + 8, '<I', 0x200)
        self.canvas = pc.alloc(0x100)
        pc.write(self.canvas, '<fI', 1., target)
        self.whole_draw = bytes(pc.uc.mem_read(0xC3D510, 5))
        pc.answer(0xC3D510, 11, self.on_draw, 0)
        self.logged_draw = bytes(pc.uc.mem_read(0xC3D510, 5))
        pc.answer(0xC3C580, 3, lambda a: 1, 12)
        pc.answer(0x1046A40, 4, self.on_vertex, 16)
        pc.answer(0x1046BF0, 5, lambda a: 0, 20)
        # The text of one character, made with the formatting of the C library.
        pc.answer(0x5D0AB0, 3, self.one, 0)
        self.widget_calls()
        self.log = []
        self.drawn_at = None  # another place for the draw than for the layout, for scene.py
        pc.mark()

    # What a component asks of its widget and of its scene: answered from self.place, one row of the cases B and A.
    def widget_calls(self):
        pc = self.pc
        self.answers = pc.alloc(64)  # floats that the functions below give back
        for address, clean in ((0xC54C50, 0), (0xC54F40, 12)):
            pc.uc.mem_write(address, b'\xd9\x05' + struct.pack('<I', self.answers + clean) + b'\xc2' + struct.pack('<H', clean))
        scene = self.scene = pc.alloc(0x400)
        pc.write(scene + 0x168, '<I', 1)
        table = pc.alloc(0x300)
        for slot, words, answer, clean in ((0x170, 0, lambda a: scene, 0), (0x178, 0, lambda a: scene, 0),
                                           (0x1C4, 0, lambda a: bin(self.place[4]).count('1'), 0),
                                           (0x1C8, 1, lambda a: self.place[4] >> (a[0] & 0xFF) & 1, 4)):
            pc.write(table + slot, '<I', pc.thunk(words, answer, clean))
        self.widget_table = table
        self.component_table = pc.alloc(0x200)
        pc.write(self.component_table + 0x128, '<I', 0xC8FB30)
        pc.write(self.component_table + 0x148, '<I', pc.thunk(2, self.on_place, 8))
        pc.answer(0xC54C10, 1, self.on_size, 4)
        pc.answer(0xC54BD0, 1, lambda a: 0, 4)
        pc.answer(0xC8FD20, 1, self.on_style, 4)
        pc.answer(0xC23F80, 5, self.on_position, 20)
        # The value that the position had: never the new one.
        pc.write(self.answers + 32, '<f', -1.)
        pc.uc.mem_write(0xC23DE0, b'\xd9\x05' + struct.pack('<I', self.answers + 32) + b'\xc2\x10\x00')
        pc.answer(0xB371B0, 1, lambda a: 0, 4)
        # The styles of a shadow and of its text. The draw of the string is logged, for the cases S only.
        for address, words, answer, clean in ((0xC5F0B0, 0, lambda a: 0, 0), (0xC59810, 1, lambda a: 1, 4), (0xC4B0B0, 2, lambda a: 1, 8), (0xC4FE80, 1, lambda a: 1, 4), (0x798830, 1, lambda a: 1, 0),
                                              (0xC512C0, 1, lambda a: 0, 4), (0xC8D870, 1, self.on_shadow_style, 4), (0xCAF790, 1, lambda a: 1, 4)):
            pc.answer(address, words, answer, clean)
        self.whole_render = bytes(pc.uc.mem_read(0xCAFEA0, 5))
        pc.answer(0xCAFEA0, 2, self.on_render, 8)
        self.logged_render = bytes(pc.uc.mem_read(0xCAFEA0, 5))
        self.render(self.whole_render)

    def render(self, code):
        self.pc.uc.mem_write(0xCAFEA0, code)
        self.pc.uc.ctl_remove_cache(0xCAFEA0, 0xCAFEB0)

    def on_shadow_style(self, a):
        self.pc.write(a[0] + 0x30, '<I', self.at[self.place[0]])
        return 0

    def on_render(self, a):
        x, y, flags = *self.pc.read(self.box, '<II'), self.pc.read(self.box + 0x44, '<I')
        self.log.append((x, y, flags))
        return 0

    def on_place(self, a):
        self.log.append(self.pc.read(a[1], '<4I'))
        return 0

    def run_shadow(self, c):
        pc = self.pc
        font, height, parts, whole, at = self.place = c
        component = pc.alloc(0x200)
        pc.write(component, '<I', self.component_table)
        pc.write(component + 0x28, '<I', pc.alloc(0x400))
        pc.write(component + 0x80, '<I', pc.alloc(0x100))
        pc.write(component + 0x18C, '<ff', parts[1], parts[0])
        self.box = pc.alloc(0x58)
        pc.write(self.box, '<ff', *at)
        pc.write(self.box + 0x40, '<fI', height, whole)
        self.log = []
        self.render(self.logged_render)
        try:
            pc.call(0x127BAC0, component, 0, self.box)
        finally:
            self.render(self.whole_render)
        (x, y, shadow), (u, v, text) = self.log
        if (shadow, text) != (2, whole):  # the shadow has its own colour and no alignment
            return f'flags {shadow} {text}'
        return '%08x %08x %08x %08x' % (x, y, u, v)

    def on_size(self, a):
        self.pc.write(a[0], '<ff', *self.place[1])
        return 1

    def on_style(self, a):
        self.pc.write(a[0] + 0x20, '<ff', *self.place[8])
        self.pc.write(a[0] + 0x30, '<I', self.at[self.place[0]])
        self.pc.write(a[0] + 0x4C, '<BB', *self.align)
        return 1

    def on_position(self, a):
        self.log.append(a[1])
        return 0

    def run_place(self, kind, c):
        pc = self.pc
        font, view, edges, pixels, resolved, auto, least, clamp, padding, text = self.place = c
        widget, component, value = pc.alloc(0x400), pc.alloc(0x200), pc.alloc(0x100)
        pc.write(self.scene + 0x1F0, '<ff', *view)
        pc.write(self.answers, '<ff', view[0], 0.)
        pc.write(self.answers + 12, '<f', edges[3] - edges[1])
        pc.write(widget, '<I', self.widget_table)
        pc.write(widget + 0x5C, '<I', 2)
        pc.write(widget + 0x1F4, '<4B', *(1 if p else 5 for p in pixels))
        pc.write(widget + 0x200, '<4f', *edges)
        pc.write(component, '<I', self.component_table)
        pc.write(component + 0x28, '<I', widget)
        pc.write(component + 0x80, '<I', value)
        pc.write(component + 0x88, '<f', least[0])
        pc.write(component + 0xA0, '<I', auto & 1)
        pc.write(component + 0xA4, '<f', least[1])
        pc.write(component + 0xBC, '<I', auto >> 1)
        # ClampRegion[1]: a part of the widget, from its first edge.
        pc.write(component + 0xD8, '<fBBxxfBBxxBxxxI', clamp, 1, 1, 0., 1, 1, 0, clamp != 0.)
        pc.write(value + 0xD4, '<ff', *text)
        self.log = []
        if kind == 'O':
            pc.write(value + 0x40, '<I', 1)
            pc.call(0xC93600, component, 0)
            return '%08x %08x %08x %08x' % self.log[0]
        if kind == 'A':
            pc.call(0xC931A0, component, 0)
            return ' '.join('%08x' % v for v in self.log)
        box = pc.alloc(0x58)
        ok = pc.call(0xC92B00, component, 0, box)
        return '%08x %08x %08x %08x %08x' % (*pc.read(box, '<4I'), pc.read(box + 0x40, '<I')) if ok else 'not yet'

    def run_point(self, width, height, x, y, away):
        pc = self.pc
        out = pc.alloc(0x50) + 15 & ~15
        pc.call(0xC39E20, 0, out, width, height, f32(90.), pc.read(0x1F723DC, '<I'))
        m = pc.read(out, '<16f')
        x, y, _, w = (x * m[i] + y * m[4 + i] + away * m[8 + i] + m[12 + i] for i in range(4))
        # From the clip space to pixels, counted from the edge of the first pixel and not from its middle.
        return h((x / w + 1) * width / 2 + .5, (1 - y / w) * height / 2 + .5)

    def run_faces(self, docked, auto, face):
        pc = self.pc
        widget, component, stack = pc.alloc(0x400), pc.alloc(0x200), pc.alloc(12)
        pc.write(widget, '<I', self.widget_table)
        pc.write(widget + 0x1F4, '<4B', *(1 if d else 5 for d in docked))
        pc.write(component + 0x28, '<I', widget)
        pc.write(component + 0xA0, '<I', auto & 1)
        pc.write(component + 0xBC, '<I', auto >> 1)
        ok = pc.call(0xC92790, component, stack, face)
        data, n = pc.read(stack, '<II')
        return ' '.join([str(pc.read(data + 8 * i + 4, '<B')) for i in range(n)] + ['ok' if ok else 'circle'])

    def one(self, a):
        self.pc.write(a[0], '<3I', *self.pc.string(chr(a[2] & 0xFFFF)))
        return a[0]

    def on_draw(self, a):
        self.log.append((a[1], a[2], self.pc.text(a[3])))
        return 0

    def on_vertex(self, a):
        self.log.append(self.pc.read(a[0], '<II'))
        return len(self.log)

    def params(self, x, y, w, tall, sx, sy, font, height, gx=0., gy=0., align=(0, 0), whole=0):
        at = self.pc.alloc(0x58)
        self.pc.write(at, '<6fI2B', x, y, w, tall, sx, sy, font, *align)
        self.pc.write(at + 0x38, '<3fI', gx, gy, height, whole)
        return at

    def run(self, c):
        """The answer of the PC for one case, in the words of ours."""
        pc, kind, a = self.pc, c[0], c[1:]
        pc.reset()
        self.align = 0, 0
        if kind == 'O':
            self.align = a[-1]
            return self.run_place(kind, a[:-1])
        if kind == 'K':
            return self.run_faces(*a)
        if kind == 'P':
            return self.run_point(*a)
        if kind in 'BA':
            return self.run_place(kind, a)
        if kind == 'S':
            return self.run_shadow(a)
        if kind in 'MWCDL':
            font, width, sx, sy, gx, gy = a[:6]
            self.width = width
            height = text_height(width)
        if kind == 'M':
            p = self.params(0., 0., 0., 0., sx, sy, self.at[font], height, gx, gy)
            pc.call(0xCAC1F0, 0, p, pc.wide(a[6]), 0, 1)
            return '%08x %08x' % pc.read(p + 8, '<II')
        if kind == 'W':
            left, right, x, text = a[6:]
            p = self.params(left, 0., right, 0., sx, sy, self.at[font], height, gx, gy)
            lines = pc.alloc(12)
            pc.call(0xCAC9F0, 0, p, x, pc.wide(text), lines, 0x1C4E8B4, 0x7FFFFFFF)
            data, n, _ = pc.read(lines, '<3I')
            out = [str(n)]
            for i in range(n):
                s, k, _, w, tall = pc.read(data + 20 * i, '<5I')
                out.append('%08x %08x %s' % (w, tall, token(pc.text(s) if k else '')))
            return ' '.join(out)
        if kind == 'C':
            left, right, end, text = a[6:]
            p = self.params(left, 0., right, 0., sx, sy, self.at[font], height, gx, gy)
            s = pc.alloc(12)
            pc.call(0xCAC530, 0, p, pc.wide(text), s, 2 if end else 0, 1, 0)
            return '%08x %08x %s' % (*pc.read(p + 8, '<II'), token(pc.text(pc.read(s, '<I')) if pc.read(s + 4, '<I') else ''))
        if kind == 'L':
            x, y, right, text = a[6:]
            self.log = []
            wide, tall = pc.new('<f', right), pc.new('<f', 0.)
            pc.call(0xC3DAF0, 0, self.canvas, 1, x, y, wide, tall, self.at[font], pc.wide(text), struct.unpack('<I', struct.pack('<f', 0.))[0], 0, 0, 0x3F800000)
            return ' '.join([str(len(self.log))] + ['%08x %08x %s' % (p, q, token(t)) for p, q, t in self.log])
        if kind == 'D':
            x, y, whole, text = a[6:]
            pc.uc.mem_write(0xC3D510, self.whole_draw)
            pc.uc.ctl_remove_cache(0xC3D510, 0xC3D520)
            self.log = []
            pc.call(0xC3D510, 0, self.canvas, x, y, pc.wide(text), self.at[font], pc.new('<4f', 1, 1, 1, 1), sx, sy, gx,
                    pc.new('<f', height), int(whole))
            pc.uc.mem_write(0xC3D510, self.logged_draw)
            pc.uc.ctl_remove_cache(0xC3D510, 0xC3D520)
            corners = [(self.log[i], self.log[i + 3]) for i in range(0, len(self.log), 4)]
            return ' '.join([str(len(corners))] + ['%08x %08x %08x %08x' % (*p, *q) for p, q in corners])
        width, main, clip, clip_align, align, scale, least, x, y, w, tall, sx, sy, nodes = a
        self.width = width
        height = text_height(width)
        s = pc.alloc(0xDC)
        pc.write(s, '<I', STRING)
        pc.write(s + 0x28, '<I', self.owner)
        made = []
        for font, gx, gy, ax, ay, end, text in nodes:
            n = pc.alloc(0xC4)
            pc.call(0xCAA1A0, n, pc.wide(text))
            pc.write(n + 0x2C, '<3I', *pc.string(text))
            pc.write(n + 0x68, '<I', self.at[font])
            pc.write(n + 0x84, '<2B', ax, ay)
            pc.write(n + 0x87, '<B', end)
            pc.write(n + 0xB8, '<2f', gx, gy)
            made.append(n)
        pc.write(s + 0x3C, '<3I', pc.new('<%dI' % len(made), *made), len(made), len(made))
        pc.write(s + 0x78, '<I', self.at[main])
        pc.write(s + 0x94, '<4B', align, 0, clip, clip_align)
        pc.write(s + 0xB8, '<fB', least, scale)
        pc.write(s + 0xD0, '<I', 1)
        p = self.params(x, y, w, tall, sx, sy, 0, height)
        pc.call(0xCAD8A0, s, p, 0)
        data, n = pc.read(s + 0x3C, '<II')
        out = ['%08x %08x' % pc.read(s + 0xD4, '<II'), str(n)]
        for i in range(n):
            at = pc.read(data + 4 * i, '<I')
            ew, eh, zx, zy, flags = pc.read(at + 0x18, '<5I')
            text = pc.text(pc.read(at + 0x2C, '<I')) if pc.read(at + 0x30, '<I') else ''
            shown = real(ew) != 0 or real(eh) != 0
            out.append('%08x %08x %d %s' % (ew, eh, flags & 1, '%08x %08x %s' % (zx, zy, token(text)) if shown else '-'))
        self.log = []
        x, y, w, tall = self.drawn_at or (x, y, w, tall)
        pc.call(0xCAFEA0, s, self.canvas, self.params(x, y, w, tall, sx, sy, 0, height, align=(align, 0)))
        out.append(str(len(self.log)))
        out += ['%08x %08x %s' % (a, b, token(t)) for a, b, t in self.log]
        return ' '.join(out)

    def line(self, c):
        if c[0] == 'S':
            _, font, height, parts, whole, at = c
            return f'S {font} {h(height, *parts)} {whole} {h(*at)}'
        if c[0] in 'BAO':
            _, font, view, edges, pixels, resolved, auto, least, clamp, padding, text = c[:11]
            more = f' {c[11][0]} {c[11][1]}' if c[0] == 'O' else ''
            return f'{c[0]} {font} {h(*view, *edges)} {" ".join(map(str, pixels))} {resolved} {auto} {h(*least, clamp, *padding, *text)}' + more
        if c[0] == 'P':
            return 'P ' + h(*c[1:])
        if c[0] == 'K':
            return f'K {" ".join(map(str, c[1]))} {c[2]} {c[3]}'
        """The same case for ours."""
        kind, a = c[0], c[1:]
        if kind != 'T':
            out = [kind, str(a[0]), h(text_height(a[1]), *a[2:6])]
            for v in a[6:]:
                out.append(token(v) if isinstance(v, str) else h(v) if isinstance(v, float) else str(int(v)))
            return ' '.join(out)
        width, main, clip, clip_align, align, scale, least, x, y, w, tall, sx, sy, nodes = a
        out = [kind, f'{main} {clip} {clip_align} {align} {scale}', h(least, 1024., 768., x, y, w, tall, sx, sy, text_height(width)), str(len(nodes))]
        for font, gx, gy, ax, ay, end, text in nodes:
            out.append(f'{font} {h(gx, gy)} {ax} {ay} {end} {token(text)}')
        return ' '.join(out)


def texts(language=None):
    out = []
    for lang in [language] if language else ('INT', 'FRA', 'DEU', 'ESN', 'ITA', 'POR'):
        for f in sorted((LOCAL / lang).glob('TdGameUI.*')):
            raw = f.read_bytes()
            s = raw.decode('utf-16' if raw[:2] in (b'\xff\xfe', b'\xfe\xff') else 'cp1252', 'replace')
            out += [m.strip().strip('"').replace('\\n', '\n') for m in re.findall(r'^[^;\[=]+=(.*)$', s, re.M)]
    return sorted({x for x in out if 0 < len(x) < 700 and '\r' not in x})


def cases(count, seed, only, fonts, language=None):
    r = random.Random(seed)
    pool = texts(language)
    marks = " \t\n'-.,!?:é1Aa  \n\u20ac\u0178ß€ "

    def text(most=400):
        s = r.choice(pool)[:most]
        k = r.random()
        if k < .1: s = ''.join(r.choice(marks + 'abcdefW') for _ in range(r.randint(0, 40)))
        elif k < .3:
            for _ in range(r.randint(1, 4)):
                i = r.randint(0, len(s)); s = s[:i] + r.choice(marks) + s[i:]
        elif k < .35: s = r.choice(['', ' ', '\n', '\n\n', '\t', "'", 'W' * 60, ' a', 'a ', 'a\n', '\na'])
        return s.replace('\0', '')

    def scale(): return r.choice([1., 1., 1., .5, .75, 1.25, r.uniform(.2, 2)])
    def gap(): return r.choice([0., 0., 0., 1., -1., r.uniform(-3, 3)])
    def place(m): return r.choice([0., float(r.randint(0, m)), r.uniform(0, m)])
    def f(x): return real(f32(x))

    out = []
    for i in range(count):
        kind = only[i % len(only)]
        width, font = r.choice(WIDTHS), r.randrange(len(fonts))
        head = (kind, font, width, f(scale()), f(scale()), f(gap()), f(gap()))
        if kind == 'S':
            c = (kind, font, text_height(width), (f(r.choice([.06, .035, .04, .045, r.uniform(0, .3)])), f(r.choice([.06, .1, .08, .04, r.uniform(0, .3)]))),
                 r.randint(0, 1), (f(place(width)), f(place(500))))
        elif kind in 'BAO':
            # The left and the right of the auto width: the bench of A reads the width that it stores, so not both in pixels.
            tall = r.choice([width * 9 / 16, 544., 768.])
            x, y = f(place(width)), f(place(500))
            pixels = [r.randint(0, 1) for _ in range(4)]
            if kind == 'A':
                pixels[2] = pixels[3] = 0
            c = (kind, font, (float(width), f(tall)), (x, y, f(x + place(700)), f(y + place(300))), pixels,
                 r.choice([15, 15, 15, r.randint(0, 15)]), 3 if kind == 'A' else r.randint(0, 3), (f(r.choice([0., 50., place(400)])), f(r.choice([0., 30., place(300)]))),
                 f(r.choice([0., 0., 1., .7250691652297974, r.uniform(0, 1.2)])), (f(place(40)), f(r.uniform(-5, 30))), (f(place(600)), f(1 + place(90))))
            if kind == 'O':
                c += (r.randint(0, 3), r.randint(0, 3)),
        elif kind == 'K':
            c = kind, tuple(r.randint(0, 1) for _ in range(4)), r.randint(0, 3), r.randint(0, 3)
        elif kind == 'P':
            c = kind, width, width * 9 // 16, f(place(width)), f(place(width * 9 // 16)), f(r.choice([0., 1., 2., 3., r.uniform(0, 40)]))
        elif kind == 'M': c = head + (text(),)
        elif kind == 'W':
            left = f(place(width // 2)); right = f(left + r.choice([0., place(600), 5.]))
            c = head + (left, right, r.choice([left, left, f(left + place(300))]), text())
        elif kind == 'C':
            left = f(place(width // 2))
            c = head + (left, f(left + place(700)), r.random() < .5, text(150))
        elif kind == 'L': c = (kind, font, width, 1., 1., 0., 0., f(place(width)), f(place(500)), f(r.choice([place(700), width * .55, 5.])), text())
        elif kind == 'D': c = head + (f(place(width)), f(place(500)), r.random() < .5, text(60))
        else:
            many = r.choice([1, 1, 1, 2, 3, 5])
            nodes = [(r.randrange(len(fonts)) if many > 1 else font, f(gap()), f(gap()), r.randint(0, 2), r.randint(0, 2), r.randint(0, 2), text(400 // many)) for _ in range(many)]
            c = (kind, width, font, r.choice([3, 3, 0, 1, 2]), r.randint(0, 2), r.randint(0, 3), r.choice([0, 0, 1, 2, 3]),
                 f(r.choice([0., .4, .6, 1.])), f(place(width // 2)), f(place(400)), f(place(900)), f(place(500)), head[3], head[4], nodes)
        out.append(c)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('packages')
    ap.add_argument('--rows', type=int, default=6000)
    ap.add_argument('--seed', type=int, default=20261224)
    ap.add_argument('--only', default='MWCTDBASOKPL')
    ap.add_argument('--language', help='CHS CHT CZE HUN JPN KOR POL RUS: these have fonts of their own')
    a = ap.parse_args()
    bench = Bench(pathlib.Path(a.packages), a.language)
    rows = cases(a.rows, a.seed, a.only, bench.fonts, a.language)
    data = '\n'.join([reader.dump(v) for v in bench.fonts] + [bench.line(c) for c in rows]) + '\n'
    got = subprocess.run(os.environ['UI_TEXT_HOST'].split(), input=data.encode(), capture_output=True)
    if got.returncode:
        sys.exit('our side: ' + got.stderr.decode(errors='replace')[-400:])
    ours = got.stdout.decode().splitlines()
    if len(ours) != len(rows):
        sys.exit(f'{len(ours)} answers for {len(rows)} cases')
    bad = 0
    for kind in a.only:
        n = wrong = failed = stopped = 0
        first = None
        for c, o in zip(rows, ours):
            if c[0] != kind:
                continue
            n += 1
            try:
                p = bench.run(c)
            except RuntimeError as e:
                if 'the text does not fit' in str(e):
                    stopped += 1  # the game itself ends here, in its C library
                    continue
                failed += 1
                first = first or (c, f'the PC function stopped: {e}', o)
                continue
            if kind == 'P' and all(abs(real(int(a, 16)) - real(int(b, 16))) < .01 for a, b in zip(p.split(), o.split())):
                continue
            if p != o:
                wrong += 1
                if first is None or len(str(c)) < len(str(first[0])):
                    first = c, p, o
        bad += wrong + failed
        print(f'{NAMES[kind]}: {n} texts, {n - wrong - failed - stopped} the same bit for bit, {wrong} differ, {failed} could not run, {stopped} stop the PC game itself', flush=True)
        if first:
            print(f'  {first[0]}\n  PC   {first[1][:700]}\n  ours {first[2][:700]}')
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
