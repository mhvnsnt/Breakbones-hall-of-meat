"""Labels, buttons, images, sliders and option buttons between the engine, their components and the store: the PC
program against ours.

    amr_me_ui <dir> widgets <seed> <count> > file ; python widgets.py file [...]

Each round is one widget with random components, a store with a random value, and one call to a function of its
vtable or to a function of its scripts. What the components are told, in which order, what is asked from the store
and what is left in the widget must be the same. The super classes and the components themselves answer nothing here:
bench.py, image.py and tools/ui_text_bench prove them.
"""
import pathlib, struct, sys

from bench import CONSTRUCT, Tree

RESOLVE, READ, WRITE, WRITE_FIELD, BYTES_TEXT = 0xCAB3F0, 0xCA99C0, 0xCA9A50, 0xCC0030, 0x412520
FACES, DOCKING, INITIALIZE, GAME_INITIALIZE = 0xC241A0, 0xC5FAE0, 0xC83890, 0x129D7F0
INVALIDATE, GAIN, LOSE = 0xC5ACB0, 0xC5F100, 0xC5F3A0
TEXT_RESOLVE, TEXT_DOCKING, IMAGE_SET, SOURCE_COPY = 0xC8FA20, 0xC92790, 0xC8F5D0, 0xC61D10
STATE_ON, STATE_OFF, HAS_FOCUS, CREATE = 0xC59A40, 0xC59D10, 0xC5A110, 0xC826D0
FIND_NAME, NAME_TEXT, STORE_OF, PARSE_TEXT, CAPTION, CLEAR_NODES = 0x1117920, 0x1113310, 0xCA96B0, 0xCAF9F0, 0xC5FF80, 0xCA98E0
STYLE_COPY, STYLE_END = 0xCABB90, 0xCAB5E0
KIND = 'UUITdOptionButton'
SIDE = {'UUISlider': 0x3DC, KIND: 0x3EC}  # where the functions for the stores have their own table
signed = lambda v: v - (v >> 31 << 32)


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    now, parts, by_at = {}, {}, {}
    say = lambda *w: pc.calls.append(' '.join(map(str, w))) or 1

    def cut(at):
        data, count = pc.read(at, '<II')
        return pc.text(data) if count else ''

    def string(at, text):
        pc.write(at, '<III', *pc.string(text))

    def fill(at, kind, text, image, *numbers):
        """UIProviderFieldValue."""
        *numbers, whole = map(int, numbers)
        pc.write(at + 8, '<B', int(kind))
        string(at + 0xC, text[1:])
        pc.write(at + 0x18, '<I', picture if int(image) else 0)
        pc.write(at + 0x28, '<5I', *numbers, whole)

    def value(at):
        *numbers, whole = pc.read(at + 0x28, '<5I')
        return '\t'.join(map(str, [pc.read(at + 8, '<B'), "'" + cut(at + 0xC), int(pc.read(at + 0x18, '<I') != 0), *numbers, whole & 1]))

    def real(name, words, answer):
        """A function of the C library that answers a double."""
        slot, at = pc.alloc(8), pc.thunk(words, lambda a: pc.write(slot, '<d', answer(a)) or None, 0)
        pc.uc.mem_write(at, b'\xdd\x05' + slot.to_bytes(4, 'little') + b'\xc3')
        pc.write(pc.imports[name], '<I', at)

    def number(text):
        import re
        m = re.match(r'\s*[-+]?(\d+\.?\d*|\.\d+)([eE][-+]?\d+)?', text)
        return float(m[0]) if m else 0.

    real('_wtof', 1, lambda a: number(pc.text(a[0])))
    pc.answer(0x462400, 4, lambda a: string(a[0], '%f' % struct.unpack('<f', struct.pack('<I', a[2]))[0]) or a[0], 0)
    pc.answer(0x10E2E80, 2, lambda a: string(a[0], str(signed(a[1]))) or a[0], 0)

    pc.answer(BYTES_TEXT, 1, lambda a: string(pc.this(), pc.ascii(a[0])) or pc.this(), 4)

    # The super classes.
    here = lambda: by_at.get(pc.this(), '?')
    pc.answer(INVALIDATE, 1, lambda a: say('above invalidate', a[0]), 4)
    pc.answer(FACES, 1, lambda a: say('above resolve', a[0] & 0xFF), 4)
    pc.answer(DOCKING, 2, lambda a: say('above docking', a[1] & 0xFF), 8)
    pc.answer(INITIALIZE, 2, lambda a: say('above initialize'), 8)
    pc.answer(GAME_INITIALIZE, 2, lambda a: say('above initialize'), 8)
    pc.answer(GAIN, 2, lambda a: say('above gain'), 8)
    pc.answer(LOSE, 2, lambda a: say('above lose'), 8)

    # The components.
    pc.answer(TEXT_RESOLVE, 1, lambda a: say(here(), 'resolve'), 4)
    pc.answer(TEXT_DOCKING, 2, lambda a: say(here(), 'docking', a[1] & 0xFF), 8)
    pc.answer(IMAGE_SET, 1, lambda a: say(here(), 'image', int(a[0] != 0)), 4)
    texts = pc.new('<100I', *pc.read(pc.native['UUIComp_DrawString']['vtable'], '<100I'))
    pc.write(texts + 0x118, '<I', pc.thunk(1, lambda a: say(here(), 'value', cut(a[0])), 4))
    pc.write(texts + 0x11C, '<I', pc.thunk(2, lambda a: string(a[0], now['shown']) or a[0], 8))
    pc.write(texts + 0x120, '<I', pc.thunk(1, lambda a: 0, 4))
    pc.write(texts + 0x134, '<I', pc.thunk(4, lambda a: say(here(), 'layout'), 16))

    # The states of the arrows: the last call to an arrow says which one it takes. The ones before must clear the others.
    names = {}

    def state_on(a):
        if pc.this() not in arrows:
            return 1
        kind = pc.kinds[a[0]][9:]
        gone = now.pop('gone', set())
        assert gone == {'Focused', 'Pressed', 'Enable'} - {kind, 'Enable' if kind == 'Disabled' else ''}, (kind, gone)
        return say(here(), 'state', 'UIState_' + kind)

    def state_off(a):
        return now.setdefault('gone', set()).add(pc.kinds[a[0]][9:]) or 1
    pc.answer(STATE_ON, 3, state_on, 12)
    pc.answer(STATE_OFF, 3, state_off, 12)
    pc.answer(HAS_FOCUS, 2, lambda a: now['focused'], 8)
    buttons = pc.new('<220I', *pc.read(pc.native['UUIButton']['vtable'], '<220I'))
    pc.write(buttons + 0x12C, '<I', pc.thunk(2, lambda a: now.setdefault('gone', set()).add('Enable') or 1, 8))

    # The store: one provider behind the binding.
    lists, cells, store_table = pc.alloc(0x40), pc.alloc(0x40), pc.alloc(0x200)
    list_at, cell_at, picture = pc.new('<I', lists), pc.new('<I', cells), pc.object('USurface')
    provider, nobody = pc.new('<I', store_table), 0
    pc.answer(RESOLVE, 2, lambda a: now['source'], 8)
    pc.answer(SOURCE_COPY, 0, lambda a: 0, 0)

    def read(at, field):
        say('read', field)
        nested = {'Field.Nested': "'<Fake:Field.Leaf>x", 'Field.Leaf': "'leaf"}.get(field)
        if nested:
            fill(at, 0, nested, 0, 0, 0, 0, 0, 0)
        elif now['known']:
            fill(at, *now['held'])
        return int(bool(nested) or now['known'])
    pc.answer(READ, 1, lambda a: read(a[0], 'Field'), 4)
    pc.answer(WRITE, 1, lambda a: now['source'] and say('write', 'Field', value(a[0])) and now['known'], 4)
    pc.answer(WRITE_FIELD, 4, lambda a: now['source'] and say('write', 'Field', value(a[1])) and now['known'], 16)

    def split(a):
        pc.write(a[1], '<I', provider)
        string(a[2], cut(a[0]))
        return 1
    for slot, words, answer in ((0x154, 2, lambda a: pc.write(a[0], '<II', thing, list_at) or a[0]), (0x13C, 4, split),
                                (0x128, 2, lambda a: read(a[1], cut(a[0]))), (0x130, 2, lambda a: 0)):
        pc.write(store_table + slot, '<I', pc.thunk(words, answer, 4 * words))
    thing = pc.object('UUIObject')

    def listed(a):
        count = now['size']
        pc.write(a[2], '<III', pc.new('<%di' % count, *[3 + 2 * i for i in range(count)]) if count else 0, count, count)
        return 1

    def cell(a):
        row = signed(a[3])
        text = now['cells'][row % len(now['cells'])]
        say('cell', pc.names[a[0]], row, pc.names.get(pc.read(a[2], '<I'), 'None'))
        fill(a[4], 0, text, 0, 0, 0, 0, 0, 0)
        return int(len(text) > 1)
    pc.write(lists + 0x10, '<I', pc.thunk(3, listed, 12))
    pc.write(lists + 0x18, '<I', pc.thunk(3, lambda a: now['enabled'] >> (a[2] & 31) & 1, 12))
    pc.write(lists + 0x20, '<I', pc.thunk(4, lambda a: pc.write(a[0], '<II', thing, cell_at) or a[0], 16))
    pc.write(cells + 0x10, '<I', pc.thunk(6, cell, 24))

    def find_name(a):
        text = pc.text(a[0])
        pc.write(pc.this(), '<II', 0 if text in ('', 'None') else pc.name(text), 0)
        return pc.this()
    pc.answer(FIND_NAME, 3, find_name, 12)
    pc.answer(NAME_TEXT, 1, lambda a: string(a[0], pc.names.get(pc.read(pc.this(), '<I'), 'None')) or a[0], 4)

    # What the scripts hear, and the new arrows.
    pc.answer(pc.read(pc.native['UUIScreenObject']['vtable'] + 0xF8, '<I'), 5, lambda a: 0, 20)

    def create(a):
        made = pc.object('UUIButton')
        pc.write(made, '<I', buttons)
        pc.put(made, 'UUIButton', 'BackgroundImageComponent', '<I', pc.object('UUIComp_DrawImage'))
        names[made] = pc.names[a[3]]
        by_at[made] = 'ArrowLeftButton' if names[made] == 'DecrementButton' else 'ArrowRightButton'
        arrows.add(made)
        return made
    pc.answer(CREATE, 5, create, 20)

    pc.answer(CONSTRUCT, 10, lambda a: pc.object(pc.kinds[a[0]]), 0)

    # A text: the store behind a tag, and the pieces that are made of it.
    pc.answer(STORE_OF, 2, lambda a: provider if pc.names.get(a[0]) == 'Fake' else 0, 8)
    pc.answer(STYLE_COPY, 2, lambda a: 0, 8)
    pc.answer(STYLE_END, 0, lambda a: 0, 0)
    pc.answer(CLEAR_NODES, 0, lambda a: 0, 0)
    for made in ('UUIState_Focused', 'UUISlider', KIND, 'UUIButton'):  # their tables stay from round to round
        pc.type(made), pc.table(made)
    arrows, children = set(), []
    pc.write(pc.table(KIND) + 0x124, '<I', pc.thunk(3, lambda a: children.append(a[0]) or 1, 12))
    strings = pc.new('<100I', *pc.read(pc.native['UUIString']['vtable'], '<100I'))
    pc.write(strings + 0x118, '<I', pc.thunk(0, lambda a: 0, 0))  # the state of the widget, for the style
    pc.mark()

    stores = pc.alloc(0x40)  # the list of the stores that a widget hears
    pc.write(stores + 0x18, '<I', pc.thunk(1, lambda a: 0, 4))
    pc.mark()

    checked, wrong, order, done = 0, 0, None, {}
    at = kind = 0

    def pieces(text, plain):
        text_at = pc.object('UUIString')
        pc.write(text_at, '<I', strings)
        pc.call(PARSE_TEXT, text_at, pc.new('<III', *pc.string(text)), plain)
        data, count = pc.read(text_at + pc.offset('UUIString', 'Nodes'), '<II')
        out = []
        for i in range(count):
            node = pc.read(data + 4 * i, '<I')
            if pc.read(node, '<I') == 0x1C4E94C:  # the parent of nested pieces
                continue
            is_picture = int(pc.call(pc.read(pc.read(node, '<I') + 0x20, '<I'), node) == 0)
            out.append(['piece', str(is_picture), "'" + ('' if is_picture else cut(node + 0x2C))])
        return out

    def flag(field, on):
        name = kind
        while name:
            for f in pc.native[name]['fields']:
                for part in f[4].split():
                    if part.startswith(field + ':'):
                        bit = 1 << int(part.split(':')[1])
                        return pc.write(at + f[0], '<I', pc.read(at + f[0], '<I') & ~bit | bit * int(on))
            name = pc.native[name].get('super')
        raise KeyError(field)

    def run(what, a, b, text):
        slot = lambda n, *w: pc.call(pc.read(pc.read(at, '<I') + n, '<I'), at, *w)
        side = SIDE.get(kind)
        spare = pc.alloc(16)
        if what == 'invalidate':
            return slot(0x1E8, a)
        if what == 'formatting':
            return slot(0x1DC)
        if what == 'resolve':
            return slot(0x290, a)
        if what == 'docking':
            return slot(0x28C, spare, a)
        if what == 'initialize':
            return slot(0x120, 0, 0)
        if what in ('gain', 'lose'):
            return slot(0x20C if what == 'gain' else 0x210, 0, 0)
        if what == 'choose':
            return pc.call(0x1273210, at, a)
        if what in ('next', 'previous'):
            return pc.call(0x126C2C0 if what == 'next' else 0x126C260, at)
        if what == 'refresh':
            return pc.call(0x1273140 if kind == KIND else 0xC6DA80, at + side, -1)
        if what == 'save':
            return pc.call(0x1270530 if kind == KIND else 0xC688A0, at + side, spare, -1)
        if what == 'allowed':
            return pc.call(0x126AB70, at)
        if what == 'arrows':
            return pc.call(0x126C110, at)
        if what == 'changed':
            return slot(0x218, a, 0)
        if what == 'caption':
            return pc.call(CAPTION, at, pc.new('<III', *pc.string(text)))
        raise KeyError(what)

    for line, row in enumerate(rows):
        what, v = row[0], row[1:]
        if what == 'round':
            pc.reset()
            for cache in (now, parts, by_at, names, pc.models):
                cache.clear()
            arrows.clear(), children.clear()
            kind = 'U' + v[0]
            real_kind = kind if kind in pc.native else 'UUILabelButton'
            at = pc.object(real_kind)
            pc.ids[at], kind = '?', real_kind
            if kind in SIDE:
                pc.write(at + SIDE[kind], '<I', stores)
            pc.calls, now['focused'], now['shown'] = [], 0, ''
        elif what == 'part':
            field, there, waiting = v[0], int(v[1]), int(v[2])
            if there:
                arrow, text = field.startswith('Arrow'), 'Render' in field
                one = pc.object('UUIButton' if arrow else 'UUIComp_DrawString' if text else 'UUIComp_DrawImage')
                if arrow:
                    pc.write(one, '<I', buttons)
                    pc.put(one, 'UUIButton', 'BackgroundImageComponent', '<I', pc.object('UUIComp_DrawImage'))
                    arrows.add(one)
                elif text:
                    pc.write(one, '<I', texts)
                    pc.write(one + 0xF0, '<I', 8 * waiting)
                pc.write(one + 0x28, '<I', at)
                pc.put(at, kind, field, '<I', one)
                parts[field], by_at[one] = one, field
        elif what == 'held':
            now['known'], now['held'] = int(v[0]), v[1:]
        elif what == 'source':
            now['source'] = int(v[0])
        elif what == 'rows':
            now['size'], now['enabled'] = int(v[0]), int(v[1])
        elif what == 'cells':
            now['cells'] = v
        elif what == 'option':
            index, wrap, every, tagged, now['focused'] = map(int, v)
            pc.put(at, kind, 'CurrentIndex', '<i', index)
            flag('bWrapOptions', wrap), flag('bIncludeDisabledItems', every)
            pc.put(at, kind, 'CellTag', '<II', pc.name('Cell') if tagged else 0, 0)
            pc.write(at + 0x494, '<III', pc.name('Field'), 0, provider)
            if now['source']:
                pc.put(at, kind, 'DataProvider', '<II', thing, list_at)
        elif what == 'range':
            pc.put(at, kind, 'SliderValue', '<5I', *map(int, v))
        elif what == 'run':
            pc.calls, order = [], (line + 1, kind, *v)
            done[v[0], kind] = done.get((v[0], kind), 0) + 1
            if v[0] == 'pieces':
                now['pieces'] = pieces(v[3][1:], int(v[1]))
            elif v[0] == 'caption':
                now['caption'] = v[3][1:]
            else:
                answer = run(v[0], int(v[1]), int(v[2]), v[3][1:])
                pc.calls = [c if isinstance(c, str) else c[1] for c in pc.calls]
        else:
            if what == 'now':
                now['shown'] = v[0][1:]
                run('caption', 0, 0, now['caption'])
                continue
            if what == 'call':
                mine = [pc.calls.pop(0)] if pc.calls else ['nothing']
                v = ['\t'.join(v)]
            elif what == 'done':
                mine = pc.calls
            elif what == 'piece':
                mine = now['pieces'].pop(0)[1:] if now['pieces'] else ['nothing']
            elif what == 'pieces':
                mine, v = [len(now['pieces'])], ['0']
            elif what == 'answer':
                mine = [int(answer != 0)]
            elif what == 'tag':
                back = parts['BackgroundImageComponent']
                mine = [pc.names[pc.read(back + pc.offset('UUIComp_DrawImage', 'ImageStyle'), '<I')]]
            elif what == 'children':
                mine = sum(([names[c], pc.read(c + pc.offset('UUIObject', 'PrivateFlags'), '<I') & 0x827] for c in children if c in names), [])
            elif what == 'clamp':
                mine = [pc.read(parts['StringRenderComponent'] + 0xEC, '<I') & 1]
            elif what == 'index':
                mine = [pc.read(at + pc.offset(kind, 'CurrentIndex'), '<i')]
            elif what == 'value':
                *numbers, whole = pc.read(at + pc.offset(kind, 'SliderValue'), '<5I')
                mine = [*numbers, whole & 1]
            else:
                raise KeyError(what)
            checked += 1
            if [str(m).lower() for m in mine] != [m.lower() for m in v]:
                wrong += 1
                if wrong < 9:
                    print('  line', line + 1, 'after', order, what, '\n    ours', v, '\n    PC  ', mine)
                if wrong > 40:
                    break
    print(pathlib.Path(path).name, checked, 'values,', len(done), 'pairs of call and class,', sum(done.values()), 'calls,', wrong, 'different')
    return wrong or not checked


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
