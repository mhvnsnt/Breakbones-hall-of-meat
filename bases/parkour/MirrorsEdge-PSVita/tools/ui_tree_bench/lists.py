"""Whole lists between the store, the keys and the scripts: the PC program against ours.

    amr_me_ui <dir> lists <seed> <count> > file ; python lists.py file [...]

Each round is one UIList with its presenter and its sorter. It starts empty and gets orders one after the other: a
refresh, a save, news from the store, keys, a loss of the active state, a start. Before each order the store has other
elements, other texts, other refusals. The elements, the choice, the state of each row and what the scripts, the store
and the super class hear must be the same after each. The locks of UIList.uc are kept here as the scripts keep them.
The layout of the rows, the sorting rule and the drawing have their own bench, tools/ui_text_bench/list.py.
"""
import pathlib, re, struct, sys

from bench import CONSTRUCT, FIND_FUNCTION, PROCESS_EVENT, Tree
from widgets import DOCKING, INITIALIZE, NAME_TEXT, PARSE_TEXT, READ, RESOLVE, WRITE, signed, STORE_OF, FIND_NAME, CREATE

LIST = 'UUIList'
REFRESH, SAVE, NOTIFY = 0xC8BF40, 0xC8B9D0, 0xC8C190
UP_KEY, UP_DEACTIVATE, BEST_PLAYER, CURSOR = 0xC83B10, 0xC820F0, 0xC5F0B0, 0xC54260
MARKER, CELL_STYLE, FROM_VALUE, SET_NODES, STRING_VALUE, AS_BAR = 0xC868E0, 0xC8B1C0, 0xCBAF60, 0xCAF250, 0xCA9790, 0xC87120
CUES = ('SubmitDataSuccessCue', 'SubmitDataFailedCue', 'DecrementIndexCue', 'IncrementIndexCue',
        'NavigateUpCue', 'NavigateDownCue', 'NavigateRightCue')
