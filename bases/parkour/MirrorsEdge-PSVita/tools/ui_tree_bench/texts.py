"""The stores of texts and of pictures, and the markups for styles, fonts and colours: the PC program against ours.

`amr_me_ui <dir> texts <seed> <count>` writes random fields with the answers of our functions. The program's own functions
get the same. The table of texts, the packages and the values of a style are answered here.

    python texts.py <file written by texts> [...]
"""
import pathlib, re, struct, sys

from bench import Tree
from pc import THUNKS, f32

STRINGS, IMAGES, COLOR = 0xCC0D00, 0xCBB230, 0xCB33C0
OPEN_STYLE, CLOSE_STYLE, OPEN_FONT, CLOSE_FONT, START = 0xCA9AE0, 0xCABC30, 0xCAA8D0, 0xCAA940, 0xCABB90
OPTIONS, LISTED, CHOSEN, CHOOSE, FIND = 'UUIDataStore_TdStringList', 0x1288010, 0x128B430, 0x128B530, 0x12880E0
ALIASES, GAME_ALIASES = 'UUIDataStore_StringAliasMap', 'UUIDataStore_TdStringAliasMap'
REGISTERED, MEANT, MEANING = 0xCD66F0, 0xCCB0B0, 0xCB37B0
START_STORES = 0xCCD750
STYLE_MARKUP, FONT_MARKUP = 0xC50EA0, 0xCB5B40
STYLE, FONT = 0x100, 0x200  # the numbers of styles and fonts, as addresses nobody reads


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    texts = {tuple(w.lower() for w in r[1:4]): r[4] for r in rows if r[0] == 'text'}
    pictures = {r[1].lower() for r in rows if r[0] == 'picture'}

    def less(a):
        x, y = pc.text(a[0])[:a[2]].lower(), pc.text(a[1])[:a[2]].lower()
        return (x > y) - (x < y)
    pc.write(0x1A8B830, '<I', pc.thunk(3, less, 0))

    def number(a):
        m = re.match(r'\s*[-+]?(\d+\.?\d*|\.\d+)([eE][-+]?\d+)?', pc.text(a[0]))
        pc.write(THUNKS + 0xF008, '<d', float(m[0]) if m else 0.0)
    at = pc.thunk(1, number, 0)
    pc.uc.mem_write(at, b'\xdd\x05' + struct.pack('<I', THUNKS + 0xF008) + b'\xc3')
    pc.write(0x1A8B7A0, '<I', at)

    def localize(a):  # out, section, key, package
        text = texts.get((pc.text(a[3]).lower(), pc.text(a[1]).lower(), pc.text(a[2]).lower()), '')
        pc.write(a[0], '<III', *(pc.string(text) if text else (0, 0, 0)))
        return a[0]
    pc.answer(0x10E41D0, 6, localize, 0)
    surface = pc.alloc(0x100)
    pc.write(0x1FFC9E8, '<I', surface), pc.write(0x1FFC66C, '<I', surface)
    pc.answer(0x1112240, 3, lambda a: surface if pc.text(a[2]).lower() in pictures else 0, 0)
    pc.answer(0x1105510, 3, lambda a: 0, 0)
    pc.answer(0xCB3360, 1, lambda a: pc.alloc(0x100), 0)

    def find_name(a):
        text = pc.text(a[0])
        pc.write(pc.this(), '<II', 0 if text in ('', 'None') else pc.name(text.lower()), 0)
        return pc.this()
    pc.answer(0x1117920, 3, find_name, 12)
    for word in ('menu', 'other', 'titles', 'go', 'back', 'defaulttexture', 'black', 'surface'):
        pc.name(word)
    for name in (OPTIONS, ALIASES, GAME_ALIASES):
        pc.type(name)
        pc.write(pc.table(name) + 0xF4, '<I', pc.thunk(3, lambda a: 0, 12))
    pc.answer(0x11090D0, 3, lambda a: 0, 12)  # the event Registered has no body to run here

    def style(a):  # the values of a style, or of nothing
        n = a[0] - STYLE
        pc.write(pc.this(), '<4f', n, n, n, n)
        pc.write(pc.this() + 0x30, '<I', FONT + n)
        return 1
    pc.answer(0xC50840, 2, style, 8)
    # A style and a font are found by a name that is their number; the style 6 has no data for the state.
    pc.answer(0xC47D90, 2, lambda a: (lambda t: 0x1000 + int(t) if t in tuple('123456') else 0)(pc.names.get(a[0], '')), 8)
    pc.answer(0xC4FE80, 1, lambda a: STYLE + pc.this() - 0x1000 if pc.this() < 0x1006 else 0, 4)
    pc.answer(0xAF88E0, 5, lambda a: FONT + 10 + int(pc.text(a[1])) if pc.text(a[1]) in tuple('12345') else 0, 0)
    for number in '1234567':
        pc.name(number)
    # A class is its place in the list, from 1; a store of it has the tag of the class.
    kinds, told = {}, []
    pc.write(0x1FFCA0C, '<I', 1)
    pc.answer(0x1112BB0, 6, lambda a: kinds.get(pc.text(a[2]), (0, 0))[0], 0)
    nothing = pc.thunk(0, lambda a: 0, 0)
    pc.answer(0x10FC960, 1, lambda a: default, 4)

    store_table = pc.new('<100I', *[nothing] * 100)
    default = pc.new('<I', store_table)
    pc.write(store_table + 0x158, '<I', 0xC46BB0)
    pc.write(store_table + 0xF4, '<I', pc.thunk(3, lambda a: 0, 12))
    pc.write(store_table + 0x14C, '<I', pc.thunk(1, lambda a: 0, 4))

    def make_store(a):
        name, tag = next((k, v[1]) for k, v in kinds.items() if v[0] == a[0])
        at = pc.alloc(0x100)
        pc.write(at, '<I', store_table), pc.write(at + 0x58, '<I', tag)
        told.append((at, name))
        return at
    pc.answer(0xCCA460, 1, make_store, 4)
    for r in rows:
        if r[0] == 'client':
            for one in r[1:]:
                name, tag = one.split('|')
                if tag != '-':
                    kinds.setdefault(name, (0x100 + len(kinds), 0 if tag == 'None' else pc.name(tag)))
    # A store of rows: its list of classes and the names it makes. The file is one table of sections, as the program keeps it.
    rows_of, made_rows, tables = {}, {}, {'file': 0}
    pc.answer(0xCBAB00, 1, lambda a: pc.write(a[0], '<III', *pc.string('file')) or a[0], 4)
    pc.answer(0x42E730, 1, lambda a: pc.write(a[0], '<III', *pc.string(rows_of[pc.this()])) or a[0], 4)
    pc.answer(0x113C770, 2, lambda a: tables['file'], 8)
    pc.answer(0x1113310, 1, lambda a: pc.write(a[0], '<III', *pc.string('x')) or a[0], 4)

    def make_row(a):
        at = pc.new('<I', store_table)
        made_rows[at] = rows_of[a[0]] + ' ' + pc.names[a[2]].lower()
        return at
    pc.answer(0x1110DD0, 10, make_row, 0)
    pc.write(0x20186FC, '<I', pc.new('<I', pc.new('<16I', *[nothing] * 11, 0x113E450, *[nothing] * 4)))
    for r in rows:
        if r[0] == 'kinds':
            for one in r[1:]:
                name, there = one.split('|')
                if there == '1' and name not in kinds:
                    kinds[name] = (pc.new('<I', store_table), 0)
                    rows_of[kinds[name][0]] = name.split('.')[1]
    pc.mark()
    checked, wrong, look = 0, 0, 0
    for line, row in enumerate(rows):
        if row[0] in ('string', 'image'):
            pc.reset()
            value = pc.alloc(0x40)
            pc.uc.mem_write(value, bytes(0x40))
            answer = pc.call(STRINGS if row[0] == 'string' else IMAGES, pc.alloc(0x100), pc.new('<III', *pc.string(row[1][1:])), value, -1)
            if row[0] == 'string':
                data, size = pc.read(value + 0xC, '<II')
                mine = [int(answer != 0), "'" + (pc.text(data) if size else '')]
            else:
                node = pc.read(value + 0x3C, '<I')
                mine = [int(answer != 0), *(pc.read(node + 0x2C, '<II') if node else (0, 0))]
            theirs = row[2:]
        elif row[0] == 'client':
            pc.reset()
            told.clear()
            asked = [w for one in row[1:] for w in pc.string(one.split('|')[0])]
            client = pc.alloc(0x100)
            pc.uc.mem_write(client, bytes(0x100))
            pc.write(client + 0x3C, '<III', pc.new('<%dI' % len(asked), *asked) if asked else 0, len(row) - 1, len(row) - 1)
            pc.call(START_STORES, client)
            continue
        elif row[0] == 'stores':
            data, count = pc.read(client + 0x48, '<II')
            mine = [dict(told)[pc.read(data + 4 * i, '<I')] for i in range(count)]
            theirs = row[1:]
        elif row[0] == 'kinds':
            pc.reset()
            made_rows.clear()
            o, asked = pc.alloc(0x200), row[1:]
            pc.uc.mem_write(o, bytes(0x200))
            pc.write(o, '<I', store_table)
            pc.write(o + 0x7C, '<III', pc.new('<%dI' % (6 * len(asked)), *[w for i, one in enumerate(asked) for w in (pc.name('Tag%d' % i), 0, *pc.string(one.split('|')[0]), 0)])
                     if asked else 0, len(asked), len(asked))
            continue
        elif row[0] == 'sections':
            held = b''.join(struct.pack('<III', *pc.string(one)) + bytes(0x48) for one in row[1:])
            count = len(row) - 1
            tables['file'] = pc.alloc(0x100)
            pc.uc.mem_write(tables['file'], bytes(0x100))
            pc.write(tables['file'], '<III', pc.new('%ds' % len(held), held) if held else 0, count, count)
            pc.write(tables['file'] + 0x18, '<III', pc.new('<2I', (1 << count) - 1, 0), count, 64)
            pc.call(0xCCF8B0, o), pc.call(0xCD13D0, o)
            continue
        elif row[0] == 'made':
            at = pc.new('<III', 0, 0, 0)
            pc.call(0xCD1B80, o, at)
            data, count = pc.read(at, '<II')
            mine = []
            for i in range(count):
                tag, _, _, held, many = pc.read(data + 24 * i, '<5I')
                mine.append('|'.join([pc.names[tag]] + [made_rows[pc.read(held + 4 * k, '<I')] for k in range(many)]))
            theirs = [re.sub(r' (\w+)', lambda m: m[0].lower(), one) for one in row[1:]]
        elif row[0] == 'options':
            pc.reset()
            o, stored, at = pc.object(OPTIONS), [], pc.new('<II', 0, 0)
            pc.call(0x128B400, o, at, 0)
            assert pc.read(at, '<II') == (o, o + 0x78)  # the store is the list of each of its fields
            continue
        elif row[0] == 'option':
            held = [w for text in row[3:] for w in (pc.string(text[1:]) if text[1:] else (0, 0, 0))]
            count = len(held) // 3
            now = pc.string(row[2][1:]) if row[2][1:] else (0, 0, 0)
            stored.append(struct.pack('<13I', pc.name(row[1].lower()), 0, 0, 0, 0, *now, 0, pc.new('<%dI' % len(held), *held) if held else 0, count, count, 0))
            at = pc.alloc(0x34 * len(stored))
            pc.uc.mem_write(at, b''.join(stored))
            pc.write(o + 0x80, '<III', at, len(stored), len(stored))
            continue
        elif row[0] == 'listed':
            at = pc.new('<III', 0, 0, 0)
            pc.call(LISTED, o, at)
            data, count = pc.read(at, '<II')
            mine = ['%s:%d' % (pc.names[pc.read(data + 24 * i, '<I')], pc.read(data + 24 * i + 8, '<B')) for i in range(count)]
            theirs = [w.lower() for w in row[1:]]
        elif row[0] in ('chosen', 'choose'):
            value = pc.alloc(0x40)
            pc.uc.mem_write(value, bytes(0x40))
            if row[0] == 'choose':
                picked = list(map(int, row[3].split()))
                pc.write(value + 0xC, '<III', *(pc.string(row[2][1:]) if row[2][1:] else (0, 0, 0)))
                pc.write(value + 0x1C, '<III', pc.new('<%di' % len(picked), *picked) if picked else 0, len(picked), len(picked))
            answer = int(pc.call(CHOSEN if row[0] == 'chosen' else CHOOSE, o, pc.new('<III', *pc.string(row[1])), value, -1) != 0)

            def held_text(at):
                data, size = pc.read(at, '<II')
                return "'" + (pc.text(data) if size else '')
            if row[0] == 'chosen':
                data, count = pc.read(value + 0x1C, '<II')
                mine = [answer, pc.read(value + 8, '<B'), held_text(value + 0xC), ''.join(' %d' % pc.read(data + 4 * i, '<i') for i in range(count))]
                theirs = row[2:]
            else:
                mine = [answer] + [held_text(pc.read(o + 0x80, '<I') + 0x34 * i + 0x14) for i in range(len(stored))]
                theirs = row[4:]
        elif row[0] == 'find':
            answer = pc.call(FIND, o, 0 if row[1] in ('', 'None') else pc.name(row[1].lower()), 0, pc.new('<III', *pc.string(row[2][1:])))
            mine, theirs = [answer - (answer >> 31 << 32)], row[3:]
        elif row[0] == 'aliases':
            pc.reset()
            o, stored = pc.object(GAME_ALIASES if int(row[1]) else ALIASES), None
            if int(row[1]):
                pc.write(o + 0xC4, '<I', int(row[1]))
            held = []
            continue
        elif row[0] == 'alias':
            word = [0 if w == 'None' else pc.name(w.lower()) for w in row[1:3]]
            held.append(struct.pack('<7I', word[0], 0, word[1], 0, *(pc.string(row[3][1:]) if row[3][1:] else (0, 0, 0))))
            continue
        elif row[0] == 'meant':
            at = pc.alloc(0x1C * len(held) + 4)
            pc.uc.mem_write(at, b''.join(held))
            pc.write(o + 0x78, '<III', at, len(held), len(held))
            pc.call(REGISTERED, o, 0)
            at = pc.new('<III', 0, 0, 0)
            pc.call(MEANT, o, at)
            data, count = pc.read(at, '<II')
            mine = ['%s:%d' % (pc.names.get(pc.read(data + 24 * i, '<I'), 'none'), pc.read(data + 24 * i + 8, '<B')) for i in range(count)]
            theirs = [w.lower() for w in row[1:]]
        elif row[0] == 'meaning':
            value = pc.alloc(0x40)
            pc.uc.mem_write(value, bytes(0x40))
            answer = int(pc.call(MEANING, o, pc.new('<III', *pc.string(row[1])), value, -1) != 0)
            data, size = pc.read(value + 0xC, '<II')
            mine, theirs = [answer, pc.read(value + 8, '<B'), "'" + (pc.text(data) if size else '')], row[2:]
        elif row[0] == 'look':
            pc.reset()
            base = pc.alloc(0x100)
            pc.uc.mem_write(base, bytes(0x100))
            pc.write(base + 0x30, '<I', FONT)
            look = pc.alloc(0x140)
            pc.call(START, look, base, 0)
            continue
        elif row[0] == 'change':
            what, n, answer = int(row[1]), int(row[2]), 1
            if what < 2:
                pc.call(OPEN_STYLE, look, STYLE + n)
            elif what == 2:
                pc.call(CLOSE_STYLE, look, 0)
            elif what < 5:
                pc.call(OPEN_FONT, look, FONT + 10 + n)
            elif what == 5:
                pc.call(CLOSE_FONT, look, 0)
            elif what > 6:
                answer = int(pc.call(STYLE_MARKUP if what == 7 else FONT_MARKUP, 0x100, pc.new('<III', *(pc.string(row[3][1:]) if row[3][1:] else (0, 0, 0))), look) != 0)
            else:
                pc.call(COLOR, 0, pc.new('<III', *pc.string(row[3][1:])), look)
            mine = [*pc.read(look, '<4I'), pc.read(look + 0x30, '<I') - FONT + 100, answer]
            theirs = row[4:]
        else:
            continue
        checked += 1
        if [str(m) for m in mine] != theirs:
            wrong += 1
            if wrong < 9:
                print('  line', line + 1, row, '\n    PC  ', mine)
    print(pathlib.Path(path).name, checked, 'answers,', wrong, 'different,', len(pictures), 'pictures')
    return wrong or not checked


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
