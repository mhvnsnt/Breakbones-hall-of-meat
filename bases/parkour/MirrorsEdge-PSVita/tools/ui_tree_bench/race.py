"""The bar of a time trial: the PC program against ours.

    amr_me_ui <dir> race <seed> <count> > file ; python race.py file [...]

Each round is one bar of random size, lying or upright, with up to six parts: the texts and the pictures that
0x127A450 gives to the parts, then every tile, every text and every shadow that 0x1279360 draws, with their places.
Before them, the panel that keeps to the safe part of the screen, 0xE996B0.
The size of a text is given to both sides: tools/ui_text_bench has compared that function.
"""
import pathlib, struct, sys

from bench import Tree
from pc import real, f32

BAR = 'UTdUIRaceProgressBar'
RENDER, UPDATE = 0x1279360, 0x127A450
REGION, PANEL = 0xE996B0, 'UUISafeRegionPanel'
SINES, SINE_TABLE = 0x116E630, 0x2028088
TILE, DRAW, SIZE, PUSH, POP = 0xC3D0F0, 0xC3D510, 0xC37F80, 0xC39220, 0xC3A080
STORES, FIND_STORE, PLAYER_STORE, FIND_NAME, LOCALIZE = 0xC365B0, 0xCB56C0, 0xE5EA30, 0x1117920, 0x10E41D0
FROM_BYTES, PRINTS = 0x412520, (0x43FC60, 0x45E530)
STYLE = 0xC4B0B0, 0xC5F0B0, 0xC59810, 0xC4FE80, 0x798830, 0xC512C0
FIELDS = 'TopBar', 'MiddleBar', 'BottomBar'
FONT = 0x7777
SHADE = [0, 0, 0, f32(.34)]
COLOR = [f32(v) for v in (.25, .5, .75, 1.)]


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    log, sizes, now = [], [], {'yards': 0, 'matrix': None, 'unit': 'm'}
    pc.call(SINES, SINE_TABLE)

    def string_to(at, text):
        pc.write(at, '<3I', *pc.string(text))
        return at

    # A string made from a text of bytes: the C library converts it.
    pc.answer(FROM_BYTES, 1, lambda a: string_to(pc.this(), pc.ascii(a[0])), 4)

    def printed(a):
        form = pc.text(a[1])
        for v in a[2:2 + form.count('%')]:
            i = form.index('%')
            j = form.index('d', i) + 1
            form = form[:i] + form[i:j] % (v - (v >> 31 << 32)) + form[j:]
        return string_to(a[0], form)
    for address in PRINTS:
        pc.answer(address, 5, printed, 0)

    def tile(a):
        x, y, w, h = map(real, a[1:5])
        corners = [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]
        if now['matrix']:
            m = now['matrix']
            corners = [(m[0] * x + m[4] * y + m[12], m[1] * x + m[5] * y + m[13]) for x, y in corners]
        log.append(['tile', a[10], *[f32(v) for c in corners for v in c], *a[5:9], *pc.read(a[9], '<4I')])
        return 0
    pc.answer(TILE, 12, tile, 0)

    def push(a):
        now['matrix'] = pc.read(a[0], '<16f')
        return 0
    pc.answer(PUSH, 1, push, 4)
    pc.answer(POP, 0, lambda a: now.update(matrix=None) or 0, 0)

    def size(a):
        w, h = sizes.pop(0)
        pc.write(a[1], '<i', w)
        pc.write(a[2], '<i', h)
        return 0
    pc.answer(SIZE, 4, size, 0)

    def draw(a):
        log.append(['text', a[1], a[2], a[10], pc.text(a[3]), a[4], *pc.read(a[5], '<4I'), a[6], a[7], a[8], a[9]])
        return 0
    pc.answer(DRAW, 11, draw, 0)

    profile = pc.alloc(0x100)
    methods = pc.alloc(0x200)
    pc.write(profile, '<I', methods)
    pc.write(methods + 0x13C, '<I', pc.thunk(2, lambda a: pc.write(a[1], '<I', now['yards']) or 1, 8))
    provider, store = pc.alloc(0x100), pc.alloc(0x100)
    pc.write(provider + 0x5C, '<I', profile)
    pc.write(store + 0xB0, '<I', provider)
    pc.answer(STORES, 0, lambda a: store, 0)
    pc.answer(FIND_STORE, 3, lambda a: store, 12)
    pc.answer(PLAYER_STORE, 1, lambda a: store, 0)
    pc.answer(FIND_NAME, 3, lambda a: pc.this(), 12)
    pc.answer(LOCALIZE, 6, lambda a: string_to(a[0], now['unit']), 0)
    for address, clean in zip(STYLE[:5], (8, 0, 4, 4, 0)):
        pc.answer(address, 1, lambda a: store, clean)

    def look(a):
        pc.write(pc.this(), '<4I', *COLOR)
        pc.write(pc.this() + 0x30, '<I', FONT)
        return pc.this()
    pc.answer(STYLE[5], 1, look, 4)
    pc.models['UTdUtils'] = pc.object('UTdUtils')
    pc.object(BAR)
    pc.type('UUIScene')
    table = pc.table(PANEL)
    pc.write(table + 0x16C, '<I', pc.thunk(7, lambda a: log.append(list(a)) or 0, 28))
    pc.mark()

    checked, wrong, done = 0, 0, {}
    said, mine = [], []

    def check(line, what, ours, theirs):
        nonlocal checked, wrong
        checked += 1
        if ours != theirs:
            wrong += 1
            if wrong < 12:
                print('  line', line + 1, what, '\n    ours', ours, '\n    PC  ', theirs)

    for line, row in enumerate(rows):
        what, v = row[0], row[1:]
        if what == 'region':
            pc.reset()
            log.clear()
            v = list(map(int, v))
            panel, scene = pc.object(PANEL), pc.object('UUIScene')
            pc.write(scene + 0x168, '<I', 1)
            pc.write(scene + 0x1F0, '<2I', *v[2:4])
            pc.write(panel + 0x17C, '<I', scene)
            pc.array(panel, PANEL, 'RegionPercentages', v[4:])
            pc.put(panel, PANEL, 'RegionType', '<B', v[0])
            pc.put(panel, PANEL, 'bForce4x3AspectRatio', '<I', v[1])
            pc.call(REGION, panel)
        elif what == 'edges':
            check(line, what, list(map(int, v)), log[0][:4] if log else 'nothing')
        elif what == 'round':
            pc.reset()
            kind, now['yards'], lying, shaded, count = map(int, v)
            bar, parts = pc.object(BAR), []
            sizes.clear(), log.clear()
            pc.put(bar, BAR, 'BarType', '<B', kind)
            pc.put(bar, BAR, 'bHorisontalBar', '<I', lying | shaded << 1)
        elif what == 'bar':
            v = list(map(int, v))
            pc.put(bar, 'UUIObject', 'RenderBounds', '<4I', *v[:4])
            pc.put(bar, BAR, 'BarPctPosition', '<I', v[4])
            pc.put(bar, BAR, 'DropShadowHorisontalOffset', '<2I', *v[5:])
        elif what == 'part':
            parts.append(list(map(int, v)))
        elif what == 'pictures':
            for i, there in enumerate(v):
                picture = 0
                if int(there):
                    picture = pc.alloc(0x100)
                    pc.write(picture + 0xB4, '<I', i)
                pc.write(bar + pc.offset(BAR, FIELDS[i // 3]) + 4 * (i % 3), '<I', picture)
            pc.array(bar, BAR, 'SectionData', [p[0] for p in parts])
            pc.array(bar, BAR, 'SectionPctLength', [p[1] for p in parts])
        elif what == 'run':
            late = int(v[0])
            end = next(i for i in range(line, len(rows)) if rows[i][0] == 'done')
            # Asked once by the bar, and again by each text that is written around its middle.
            for r in rows[line:end]:
                if r[0] == 'size':
                    sizes += [tuple(map(int, r[1:]))] * (2 + shaded if lying else 1)
            key = ('late ' if late else '') + {0: 'times', 1: 'lengths', 2: 'other'}[kind] + (' lying' if lying else ' upright')
            done[key] = done.get(key, 0) + 1
            shown = [r[2] for r in rows[line:line + 1 + count] if r[0] == 'says']
            now['unit'] = shown[0].lstrip('-0123456789') if kind == 1 and shown else 'm'
            canvas = pc.alloc(0x40)
            if late:
                pc.call(RENDER, bar, canvas)
                check(line, 'nothing yet', int(v[1]), len(log))
            else:
                pc.call(UPDATE, bar)
            pc.call(RENDER, bar, canvas)
            data, n = pc.read(bar + pc.offset(BAR, 'SectionTexts'), '<II')
            said = [pc.text(pc.read(data + 12 * i, '<I')) for i in range(n)]
            data, m = pc.read(bar + pc.offset(BAR, 'SectionTextureId'), '<II')
            ids = [pc.read(data + 4 * i, '<i') for i in range(m)]
            check(line, 'parts', [m, n], [n, sum(r[0] == 'says' for r in rows[line:line + 1 + count])])
            tiles, texts = [r[1:] for r in log if r[0] == 'tile'], [r[1:] for r in log if r[0] == 'text' and r[10]]  # one without width shows nothing
            drawn = 0
        elif what == 'says':
            text = said.pop(0)
            check(line, 'picture', int(v[0]), ids.pop(0))
            if kind == 1 and now['yards']:
                mine.append(text)
            else:
                check(line, 'text', v[1], text)
        elif what == 'yards':
            check(line, 'yards', v[0] + now['unit'], mine.pop(0))
        elif what == 'tile':
            theirs = tiles.pop(0) if tiles else [0] * 17
            check(line, what, list(map(int, v)), theirs[:9])
            check(line, 'all of the picture, white', [0, 0, f32(1.), f32(1.)] + [f32(1.)] * 4, theirs[9:])
        elif what == 'text':
            theirs = texts.pop(0) if texts else [0] * 13
            check(line, what, list(map(int, v)), theirs[:3])
            shadow = lying and shaded and drawn % 2
            check(line, 'its look', [FONT, *(SHADE if shadow else COLOR), f32(1.), f32(1.), 0, 0], theirs[4:])
            drawn += 1
        elif what == 'done':
            check(line, 'nothing more', [len(tiles), len(texts), len(said)], [0, 0, 0])
        if wrong > 40:
            break
    print(pathlib.Path(path).name, checked, 'values,', done, 'rounds,', wrong, 'different')
    return wrong or not checked


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