QUESTIONS = {'IsSetIndexEnabled': 0, 'IsValueChangeNotificationEnabled': 1}
LOCKS = {'DisableSetIndex': (1, 0), 'EnableSetIndex': (-1, 0), 'IncrementAllMutexes': (1, 1), 'DecrementAllMutexes': (-1, -1)}


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    now, texts, mutex = {}, {}, [0, 0]
    say = lambda *w: pc.calls.append(' '.join(map(str, w))) or 1

    def cut(at):
        data, count = pc.read(at, '<II')
        return pc.text(data) if count else ''

    def string(at, text):
        pc.write(at, '<III', *pc.string(text))

    def ints(at):
        data, count = pc.read(at, '<II')
        return list(struct.unpack('<%di' % count, pc.uc.mem_read(data, 4 * count))) if count else []

    def put_ints(at, values):
        pc.write(at, '<III', pc.new('<%di' % len(values), *values) if values else 0, len(values), len(values))
    joined = lambda values: ''.join(' %d' % v for v in values)

    slot = pc.alloc(8)
    real = pc.thunk(1, lambda a: pc.write(slot, '<d', float((re.match(r'\s*[-+]?(\d+\.?\d*|\.\d+)', pc.text(a[0])) or ['0'])[0])) or None, 0)
    # the double goes back on the x87 stack
    stub = pc.alloc(64)
    pc.uc.mem_write(stub, b'\xff\x74\x24\x04\xe8' + struct.pack('<i', real - stub - 9) + b'\x83\xc4\x04\xdd\x05' + struct.pack('<I', slot) + b'\xc3')
    pc.write(pc.imports['_wtof'], '<I', stub)
    pc.write(pc.imports['_wtoi'], '<I', pc.thunk(1, lambda a: int(re.match(r'\s*[+-]?\d+|', pc.text(a[0]))[0] or 0), 0))

    # ---- the scripts ----
    def script(a):
        name = pc.names[a[0]]
        if name in QUESTIONS:
            pc.write(a[1], '<I', int(mutex[QUESTIONS[name]] == 0))
            return 0
        for i, by in enumerate(LOCKS.get(name, (0, 0))):
            mutex[i] = max(mutex[i] + by, 0)
        say(name, *([int(pc.read(a[1], '<I') != 0)] if name == 'DecrementAllMutexes' else []))
        return 0
    screen = pc.native['UUIScreenObject']['vtable']
    pc.answer(pc.read(screen + PROCESS_EVENT, '<I'), 3, script, 12)

    def delegate(a):
        function = pc.read(a[2] + 4, '<I')
        if function:
            say(pc.names[function])
            if pc.names[function] == 'HearRefresh':
                pc.write(a[3] + 8, '<I', now['answer'])
        return 0
    pc.answer(pc.read(screen + 0xF8, '<I'), 5, delegate, 20)
    events = pc.alloc(0x200)
    pc.write(events + 0x150, '<I', pc.thunk(0, lambda a: say('event', *pc.read(event + 0x118, '<2i')[:now['words']]), 0))
    event = pc.alloc(0x200)
    pc.write(event, '<I', events)

    def fire(a):
        name = pc.kinds[a[1]][1:]
        say(name)
        now['words'] = 2 if 'Index' in name else 1
        pc.write(a[5], '<III', pc.new('<I', event), 1, 1)
        return 1
    pc.answer(0xC634B0, 6, fire, 24)
    pc.answer(0xC553D0, 3, lambda a: say('sound', pc.names.get(a[0], 'None')), 0)

    # ---- the super class ----
    pc.answer(INITIALIZE, 2, lambda a: say('above initialize'), 8)
    pc.answer(UP_KEY, 1, lambda a: say('above key') and now['answer'], 4)
    pc.answer(UP_DEACTIVATE, 2, lambda a: say('above deactivate') and now['answer'], 8)
    pc.answer(BEST_PLAYER, 0, lambda a: 0, 0)
    pc.answer(CURSOR, 0, lambda a: 0, 0)
    pc.answer(MARKER, 0, lambda a: 0, 0)  # the scroll bar: none here
    pc.answer(CREATE, 5, lambda a: bar, 20)
    pc.answer(AS_BAR, 1, lambda a: a[0], 0)
    bar = pc.alloc(0x600)

    # ---- the store ----
    provider_table, lists, cells = pc.alloc(0x200), pc.alloc(0x40), pc.alloc(0x40)
    provider, list_at, cell_at, thing = pc.new('<I', provider_table), pc.new('<I', lists), pc.new('<I', cells), pc.object('UUIObject')

    def resolve(a):
        pc.write(pc.this() + 0x24, '<III', pc.name('Field'), 0, provider if now['source'] else 0)
        return now['source']

    def read(a):
        say('read')
        put_ints(a[0] + 0x1C, now['held'])
        return now['known']
    pc.answer(RESOLVE, 2, resolve, 8)
    pc.answer(READ, 1, lambda a: read(a) if now['source'] else 0, 4)
    pc.answer(WRITE, 1, lambda a: say('write %d%s' % (pc.read(a[0] + 8, '<B'), joined(ints(a[0] + 0x1C)))) and now['known'] if now['source'] else 0, 4)
    pc.write(provider_table + 0x154, '<I', pc.thunk(2, lambda a: pc.write(a[0], '<II', thing, list_at) or a[0], 8))

    def cell(a):
        row, column = signed(a[3]), pc.names[pc.read(a[2], '<I')]
        say('cell', pc.names[a[0]], row, column)
        text = now['cells'][(row * 3 + int(column[-1])) % len(now['cells'])]
        string(a[4] + 0xC, text)
        return int(bool(text))
    pc.write(lists + 0x10, '<I', pc.thunk(3, lambda a: put_ints(a[2], now['rows']) or 1, 12))
    pc.write(lists + 0x14, '<I', pc.thunk(4, lambda a: 0, 16))
    pc.write(lists + 0x18, '<I', pc.thunk(3, lambda a: now['enabled'] >> (a[2] & 31) & 1, 12))
    pc.write(lists + 0x20, '<I', pc.thunk(4, lambda a: pc.write(a[0], '<II', thing, cell_at) or a[0], 16))
    pc.write(cells + 0x10, '<I', pc.thunk(6, cell, 24))
    pc.answer(NAME_TEXT, 1, lambda a: string(a[0], pc.names.get(pc.read(pc.this(), '<I'), 'None')) or a[0], 4)

    # ---- the cells ----
    pc.answer(CONSTRUCT, 10, lambda a: pc.object(pc.kinds[a[0]]), 0)
    # 0xC8B1C0: the style of a cell is the one of the state of its row, as the current state of the list draws it, or as the
    # disabled state does when the store refuses the row (0xC87CC0, 0xC90240).
    chosen = []
    pc.answer(0xC4B0B0, 2, lambda a: pc.this(), 8)
    pc.answer(0xC4FE80, 1, lambda a: chosen.append((pc.this(), a[0])) or 0, 4)
    pc.answer(0x798830, 1, lambda a: 0, 0)
    pc.answer(FROM_VALUE, 2, lambda a: now.__setitem__('text', cut(a[1] + 0xC)) or 1, 0)  # a text without markup, or a picture
    pc.answer(SET_NODES, 1, lambda a: texts.__setitem__(pc.this(), now['text']) or 1, 4)
    pc.answer(PARSE_TEXT, 2, lambda a: texts.__setitem__(pc.this(), cut(a[0])) or 1, 8)
    pc.answer(STRING_VALUE, 2, lambda a: string(a[0], texts.get(pc.this(), '')) or a[0], 8)

    # ---- the list ----
    pc.type(LIST)
    table = pc.new('<220I', *pc.read(pc.native[LIST]['vtable'], '<220I'))
    for at, words, answer in ((0x218, 2, lambda a: say('above changed')), (0x158, 3, lambda a: say('navigate', a[1] & 0xFF)), (0x190, 4, lambda a: now.__setitem__('asked', now.get('asked', ()) + (tuple(a[:4]),))),
                              (0x17C, 0, lambda a: scene), (0x2AC, 1, lambda a: -1), (0x124, 3, lambda a: 1)):
        pc.write(table + at, '<I', pc.thunk(words, answer, 4 * words))
    side = pc.alloc(0x40)
    pc.write(side + 0x10, '<I', REFRESH)
    pc.write(side + 0x18, '<I', pc.thunk(1, lambda a: 0, 4))
    presenters = pc.new('<100I', *pc.read(pc.native['UUIComp_ListPresenter']['vtable'], '<100I'))
    pc.write(presenters + 0x128, '<I', pc.thunk(0, lambda a: 0, 0))
    scene, another = pc.object('UUIScene'), pc.alloc(64)
    for made in ('UUIState_Active', 'UUIState_Enabled', 'UUIState_Disabled', 'UUIListString', 'UUIComp_ListElementSorter', 'UUIComp_ListPresenter'):
        pc.type(made), pc.table(made)
    pc.mark()
    inside = dict.fromkeys((0xC89640, 0xC906D0, 0xC95980), 0)  # helpers: each run of theirs is part of an order compared here
    for at in inside:
        pc.uc.hook_add(4, lambda uc, address, size, data: inside.__setitem__(address, inside[address] + 1), None, at, at)

    checked, wrong, order, done, bound = 0, 0, None, {}, {}
    o = p = sorter = 0
    offset = lambda field: pc.offset(LIST, field)
    for line, row in enumerate(rows):
        what, v = row[0], row[1:]
        if what.startswith('__'):
            bound[what] = v[0]
        elif what == 'round':
            pc.reset()
            for cache in (now, texts, pc.models):
                cache.clear()
            pc.calls = []
            columns, wrap, visible, free, many, now['source'], hears, shown, sorts, first, second, reverse, mutex[0], mutex[1], dims = map(int, v)
            o, p = pc.object(LIST), pc.object('UUIComp_ListPresenter')
            pc.write(o, '<I', table)
            pc.write(o + 0x3DC, '<I', side)
            states = [pc.object('UUIState_Enabled')] + [pc.object('UUIState_Disabled')] * dims
            pc.write(o + 0x7C, '<III', pc.new('<%dI' % len(states), *states), len(states), len(states))
            pc.write(p, '<I', presenters)
            pc.write(p + 0x28, '<I', o)
            pc.write(o + 0x418, '<5i4BI', -1, -1, visible, 0, 0, 0, 0, 2, wrap, many | free << 3)
            pc.write(o + 0x618, '<I', p)
            for cue in CUES:
                pc.put(o, LIST, cue, '<II', pc.name(cue), 0)
            schema = pc.alloc(0xAC * columns)
            for c in range(columns):
                pc.write(schema + 0xAC * c + 0x8C, '<II', pc.name('Col%d' % c), 0)
            pc.write(p + 0x4C, '<III', schema, columns, columns)
            pc.write(scene + 0x1E4, '<I', 0x40 * shown)
            sorter = 0
            if sorts:
                sorter = pc.object('UUIComp_ListElementSorter')
                pc.write(sorter + 0x28, '<I', o)
                pc.write(sorter + 0x48, '<I4i', reverse << 1 | 1, first, second, first, second)
                pc.write(o + 0x614, '<I', sorter)
            if hears:
                pc.write(o + 0x358, '<III', 0, pc.name('HearRefresh'), 0)
            for field, function in bound.items():
                if function != 'None':
                    pc.put(o, LIST, field, '<III', 0, pc.name(function), 0)
        elif what == 'store':
            now['known'], now['answer'], now['enabled'] = map(int, v)
        elif what in ('rows', 'held'):
            now[what] = list(map(int, v[0].split()))
        elif what == 'cells':
            now['cells'] = [c[1:] for c in v]
        elif what == 'run':
            pc.calls, order = [], (line + 1, *v)
            done[v[0]] = done.get(v[0], 0) + 1
            a, b, c = map(int, v[1:])
            if v[0] == 'refresh':
                answer = pc.call(REFRESH, o + 0x3DC, a)
            elif v[0] == 'save':
                answer = pc.call(SAVE, o + 0x3DC, pc.alloc(16), -1)
            elif v[0] == 'notify':
                tag = pc.name('Another') if b == 0 else pc.name('Field') if b == 1 else 0
                pc.call(NOTIFY, o + 0x3DC, another if c else provider, a, tag, 0, 0, 0)
            elif v[0] == 'deactivate':
                answer = pc.call(pc.read(table + 0x134, '<I'), o, pc.object('UUIState_Active'), 0)
            elif v[0] == 'initialize':
                pc.call(pc.read(table + 0x120, '<I'), o, 0, 0)
                pc.write(o + 0x434, '<I', 0)
            else:
                key = pc.alloc(0x28)
                pc.write(key + 0x10, '<B', a)
                pc.write(key + 0x20, '<I', pc.name(v[0]))
                answer = pc.call(pc.read(table + 0x200, '<I'), o, key)
            pc.calls = [c if isinstance(c, str) else c[1] for c in pc.calls]
        else:
            if what == 'call':
                mine = [pc.calls.pop(0)] if pc.calls else ['nothing']
            elif what == 'done':
                mine = pc.calls
            elif what == 'answer':
                mine = [int(answer != 0)]
            elif what == 'is':
                items, count = pc.read(p + 0x58, '<II')
                looks = ''
                for i in range(count):
                    state = pc.read(items + 0x24 * i + 0x20, '<B')
                    at, columns = pc.read(items + 0x24 * i + 0x14, '<II')
                    for c in range(columns):
                        for given in range(4):  # only the style of its own state is taken
                            chosen.clear()
                            pc.call(CELL_STYLE, at + 0x8C * c, given)
                            assert [one[0] for one in chosen] == [at + 0x8C * c + 0xC + 0x20 * state] * (given == state), (order, chosen)
                            if chosen:
                                look = chosen[0][1]
                    looks += str(state) + '-+'[look == 0]
                    looks += ''.join("'" + texts.get(pc.read(at + 0x8C * c + 8, '<I'), '') for c in range(columns))
                flags = pc.read(p + 0x64, '<I')  # 0xC906D0: the layout is asked again, with a pass over the positions
                again, asked = flags >> 2 & 1, now.pop('asked', ())
                assert set(asked) == ({(0, 1, 0, 0)} if again else set()), (order, again, asked)
                pc.write(p + 0x64, '<I', flags & ~4)
                mine = [again, *pc.read(o + 0x418, '<2i'), joined(ints(o + offset('Items'))), joined(ints(o + offset('SelectedItems'))), looks]
            elif what == 'sorter':
                flags, *numbers = pc.read(sorter + 0x48, '<I4i')
                mine = [*numbers, flags >> 1 & 3]
            else:
                raise KeyError(what)
            checked += 1
            if [str(m).lower() for m in mine] != [m.lower() for m in v]:
                wrong += 1
                if wrong < 9:
                    print('  line', line + 1, 'after', order, what, '\n    ours', v, '\n    PC  ', mine)
                if wrong > 40:
                    break
    print(pathlib.Path(path).name, checked, 'values,', len(done), 'kinds of order,', sum(done.values()), 'orders,', wrong, 'different; runs of', *('0x%X %d' % one for one in inside.items()))
    return wrong or not checked


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
